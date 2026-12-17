"""cubase_batch: run an ordered list of existing tool calls in one MCP call.

General mechanism only - no domain logic. Every step is dispatched through the server's own call path (argument
validation, aliases, profile/background gates, the per-tool lock, pre-write refusals, verified readback), exactly as
if the model had called the tool itself. What the batch adds:

* refs: a string "${id.path}" in a step's args (or for_each) is replaced by a value from an earlier step's FULL result
  (path = dot-separated keys / list indexes; a for_each step's result is {"items": [...]}). A whole-string ref keeps the
  value's JSON type; a ref inside a longer string is interpolated as text.
* for_each: {"param": [v1, v2, ...]} runs the step once per value (several params are zipped, equal lengths) - the
  "one or many targets" convention for every tool, with one result per target.
* a failure (a raised tool error, or a result whose status is a failure status) skips the later steps that use its
  result (${ref}, directly or through a skipped step); independent steps still run (blind d6). stop_on_error=True:
  nothing after the first failure runs, except steps marked always=true (cleanup such as transport stop). Completed
  writes are NOT rolled back; the report lists every completed step with its own result (request/retain IDs
  included) so nothing is hidden.
* fields: optional projection of a step's reported result; status/error/warning keys are always kept and a failed
  call's result is always reported whole.
* plan first: every step is checked before anything runs (tool known and batchable, argument names, references to
  earlier steps only, for_each shapes, call budget, and full argument validation for steps without refs).
"""

from __future__ import annotations

import json
import re
import time
from collections.abc import Awaitable, Callable
from typing import Annotated, Any

from pydantic import BaseModel, BeforeValidator, ConfigDict
from .aci_errors import Receipt, receipt
from .cooperation import paused, unresolved

MAX_STEPS = 512  # pass 2 (owner): not a safety limit; was 64
MAX_CALLS = 2048  # expanded (for_each) calls per batch; pass 2: was 128

# Deploy 29 (blind g2: "save, open and export stayed separate"): project and file tools run inside a batch too; the
# result of each call is in the batch report and a harness sees each one (server.batch_step_after). Excluded: the
# batch itself (no nesting), launching Cubase, and the UI fallbacks, which act on whatever window is up and whose
# result has to be looked at before anything else runs.
NOT_BATCHABLE = frozenset({"cubase_batch", "cubase_launch", "cubase_ui", "cubase_window_capture", "cubase_command"})

FAIL_STATUSES = frozenset({
    "incomplete", "refused", "unconfirmed", "unknown", "failed", "blocked_by_dialog", "timeout", "not_loadable", "not_loaded",
    "unavailable_on_bridge", "not_submitted", "not_found", "exited_early", "not_applied", "not_run",
    "partial", "needs_user", "applied_pending", "restored_pending", "receipt_pending",
})

ALWAYS_KEEP = ("status", "fact", "outcome", "error", "warning", "warnings", "retryable", "clamped", "user_message",
               "channel_id_resolved", "recoverable", "restored_parameter_ids", "collaboration", "restore_token")

_ID = r"[A-Za-z_][A-Za-z0-9_\-]{0,31}|\d{1,3}"
REF_RE = re.compile(r"\$\{(" + _ID + r")((?:\.[A-Za-z0-9_\-]+)*)\}")


def _json_arg(value: Any) -> Any:
    """Accept args given as a JSON string (clients in strict-schema mode cannot send free-form objects)."""
    if isinstance(value, str):
        try:
            return json.loads(value)
        except ValueError:
            return value
    return value


class BatchStep(BaseModel):
    model_config = ConfigDict(extra="forbid")

    # Kept lean (schema budget): id pattern and for_each shapes are checked in plan(), not in the JSON schema.
    tool: str
    args: Annotated[dict[str, Any], BeforeValidator(_json_arg)] = {}
    id: str = ""
    for_each: Annotated[dict[str, Any], BeforeValidator(_json_arg)] = {}
    fields: list[str] = []
    always: bool = False


class BatchInvalid(ValueError):
    def __init__(self, problems: list[str]):
        self.problems = problems
        super().__init__("Nothing was run; the batch has problems: " + " | ".join(problems))


class StepFailed(Exception):
    pass


# ----------------------------------------------------------------------------------------------- refs

def find_refs(value: Any) -> set[str]:
    if isinstance(value, str):
        return {m.group(1) for m in REF_RE.finditer(value)}
    if isinstance(value, dict):
        return set().union(*(find_refs(v) for v in value.values())) if value else set()
    if isinstance(value, list):
        return set().union(*(find_refs(v) for v in value)) if value else set()
    return set()


def lookup(value: Any, path: str, ref: str) -> Any:
    for part in [p for p in path.split(".") if p]:
        if isinstance(value, dict) and part in value:
            value = value[part]
        elif isinstance(value, list) and part.lstrip("-").isdigit() and -len(value) <= int(part) < len(value):
            value = value[int(part)]
        else:
            keys = sorted(value)[:24] if isinstance(value, dict) else (f"list of {len(value)}" if isinstance(value, list) else type(value).__name__)
            raise StepFailed(f"reference {ref} not found at '{part}' (available: {keys})")
    return value


def resolve(value: Any, results: dict[str, Any]) -> Any:
    if isinstance(value, str):
        whole = REF_RE.fullmatch(value)
        if whole:
            return _deref(whole, results)
        if "${" not in value:
            return value
        return REF_RE.sub(lambda m: str(_deref(m, results)), value)
    if isinstance(value, dict):
        return {k: resolve(v, results) for k, v in value.items()}
    if isinstance(value, list):
        return [resolve(v, results) for v in value]
    return value


def _deref(match: re.Match, results: dict[str, Any]) -> Any:
    sid, path = match.group(1), match.group(2)
    if sid not in results:
        raise StepFailed(f"reference {match.group(0)} points to step '{sid}', which did not complete")
    return lookup(results[sid], path, match.group(0))


# ----------------------------------------------------------------------------------------------- results

def failure_of(result: Any) -> str | None:
    """Why a tool result counts as failed (None when it does not)."""
    if not isinstance(result, dict):
        return None
    status = result.get("status")
    if result.get("busy") is True and result.get("reason") == "modal_dialog_open":
        return str(result.get("error") or result.get("needs_user") or "Cubase busy (modal_dialog_open).")
    detail = ""
    if "export_diagnosis" in result and result.get("hint"):
        detail = f" {result['hint']}"
    if isinstance(issue := result.get("kontakt_failure"), dict):
        address = ", ".join(f"{k}={issue[k]}" for k in ("track", "slot") if k in issue)
        why = issue.get("reason") or result.get("error")
        location = f" ({address})" if address else ""
        return f"Kontakt {issue.get('path')}{location}: {issue.get('status')}" + (f". {why}" if why else "")
    risk = receipt(result)
    if (isinstance(status, str) and status in FAIL_STATUSES) or risk.hold or risk.partial:
        err = result.get("error") or result.get("needs_user") or (result.get("failure") if detail else None)
        return f"status={status}" + (f": {err}" if isinstance(err, str) and err else "") + detail
    if result.get("ok") is False:
        return str(result.get("error") or "ok=false") + detail
    return None


# Keep the caller's view separate from the actual result. Code and later steps may still need
# the event at a particular index even when the outer report only needs a count.
MIDI_INSERTS = frozenset({"midi_add_notes", "midi_add_controls", "midi_add_lane_points"})
_EVENT_VALUES = frozenset({"id", "pitch", "channel", "velocity", "note_name", "duration_ticks",
                           "duration_beats", "start", "position", "project_tick", "value", "controller",
                           "kind", "pressure", "program_number", "note_number"})


def midi_receipt(result: Any, mode: str) -> Any:
    """Shorten only redundant success echoes. Keep the native request, order and any atypical row."""
    if mode not in ("summary", "ids") or not isinstance(result, dict) or result.get("status") != "applied":
        return result
    rows = result.get("added")
    if not isinstance(rows, list) or result.get("error") or result.get("ok") is False:
        return result
    try:
        risk = receipt(result)
        if risk.hold or risk.partial or result.get("result_unknown"):
            return result
        ids = []
        exceptions = []
        for index, row in enumerate(rows):
            if not isinstance(row, dict) or not isinstance(row.get("id"), (str, int)) or not row["id"]:
                return result
            ids.append(row["id"])
            # Keep mapping/tick deltas, clamping, warnings and all future unrecognised metadata.
            start = row.get("start")
            if not _EVENT_VALUES.issuperset(row) or (isinstance(start, dict) and set(start) != {"project_tick"}):
                exceptions.append({"index": index, "event": row})
        if len(set(ids)) != len(ids):
            return result
        out = {k: v for k, v in result.items() if k != "added"}
        out["added_count"] = len(rows)
        if mode == "ids":
            out["added_ids"] = ids
        if exceptions:
            out["event_details"] = exceptions
        return out
    except MemoryError:
        return result


def project(result: Any, fields: list[str] | None) -> Any:
    if not fields or not isinstance(result, dict):
        return result
    out: dict[str, Any] = {}
    missing = []
    for f in fields:
        try:
            out[f] = lookup(result, f, f)
        except StepFailed:
            missing.append(f)
    keep = ALWAYS_KEEP
    if "export_diagnosis" in result:
        keep += ("export_diagnosis", "hint", "failure", "state", "job_id", "request_id", "render")
    for key in keep:
        if key in result and key not in out:
            out[key] = result[key]
    if missing:
        out["missing_fields"] = missing
    return out


# ----------------------------------------------------------------------------------------------- runner

Validate = Callable[[str, dict[str, Any], bool], tuple[str, dict[str, Any]]]
Call = Callable[[str, dict[str, Any]], Awaitable[Any]]
Guard = Callable[[str, dict[str, Any]], dict[str, Any] | None]
Progress = Callable[[int, int, str], Awaitable[None]]


def _expand(step: BatchStep, for_each: dict[str, list[Any]] | None) -> list[tuple[dict[str, Any], dict[str, Any]]]:
    """[(args for one call, the per-call values)]"""
    if not for_each:
        return [(dict(step.args), {})]
    n = len(next(iter(for_each.values())))
    calls = []
    for j in range(n):
        vary = {k: v[j] for k, v in for_each.items()}
        calls.append(({**step.args, **vary}, vary))
    return calls


def plan(steps: list[BatchStep], validate: Validate, guard: Guard | None = None) -> list[dict[str, Any]]:
    """Check every step before anything runs. Returns the plan; raises BatchInvalid listing every problem."""
    problems: list[str] = []
    out: list[dict[str, Any]] = []
    seen: dict[str, int] = {}
    total = 0
    if len(steps) > MAX_STEPS:
        problems.append(f"at most {MAX_STEPS} steps per batch (got {len(steps)})")
    for i, step in enumerate(steps):
        sid = step.id or str(i)
        label = f"step {i} ({step.tool})"
        if not re.fullmatch(_ID, sid):
            problems.append(f"{label}: id must be a short name like 'load' (letters, digits, _ or -)")
        elif sid.isdigit() and sid != str(i):
            problems.append(f"{label}: a numeric id must equal the step index {i}")
        if sid in seen:
            problems.append(f"{label}: duplicate id '{sid}'")
        refs = find_refs(step.args) | find_refs(step.for_each)
        for ref in sorted(refs):
            if ref not in seen:
                problems.append(f"{label}: ${{{ref}...}} must name an EARLIER step (by id or index)")
        count = 1
        static_each: dict[str, list[Any]] | None = None
        if step.for_each:
            lists = {k: v for k, v in step.for_each.items() if isinstance(v, list)}
            for k, v in step.for_each.items():
                if not isinstance(v, list) and not (isinstance(v, str) and REF_RE.fullmatch(v)):
                    problems.append(f"{label}: for_each['{k}'] must be a list or one whole ${{ref}} to a list")
            lengths = {len(v) for v in lists.values()}
            if any(n == 0 for n in lengths):
                problems.append(f"{label}: a for_each list is empty")
            if len(lengths) > 1:
                problems.append(f"{label}: for_each lists differ in length {sorted(lengths)}")
            if lists and len(lists) == len(step.for_each) and len(lengths) == 1:
                static_each = lists
                count = lengths.pop()
        total += count
        try:
            name, _ = validate(step.tool, {**step.args, **{k: None for k in step.for_each}}, True)
        except ValueError as exc:
            problems.append(f"{label}: {exc}")
            name = step.tool
        else:
            if not refs and (not step.for_each or static_each is not None):
                for args, vary in _expand(step, static_each):
                    try:
                        _, checked = validate(step.tool, args, False)
                        if guard is not None:
                            guard(name, checked)
                    except Exception as exc:  # noqa: BLE001 - every problem is reported, nothing has run
                        where = f" for {vary}" if vary else ""
                        problems.append(f"{label}{where}: {exc}")
                        break
        out.append({"step": i, "id": sid, "tool": name, "calls": count, "refs": sorted(refs), "always": step.always})
        seen[sid] = i
        seen.setdefault(str(i), i)
    if total > MAX_CALLS:
        problems.append(f"the batch expands to {total} calls; at most {MAX_CALLS} per batch")
    if problems:
        raise BatchInvalid(problems)
    return out


def _plannable_run(steps: list[BatchStep], start: int, validate: Validate, guard: Guard | None,
                   plannable: Callable[[str, dict[str, Any]], bool]) -> list[tuple[tuple[int, int], str, dict[str, Any]]]:
    """d40: the calls of consecutive steps from `start` that can go to Cubase as one set: no refs (nothing waits for
    an earlier result), not `always`, every expanded call plannable. Validation problems end the run (the normal path
    reports them at their step)."""
    out: list[tuple[tuple[int, int], str, dict[str, Any]]] = []
    for i in range(start, len(steps)):
        step = steps[i]
        if step.always or find_refs(step.args) or find_refs(step.for_each):
            break
        each = step.for_each or None
        if each is not None and (not all(isinstance(v, list) and v for v in each.values())
                                 or len({len(v) for v in each.values()}) != 1):
            break
        calls = []
        try:
            for j, (args, _) in enumerate(_expand(step, each)):
                name, checked = validate(step.tool, args, False)
                if guard is not None:
                    checked = guard(name, checked) or checked
                if not plannable(name, checked):
                    raise ValueError("not plannable")
                calls.append(((i, j), name, checked))
        except Exception:  # noqa: BLE001 - not part of the set; the step runs normally and reports its own problem
            break
        out += calls
    return out


def plan_unknown(result):
    # The native audio planner can still return individual receipts around a failed transaction.
    return receipt(result).unknown


def plan_not_submitted(result):
    return isinstance(result, dict) and result.get("status") == "not_submitted"


async def dispatch_plan(plan_set, calls):
    """Once handed off, a missing receipt cannot justify submitting any member again."""
    try:
        return await plan_set(calls)
    except MemoryError:
        unresolved()
        message = "MemoryError while receiving a plan. Read back all targets. Do not replay this group."
        return [({"status": "incomplete", "reason": "plan_memory_error", "error": message,
                  "result_unknown": True, "plan_result_unknown": True, "group_size": len(calls)},
                 message, True) for _ in calls]


def continuation(report, project_id=None):
    """A map of original indices only. Never carry a callable or stale resolved values."""
    done, check, unsent = [], [], []
    for entry in report:
        index = entry["step"]
        if entry["status"]=="ok":
            done.append(index)
            continue
        if entry["status"]=="skipped":
            unsent.append({"step":index,"reason":"skipped"})
            continue
        items=entry.get("items") or [entry]
        each="items" in entry
        completed=0
        for j,item in enumerate(items):
            if item.get("status")=="ok":
                completed+=1
                continue
            body=item.get("result")
            if not isinstance(body,dict):
                body={}
            risk=receipt(body)
            row={"step":index}
            if each:row["item"]=j
            for k in ("request_id","receipt_id","retain_request_id","job_id"):
                if body.get(k) is not None:row[k]=str(body[k])
            if not risk.hold and (paused(body) or plan_not_submitted(body) or body.get('outcome')=='not_submitted'):
                unsent.append(dict(row,reason="not_submitted"))
            else:
                check.append(dict(row,reason="unknown" if risk.unknown else "pending" if risk.pending else "failed"))
        if completed:
            done.append({"step":index,"items":[j for j,x in enumerate(items) if x.get("status")=="ok"]})
        if each:
            tail=entry.get("not_run",0)-int(items[-1].get("status")=="deferred" or plan_not_submitted(items[-1].get("result")))
            if tail>0:
                unsent.append(dict(step=index,first_item=len(items),count=tail,reason="unexpanded_tail"))
    out=dict(completed=done,inspect=check,not_sent=unsent,automatic_replay=False)
    if project_id:out["project_id"]=project_id
    return out


async def run(
    steps: list[BatchStep],
    *,
    validate: Validate,
    call: Call,
    guard: Guard | None = None,
    progress: Progress | None = None,
    validate_only: bool = False,
    plannable: Callable[[str, dict[str, Any]], bool] | None = None,
    plan_set: Callable[[list[tuple[str, dict[str, Any]]]], Awaitable[list[tuple[Any, str | None, bool]]]] | None = None,
    stop_on_error: bool = False,
    is_write_call: Callable[[str, dict[str, Any]], bool] | None = None,
    midi_report: str = "full",
) -> dict[str, Any]:
    """Blind d6 (B6): after a failed step, the steps that do not use its result (no ${ref} to it or to a step skipped
    because of it) still run - the batch's independent calls are what the model asked for, and re-sending them cost a
    turn. stop_on_error=True keeps the old rule (everything after the first failure is skipped, except always=true)."""
    planned = plan(steps, validate, guard)
    total = sum(p["calls"] for p in planned)
    if validate_only:
        return {"status": "valid", "steps": planned, "calls_planned": total,
                "note": "Nothing was run. Call again without validate_only to run it."}
    t0 = time.monotonic()
    results: dict[str, Any] = {}  # full results by step id and index, for refs
    report: list[dict[str, Any]] = []
    failed: dict[str, Any] | None = None
    failures: list[dict[str, Any]] = []
    blocked: set[str] = set()  # ids and indexes of steps that failed or were skipped
    calls_run = calls_ok = 0
    pre: dict[tuple[int, int], int] = {}  # positions in the last set sent ahead
    outcomes = []
    risk = Receipt()
    for i, (step, info) in enumerate(zip(steps, planned)):
        entry: dict[str, Any] = {"step": i, "id": info["id"], "tool": info["tool"]}
        report.append(entry)
        # An already submitted plan is independent of the stop-on-error policy for future steps.
        ahead = outcomes[pre[i, 0]] if (i, 0) in pre else None
        if failed is not None and not step.always and not (ahead and ahead[2]):
            uses = sorted(set(info["refs"]) & blocked)
            if stop_on_error or uses:
                entry["status"] = "skipped"
                entry["skipped_because"] = (f"uses the result of step(s) {uses}" if uses else "stop_on_error=true")
                blocked.update({info["id"], str(i)})
                continue
        try:
            each = None
            if step.for_each:
                each = {k: resolve(v, results) for k, v in step.for_each.items()}
                bad = [k for k, v in each.items() if not isinstance(v, list) or not v]
                if bad or len({len(v) for v in each.values()}) != 1:
                    raise StepFailed(f"for_each values must resolve to non-empty lists of equal length ({bad or 'lengths differ'})")
                if calls_run + len(next(iter(each.values()))) > MAX_CALLS:
                    raise StepFailed(f"the batch would exceed {MAX_CALLS} calls")
            resolved_args = resolve(step.args, results)
            resolved_view = {k: v for k, v in resolved_args.items() if find_refs(step.args.get(k))}
            expanded = _expand(step.model_copy(update={"args": resolved_args}), each)
            if plan_set is not None and plannable is not None and failed is None and ahead is None:
                group = _plannable_run(steps, i, validate, guard, plannable)
                if len(group) >= 2:
                    # Allocate the lookup before submitting. Never reconstruct or resend a lost plan.
                    calls = [(n, a) for _, n, a in group]
                    pre = {key: idx for idx, (key, _, _) in enumerate(group)}
                    outcomes = await dispatch_plan(plan_set, calls)
        except (StepFailed, MemoryError) as exc:
            why = str(exc) or type(exc).__name__
            entry.update(status="failed", error=why)
            failures.append({"step": i, "id": info["id"], "tool": info["tool"], "error": why})
            failed = failed or failures[-1]
            blocked.update({info["id"], str(i)})
            continue
        if resolved_view:
            entry["resolved"] = resolved_view
        items: list[dict[str, Any]] = []
        full_items: list[Any] = []
        step_failed = None
        for j, (args, vary) in enumerate(expanded):
            item: dict[str, Any] = {"with": vary} if vary else {}
            if progress is not None:
                verb = info["tool"]
                if verb == "audio_export_render" and args.get("action") == "mixdown_start":
                    verb += " · synchronous mixdown, observe via mixdown_status"
                try:
                    await progress(calls_run, total, f"step {i} {verb} ({calls_run}/{total} sent)")
                except MemoryError:
                    pass  # advisory only, including for calls sent ahead
            calls_run += 1
            compact = args.get("receipt", midi_report) if info["tool"] in MIDI_INSERTS else "full"
            try:
                # a call of a set sent ahead that did not run because an earlier call of the set failed: this step
                # does not use that result (else it was skipped above), so it is sent on its own now
                prior = outcomes[pre[i, j]] if (i, j) in pre else None
                if (prior is not None and not prior[2] and failed is not None and not stop_on_error
                        and not paused(prior[0]) and not plan_not_submitted(prior[0])
                        and not receipt(prior[0]).no_retry and not risk.hold):
                    prior = None
                if prior is not None:
                    result, why_pre, ran = prior
                    if not ran:
                        calls_run -= 1
                    if why_pre is not None and failure_of(result) is None:
                        if isinstance(result, dict):
                            result = {**result, "status": "incomplete", "error": why_pre or "Planned call failed"}
                        else:
                            raise StepFailed(why_pre or "Planned call failed")
                else:
                    name, checked = validate(step.tool, args, False)
                    if guard is not None:
                        checked = guard(name, checked) or checked
                    if name in MIDI_INSERTS and compact in ("ids", "summary"):
                        # Only project the final report. Preserve all row fields for ${id.added.0.id} etc.
                        checked = {k: v for k, v in checked.items() if k != "receipt"}
                    result = await call(name, checked)
                    if paused(result):
                        calls_run -= 1
            except Exception as exc:  # noqa: BLE001 - ToolError/ValueError text is the model-facing error
                step_failed = str(exc) or type(exc).__name__
                item.update(status="failed", error=step_failed)
            else:
                why = failure_of(result)
                if why:
                    if is_write_call is None or is_write_call(info["tool"], args):
                        risk.include(receipt(result))
                    item.update(status="deferred" if paused(result) else "failed", error=why, result=result)
                    step_failed = why
                else:
                    calls_ok += 1
                    try:
                        view = project(result, step.fields) if step.fields else midi_receipt(result, compact)
                        item.update(status="ok", result=view)
                    except MemoryError:
                        # The call completed. Keep its real receipt and reference values, without a second call.
                        item.update(status="ok", result=result, projection_error="MemoryError")
                full_items.append(result)
            items.append(item)
            # Stop expanding at the first error. A result already submitted as part
            # of this same plan must still be accounted for, even after an error.
            if step_failed and not ((i, j + 1) in pre and outcomes[pre[i, j + 1]][2]):
                break
        if each is not None:
            entry["items"] = items
            entry["status"] = "failed" if step_failed else "ok"
            if step_failed:
                held = items[-1]["status"] == "deferred"
                unsent = held or plan_not_submitted(items[-1].get("result"))
                entry["not_run"] = len(next(iter(each.values()))) - len(items) + int(unsent)
                if held:
                    entry.update(status="deferred", resume_at=len(items) - 1)
            full: Any = {"items": full_items}
        else:
            entry.update(items[0])
            full = full_items[0] if full_items else None
        if step_failed:
            failures.append({"step": i, "id": info["id"], "tool": info["tool"], "error": step_failed})
            failed = failed or failures[-1]
            blocked.update({info["id"], str(i)})
        else:
            results[info["id"]] = full
            results[str(i)] = full
    out: dict[str, Any] = {
        "status": "completed" if failed is None else "incomplete",
        "calls_run": calls_run,
        "calls_ok": calls_ok,
        "elapsed_seconds": round(time.monotonic() - t0, 3),
        "steps": report,
    }
    if failed is not None:
        skipped = [e["step"] for e in report if e.get("status") == "skipped"]
        out.update(
            error=f"step {failed['step']} ({failed['tool']}) failed: {failed['error']}",
            failed_step=failed["step"],
            skipped_steps=skipped,
            note=("Completed steps remain applied. Check the failure and any skipped steps before continuing."
                  if stop_on_error else
                  "Independent steps could run. Keep completed changes and check every failed or skipped step."),
        )
        out["failed_steps"] = [f["step"] for f in failures]
        deferred = [e["step"] for e in report if e.get("status") == "deferred"]
        if deferred:
            out["deferred_steps"] = deferred
            out["note"] = ("Deferred calls were not sent. Prior writes stay. For each list resume at resume_at "
                           "(zero based), after checking the affected targets. Do not repeat completed items.")
        from .cooperation import current
        turn = current()
        out["continuation"] = continuation(report, turn.project_id if turn else None)
        if risk.no_retry:
            out.update(risk.flags(), note=risk.advice())
        if len(failures) > 1:
            out["errors"] = [f"step {f['step']} ({f['tool']}): {f['error']}"[:400] for f in failures]
    return out
