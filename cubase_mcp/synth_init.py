"""Resolve offline starts without implicitly binding an instrument in Cubase."""

from uuid import uuid4

from . import synth_desk as desk
from .synth_codec import FAMILIES, NEXUS, split

_SOURCE_ACTIONS = {
    "inspect", "edit", "params", "audition", "export", "reload_check", "editor",
    "plan", "compare", "capabilities",
}


def family(plugin):
    key = "".join(str(plugin or "").casefold().split())
    if key == "nexus5":
        return NEXUS
    for cid, name in FAMILIES.items():
        if key in (cid.casefold(), name.casefold().replace(" ", "")):
            return cid
    raise ValueError("Specify plugin as class ID or one of " + ", ".join(FAMILIES.values()))


def token(source):
    # Reserve only the literal value. An actual path such as ./init is still a file.
    return isinstance(source, str) and source.casefold() == "init"


def prepare(job):
    """Resolve explicit Init before any selection or live project lookup."""
    action = job.get("action")
    if action != "init" and not token(job.get("source")):
        return job
    if "track" in job or "wire" in job or any(job.get(k) for k in (
        "rack_from", "editor_session", "editor_take", "plugin_id"
    )) or (job.get("source") and not token(job["source"])):
        raise ValueError("Init is a fresh offline instance. Omit the track and other sources. "
                         "Apply the saved output separately to change a track.")
    family(job.get("plugin"))
    if action == "init":
        action = "edit" if job.get("edits") else "params" if job.get("parameters") else "export"
    if action and action not in _SOURCE_ACTIONS:
        raise ValueError("Use edit with plugin and source='init' for an offline patch. "
                         "Apply its output to a track separately.")
    return dict(job, source="init", **({"action": action} if action else {}))


def requested(job, track, action):
    if token(job.get("source")):
        return True
    if track is not None or "track" in job or "wire" in job or not job.get("plugin"):
        return False
    if any(job.get(k) for k in ("source", "rack_from", "editor_session", "editor_take",
                               "rack_bank", "plugin_id")):
        return False
    # Keep the standalone NEXUS routing planner and the capability catalogue file-free.
    if action == "plan":
        return bool(job.get("edits")) and family(job["plugin"]) != NEXUS
    return action in ("inspect", "edit", "params", "audition", "export", "reload_check", "compare")


def capture(cid, checkpoint, report=None):
    try:
        raw, evidence = desk._template_capture(cid, checkpoint)
    except (OSError, ValueError) as exc:
        raise ValueError(f"Cannot start {FAMILIES[cid]} Init in PatchDesk. {exc} "
                         "Use source=<saved preset path> for file edits.") from exc
    module = evidence["module"]
    if split(raw)[0] != cid or module.get("class_id", "").upper() != cid.upper():
        raise ValueError(f"Fresh instance did not match {FAMILIES[cid]}.")
    if report is not None:
        report.update(source_kind="plugin_init", cubase_changed=False, init_module=module)
    return raw


def output():
    return str(desk._home() / "presets" / (uuid4().hex + ".vstpreset"))
