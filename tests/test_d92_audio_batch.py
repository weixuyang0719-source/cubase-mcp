"""Read/write through the actual facade with an in-memory protocol model. No file mailbox."""
from __future__ import annotations

from collections import Counter
from contextlib import nullcontext
import re
import unittest
from unittest.mock import patch

from cubase_mcp import facade as F
from cubase_mcp.adapters import audio_event_ops
from cubase_mcp.core import host
from cubase_mcp.core.arrangement import read_arrangement

OPS = ["inspect_project_track_tree", "inspect_audio_event_geometry", "inspect_audio_event_properties",
       "inspect_audio_event_context_comparison", "inspect_track_preset_job", "inspect_project_history_tops",
       "duplicate_audio_event", "retain_duplicate_audio_event", "import_wav_to_track_headless",
       "retain_wav_import", "undo_wav_import", "reconcile_wav_import", "read_batch"]
PREFIX = "71.72.abc."
TRACK = PREFIX + "ef"
GRID = dict(ppq=480, fast_path_mode=True, fast_path_bpm=120,
            time_signature=dict(crosscheck={"matches": True, "host_constant": 1920},
                                events_complete=True, event_position_native_qualified=True,
                                events=[dict(position_bar_index=0, position_native=0, numerator=4, denominator=4)]))


class MemoryBridge:
    identity = None
    capabilities = ()

    def __init__(self, v2=True, n=420):
        self.v2 = v2
        self.build = "daaa11feed000001" if v2 is True else "bc038de974a91478"
        self.flags = dict(audio_duplicate_batch_v2=True, audio_large_geometry=True,
                          audio_import_track_ref=True) if v2 is True else (
                          {"audio_duplicate_batch_v2": v2} if v2 else {})
        self.starts = {f"{4096+i:x}": i * .25 for i in range(n)}
        self.calls = Counter()
        self.ops = Counter()
        self.batches = []
        self.edits = []
        self.moves = {}
        self.skip = set()
        self.no_graph = self.no_tree = self.bad_context = self.bad_layout = False
        self.studio = F.CubaseStudio(self)

    def session(self):
        return nullcontext(self)

    def tree(self):
        tracks = [dict(event_ref="ef", formal_track_compatible=True, event_path=[0],
                       native_class_family="native_audio_track_event", name="S")]
        tracks += [dict(event_ref="ae", formal_track_compatible=True, event_path=[1])]
        clips = [dict(event_ref=k, parent_event_ref="ef", formal_track_compatible=False,
                      event_path=[0, n], native_concrete_class="MAudioEvent", native_concrete_class_verified=True,
                      typed_content_identity=dict(kind="audio_event", generic_event_id=k, parent_event_ref="ef"))
                 for n, k in enumerate(self.starts) if k not in self.skip]
        parts = [dict(event_ref=f"de{i}", parent_event_ref="ae", formal_track_compatible=False,
                      event_path=[1, i], native_concrete_class="MMidiPartEvent", native_concrete_class_verified=True,
                      typed_content_identity=dict(kind="midi_part", generic_event_id=f"de{i}", parent_event_ref="ae"))
                 for i in range(4)]
        return tracks + clips + parts

    def call(self, command, **kwargs):
        self.calls[command.partition(":")[0]] += 1
        return self.one(command)

    def one(self, command):
        op, _, args = command.partition(":")
        self.ops[op] += 1
        args = dict(a.split("=", 1) for a in args.split(":") if "=" in a)
        r = dict(id=sum(self.ops.values()), pid=71, thread=72, ok=True, read_only=True)
        if op == "read_batch":
            items = [bytes.fromhex(a).decode("ascii") for a in args["items"].split(",")]
            self.batches.append(items)
            return dict(r, read_batch=True, items=[self.one(c) for c in items])
        if op == "status":
            return dict(r, bridge_variant="multi_candidate_v1", build_id=self.build,
                        diagnostic_operations=OPS, **self.flags)
        if op == "inspect_native_project_activation_gate":
            return dict(r, registry=dict(available=True, active_project_root="abc"),
                        registry_stable=True, broker_matches_active_root=True, broker_project_root="abc")
        if op == "inspect_project_history_tops":
            return dict(r, root="abc")
        if op == "inspect_project_track_tree":
            nodes = self.tree()
            return dict(r, nodes=nodes, node_count=len(nodes), expected_pid=71, active_root="abc",
                        active_root_unchanged=True, history_unchanged=True, two_track_snapshots_stable=True,
                        formal_track_children_traversal_complete=not self.no_tree)
        if op == "inspect_project_track_row_selection":
            return dict(r, tree=self.tree())
        if op == "inspect_time_grid":
            return dict(r, **GRID)
        if op == "inspect_audio_event_geometry":
            if self.no_graph and self.edits:
                return dict(r, ok=False)
            records = [dict(event_id=k, event_path=[0, i], state_token="a"*64, project_start_seconds=self.moves.get(k,t),
                            project_end_seconds=self.moves.get(k,t)+.1, complete_known_payload=True,
                            geometry_read_eligible=True, muted=i % 2 == 1) for i, (k,t) in enumerate(self.starts.items())]
            seed = next(a for a in records if a["event_id"] == args["event_id"])
            return dict(r, two_complete_snapshots_stable=True, serialization_called=False, event=seed,
                        all_Audio_events=records, observed_Audio_events=len(records))
        if op == "inspect_audio_event_context_comparison":
            index = int(args["event_path"].split(".")[-1])
            ref = list(self.starts)[index]
            row = dict(known=True, seconds_verified=True, getter_unit="seconds",
                       formal_parent_start_raw={"value":self.starts[ref]}, formal_parent_length_raw={"value":.1})
            return dict(r, expected_pid=71, active_root_unchanged=True, history_unchanged=True,
                        two_comparisons_stable=True, fresh_event_and_context_identity_unchanged=True,
                        event_token="bad" if self.bad_context else ref, event_path=[0,index], first=row, second=row)
        if op == "inspect_audio_event_properties":
            return dict(r, properties=dict(event_ref=args["event_id"], muted=int(args["event_id"],16)%2==1))
        if op == "duplicate_audio_event":
            times = [float(s) for s in args["position_seconds"].split(",")]
            self.edits.append(times)
            refs = []
            for t in times:
                key = f"{4096 + len(self.starts):x}"
                self.starts[key] = t
                refs.append(key)
            if self.v2 is True:
                r["duplicate_timing_ms"] = {"clone": .4, "verify": 1.6}
            return dict(r, submitted=True, effect_verified=True, owned_entry="aa",
                        audio_duplicate_request_id=r["id"], new_event_refs=refs, native_history_owned=True)
        if op == "import_wav_to_track_headless":
            self.edits.append(args)
            if args["track_ref"] != "ef":
                return dict(r, ok=False, submitted=False, error="literal_existing_Audio_track_reference_required_no_fallback")
            return dict(r, submitted=True, effect_verified=True, receipt_id=1234, start_seconds=0., end_seconds=.25,
                        source_channels=2, event_ref="55", import_timing=dict(until_reply_ms=.8))
        if op.startswith("retain_"):
            return dict(r, receipt_released=True, import_timing=dict(until_reply_ms=.1))
        if op == "inspect_project_track_channel_settings":
            return dict(r, kind="audio", track_ref="ba" if self.bad_layout else args["track_ref"],
                        speaker_available=True, channel_count=1, native_speaker_position_codes=[0],
                        registered_native_label="Mono")
        if op == "inspect_project_native_coordinates":
            assert args["values"] == "1920"
            return dict(r, expected_root="abc", coordinate_space="project_absolute",
                        anchor_unchanged=True, tempo_frame_unchanged=True, current_project_unchanged=True,
                        history_unchanged=True, mapper_binding={"map_interface": "ab", "project_root": "abc"},
                        results=[dict(ok=True, requested_native=1920, native_absolute_coordinate=1920,
                                      native_roundtrip_exact=True, returned_native_absolute=1920, project_seconds=2.0)])
        raise AssertionError(command)

    def duplicate(self, count=128):
        return self.studio.audio_event_edit(PREFIX+"1000", "duplicate",
                                            [{"project_seconds": 130.125+i*.25} for i in range(count)])

    def import_one(self, track=TRACK, position="0s"):
        with patch("cubase_mcp.adapters.audio_import_ops.preflight_wav_source", return_value={"channels":2}):
            return self.studio.audio_import(track=track, position=position, source_path=r"C:\mock\example.wav")


class AudioBatchTests(unittest.TestCase):
    def test_requestless_transports_never_share_batch_support_via_reused_id(self):
        from types import SimpleNamespace
        from cubase_mcp.core import transaction
        from unittest.mock import Mock
        a = SimpleNamespace(call=Mock(return_value={"read_batch":True, "items":[{"ok":True}]}))
        b = SimpleNamespace(call=Mock(side_effect=AssertionError("another session negotiated this capability")))
        with patch.dict(host._READ_BATCH_BRIDGE, {"77": True}, clear=True), \
                patch.object(host, "id", return_value=77, create=True), patch.object(transaction, "READ_BATCH", True):
            self.assertIsNone(host._read_frames(b, ["status"]))
            host._remember_batch(a, True)
            self.assertTrue(host._read_frames(a, ["status"])[0]["ok"])
            self.assertIsNone(host._read_frames(b, ["status"]))
            b.call.assert_not_called()
            self.assertEqual(host._READ_BATCH_BRIDGE, {"77": True})
            host._remember_batch(a, False)
            self.assertIsNone(host._read_frames(a, ["status"]))


    def test_large_batch_fresh_readback_and_legacy_capability(self):
        for flag, size, expected in ((True,128,1), (False,16,8), ("true",16,8)):
            with self.subTest(flag=flag):
                s = MemoryBridge(flag)
                out = s.duplicate()
                self.assertEqual((out["status"],out["created"],out["read_back"]), ("applied",128,128))
                self.assertEqual([len(x) for x in s.edits], [size]*expected)
                self.assertEqual(s.ops["inspect_project_track_tree"], 2)
                self.assertEqual(s.ops["inspect_audio_event_geometry"], expected+1)
                self.assertEqual(s.ops["inspect_audio_event_context_comparison"], 0)
                self.assertEqual(s.ops["inspect_audio_event_properties"], 0)
                self.assertEqual(out["undo_steps"], expected)
                if flag is True:
                    self.assertEqual(out["duplicate_timing_ms"], {"clone": .4, "verify": 1.6})
                else:
                    self.assertNotIn("duplicate_timing_ms",out)
                self.assertEqual(len(set(c["event_id"] for c in out["copies"])),128)
                self.assertEqual(out["copies"][-1]["start_seconds"], 161.875)

    def test_two_census_forms_and_segment(self):
        s = MemoryBridge()
        for _ in range(2):
            project = host.active_project(s)
            self.assertEqual(audio_event_ops.duplicate_batch_size(project),512)
        self.assertGreater(s.calls["read_batch"],0)
        out = s.duplicate(513)
        self.assertEqual([len(x) for x in s.edits],[512,1])
        self.assertEqual(out["read_back"],513)
        self.assertEqual([t["first_copy"] for t in out["duplicate_pages"]], [1,513])

    def test_moves_disappearances_and_unstable_inventory(self):
        s = MemoryBridge()
        s.moves["11a4"] = 1.
        s.skip.add("11a5")
        out = s.duplicate()
        self.assertEqual((out["status"],out["read_back"]),("incomplete",126))
        self.assertEqual(len(s.edits),1)
        s = MemoryBridge()
        s.no_tree = True
        out = s.duplicate()
        self.assertEqual((out["status"],out["read_back"]),("incomplete",0))

    def test_ambiguous_receipt_never_replayed_or_removed(self):
        for page in (1, 2):
            s = MemoryBridge()
            call = s.one
            def lose(wire):
                r = call(wire)
                if wire.startswith("duplicate_audio_event:") and len(s.edits) == page:
                    raise F.BridgeError("lost", request_id=881, outcome="unknown")
                return r
            s.one=lose
            out=s.duplicate(513)
            self.assertEqual((out["status"],out["result_unknown"]),("incomplete",True))
            self.assertEqual(len(s.edits),page)
            self.assertEqual(out["request_id"],"881")
            self.assertEqual(out["created"],512*(page-1))
            self.assertEqual(s.calls["delete_audio_events"],0)
            self.assertFalse(out["automatic_retry_allowed"])

    def test_new_ids_survive_modal_readback_and_duplicate_receipts(self):
        for modal in (True,False):
            s=MemoryBridge()
            call=s.one
            def change(wire):
                if modal and wire.startswith("inspect_project_track_tree:") and s.edits:
                    raise F.ModalDialogUp(999,{})
                r=call(wire)
                if not modal and wire.startswith("duplicate_audio_event:"):
                    r["new_event_refs"][1]=r["new_event_refs"][0]
                return r
            s.one=change
            out=s.duplicate()
            self.assertEqual(out["status"],"incomplete")
            self.assertFalse(out["automatic_retry_allowed"])
            self.assertEqual(len(s.edits),1)
            if modal:
                self.assertIn("modal_dialog_open",out["readback_error"])
                self.assertEqual(len(out["copies"]),128)
            else:
                self.assertTrue(out["result_unknown"])

    def test_context_fallback_is_targeted_and_checks_identity(self):
        for bad in (False, True):
            s = MemoryBridge()
            s.no_graph, s.bad_context = True, bad
            out = s.duplicate()
            self.assertEqual(out["read_back"],0 if bad else 128)
            self.assertEqual(s.ops["inspect_audio_event_context_comparison"],128)
            self.assertEqual(s.ops["inspect_audio_event_properties"],0)
            self.assertEqual(s.calls["read_batch"],16)
            self.assertEqual(len(s.edits),1)

    def test_public_arrangement_preserves_event_mute_and_offsets(self):
        s = MemoryBridge(n=548)
        result = read_arrangement(s,host.active_project(s),[TRACK],offset=512,limit=64)
        self.assertTrue(result["timing_complete"])
        self.assertEqual(result["total_items"],548)
        self.assertEqual([a["muted"] for a in result["items"]], [False,True]*18)
        self.assertEqual((s.ops["inspect_audio_event_geometry"],s.ops["inspect_audio_event_properties"]),(1,0))

    def test_older_bridge_and_explicit_disablement_are_respected(self):
        for build in ("12345678", "bc038de974a91478"):
            s = MemoryBridge(False, n=548)
            s.build = build
            if build == "bc038de974a91478":
                s.flags.update(audio_large_geometry=False, audio_import_track_ref=False)
            result = read_arrangement(s, host.active_project(s), [TRACK], offset=512, limit=64)
            self.assertEqual(s.ops["inspect_audio_event_geometry"],0)
            self.assertEqual(s.ops["inspect_audio_event_context_comparison"],36)
            self.assertEqual([a["muted"] for a in result["items"]], [False,True]*18)
            self.assertEqual(s.import_one()["status"],"imported")
            self.assertEqual(s.ops["inspect_project_track_row_selection"],1)

    def test_plan_fallback_only_before_dispatch(self):
        from cubase_mcp.adapters.audio_plan import AudioPlan, PlanFallback
        from types import SimpleNamespace
        stub = SimpleNamespace(capabilities={"transaction"})
        calls=[("audio_event_edit", {"event": PREFIX+"1000","action":"duplicate","position":["2:1"]})]
        project=host.Project(71,72,"abc")
        plan=AudioPlan(F.CubaseStudio,stub,project,calls)
        with patch.object(plan,"_context",side_effect=PlanFallback("cannot plan")):
            with self.assertRaises(PlanFallback):
                plan.run()
        def fail_after_write():
            plan.write_started=True
            plan.transactions.append({"id":7,"state":"committed"})
            plan.calls[0].items=[(0,1,"duplicate_audio_event")]
            plan._replies={0:[{"new_event_refs":["bb"]}]}
            raise PlanFallback("partial read")
        with patch.object(plan,"_execute",side_effect=fail_after_write):
            answer=plan.run()[0]
        self.assertEqual(answer["reported_event_ids"], [PREFIX+"bb"])
        self.assertFalse(answer["automatic_retry_allowed"])
        self.assertEqual(answer["status"],"incomplete")
        self.assertEqual(plan.summary["transactions"][0]["id"],7)

    def test_raised_readback_errors_never_discard_a_completed_duplicate_or_retry(self):
        from cubase_mcp.adapters.audio_plan import AudioPlan, _CallInvalid
        from types import SimpleNamespace
        faults = (F.BridgeError("lost read", request_id=32, pending_batch={"receipt": 19}),
                  F.ModalDialogUp(33, {}), _CallInvalid("read-back identity changed"))
        for fault in faults:
            with self.subTest(kind=type(fault).__name__):
                stub = SimpleNamespace(capabilities={"transaction"})
                calls = [("audio_event_edit", {"event": PREFIX+"1000", "action":"duplicate", "position":["2:1"]})]
                plan = AudioPlan(F.CubaseStudio, stub, host.Project(71,72,"abc"), calls)
                with patch.object(plan, "_execute", side_effect=fault):
                    with self.assertRaises(type(fault)):
                        plan.run()
                def sent():
                    plan.write_started = True
                    plan.transactions.append({"id": 7, "state": "committed"})
                    plan.calls[0].items = [(0,1,"duplicate_audio_event"), (0,2,"duplicate_audio_event")]
                    plan._replies = {0:[{"new_event_refs":["bb"]},{"new_event_refs":42}]}
                    raise fault
                with patch.object(plan, "_execute", side_effect=sent) as execute:
                    answer = plan.run()[0]
                    execute.assert_called_once()
                self.assertEqual(answer["reported_event_ids"], [PREFIX+"bb"])
                self.assertFalse(answer["automatic_retry_allowed"])
                self.assertEqual(answer["status"], "incomplete")
                self.assertTrue(answer["result_unknown"])
                self.assertEqual(plan.summary["transactions"][0]["id"], 7)
                if isinstance(fault, F.ModalDialogUp):
                    self.assertTrue(answer["modal_dialog_open"])
                    self.assertEqual(answer["interrupted_request_id"], "33")
                if isinstance(fault, F.BridgeError):
                    self.assertEqual(answer["pending_batch"], {"receipt":19})

    def test_converted_wav_and_track_survive_missing_receipt(self):
        from pathlib import Path
        from cubase_mcp.core import wav_convert
        refusal = {"status":"incomplete", "submitted":False, "pool_attachment_attempted":False,
                   "error":"WAV_sample_rate_differs_from_active_project_and_conversion_not_supported"}
        for second in ({"status":"incomplete", "error":"retain failed", "receipt_id":88,
                        "request_id":"302", "submitted":True, "pool_attachment_attempted":True},
                       F.BridgeError("timeout", outcome="unknown", request_id=302)):
            st=MemoryBridge().studio
            with (patch.object(st,"_new_track_for",return_value={"id":TRACK}),
                  patch.object(st,"_drop_created_track") as drop,
                  patch.object(st,"_audio_import_raw",side_effect=[refusal,second]) as raw,
                  patch.object(st,"_project_folder",return_value=Path("offline")),
                  patch.object(st,"_project_audio_folder_rate",return_value=48000),
                  patch.object(wav_convert,"read_wav_header",return_value={"sample_rate":44100}),
                  patch.object(wav_convert,"convert_wav",return_value={"file":"converted.wav"}),
                  patch.object(Path,"unlink") as remove):
                out=st.audio_import(source_path="original.wav")
            remove.assert_not_called()
            drop.assert_not_called()
            self.assertEqual(out["created_track"]["id"],TRACK)
            self.assertTrue(out["conversion_file_preserved"])
            self.assertEqual(str(out["request_id"]),"302")
            self.assertEqual(raw.call_count,2)
            if isinstance(second,dict):
                self.assertEqual(out["receipt_id"],88)

    def test_track_reference_native_check_names_and_layout(self):
        for track in (TRACK,"S"):
            s = MemoryBridge()
            out = s.import_one(track)
            self.assertEqual(s.ops["inspect_project_track_row_selection"], int(track=="S"))
            self.assertEqual(s.edits[0]["track_ref"],"ef")
            self.assertEqual(out["status"], "imported")
            self.assertEqual((out["target_channels"],out["source_channels"],out["downmix_possible"]),(1,2,True))
            self.assertEqual((out["import_timing"]["until_reply_ms"],out["retain_timing"]["until_reply_ms"]),(.8,.1))
            self.assertEqual(out["duration_ticks"],240)
        s = MemoryBridge()
        s.bad_layout=True
        result=s.import_one()
        self.assertIsNone(result["target_channels"])
        self.assertEqual(result["status"],"imported")
        s = MemoryBridge()
        self.assertEqual(s.import_one(PREFIX+"af")["status"],"incomplete")
        s = MemoryBridge()
        with self.assertRaises(F.BridgeError):
            s.import_one("71.72.def.ef")
        self.assertFalse(s.edits)
        s = MemoryBridge()
        s.import_one(position="2:1")
        self.assertEqual(float(s.edits[0]["position_seconds"]),2.)

if __name__ == "__main__":
    unittest.main()
