"""D93. No host connections. Exercise the facade, the public tool and the wire with a synthetic D79 session."""
import asyncio
from dataclasses import replace
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from cubase_mcp import facade as F, server as S
from cubase_mcp.adapters import export_ops, mixdown_channels as C
from cubase_mcp.core import batch_scope, cooperation, mailbox
from cubase_mcp.core.mailbox import BridgeError, ModalDialogUp
import contextlib, os, struct, threading
from cubase_mcp.core.host import Project

RID = 1234567890123456000

def wave_fixture(path, *, fmt=1, bits=16, payload=bytes(4096)):
    width = bits // 8
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(payload), b"WAVE", b"fmt ", 16,
                         fmt, 1, 48000, 48000 * width, width, bits, b"data", len(payload))
    path.write_bytes(header + payload)


class Host:
    def __init__(self, root):
        self.root = root
        self.project = Project(os.getpid(), threading.get_native_id(), "abc")
        self.expected_project_id = self.project.id
        self.writes = []
        self.mixer_reads = self.transport_reads = self.sessions = 0
        self.playing = self.recording = self.solo = self.mute = False
        self.position = 4.0
        self.on_start = self.before_read = lambda: None
        self.payload = bytes(4096)
        self.after_error = False
        self.role = "OutputChannel"
        self.unchanged = True

    def session(self):
        self.sessions += 1
        return contextlib.nullcontext(self)

    def call(self, wire, writes=False, **kwargs):
        op = wire.partition(":")[0]
        if writes:
            self.writes.append(op)
        p = self.project
        if op == "inspect_mixer_channel_state":
            self.mixer_reads += 1
            if self.mixer_reads > 1 and self.after_error:
                raise BridgeError("observation failed")
            rows = [dict(track_id="a-1", serial=1, name="Stereo Out", kind=self.role, controls=[]),
                    dict(track_id="b-2", serial=2, name="Lead", kind="Synth",
                         controls=[dict(field=field, raw=int(value), key=field, available=True, display_whole=True)
                                   for field, value in (("mute", self.mute), ("solo", self.solo))])]
            return dict(ok=True, read_only=True, writes_performed=0, same_project_verified=True, pid=p.pid,
                        thread=p.thread, build_id=p.build_id, active_root=p.root, channels=rows, channels_total=2,
                        channels_reported=2, complete_channel_census=True, partial_observation=False)
        if op in ("transport_status", "transport_play", "transport_stop"):
            if op == "transport_status":
                self.transport_reads += 1
                self.before_read()
            else:
                self.playing = op == "transport_play"
            return dict(ok=True, accepted=True, completed=True, same_project=True, read_only=not writes,
                        id=1, recording=self.recording, playing=self.playing, position_seconds=self.position,
                        position_unit="seconds")
        if op == "start_headless_audio_export":
            args = dict(kv.split("=", 1) for kv in wire.split(":")[1:])
            self.token = args["status_token"]
            self.path = self.root / (bytes.fromhex(args["file_stem_hex"]).decode() + ".wav")
            self.on_start()
            wave_fixture(self.path, payload=self.payload)
            return self.archive()
        if op == "poll_headless_audio_export":
            return dict(ok=True, id=RID+1, state="completed", terminal=True, target_path=str(self.path),
                        product_unchanged_since_finish=True, ui_max_stall_us=8)
        raise AssertionError("Unexpected call to offline fixture " + op)

    def archive(self):
        return dict(ok=True, state="completed", target_path=str(self.path), id=RID, job_id=19, expected_frames=2048,
                    channel_kind=self.role, active_project_unchanged=self.unchanged, pid=self.project.pid,
                    thread=self.project.thread, protocol=1, main_thread_us=5840, ui_max_stall_us=300, ui_pumped_ticks=3,
                    execution="synchronous_on_bridge_thread")


class Channels(Host):
    def __init__(self, root):
        super().__init__(root)
        self.project = replace(self.project, capabilities=frozenset({"inspect_headless_audio_export_signal_path"}))
        self.payload = b"\x01\x00" * 2048
        self.strips = [("Stereo Out", "OutputChannel"), ("Lead", "Synth"), ("Hat", "AudioChannel"),
                       ("Drums", "GroupChannel"), ("Verb", "FxChannel"), ("In", "InputChannel"),
                       ("Level", "VCAChannel"), ("selected", "SamplerChannel")]
        self.selected = ["b1", "c1", "d1", "e1", "f1"]
        self.started = []
        self.commands = []
        self.complete = True
        self.hook = lambda op, reply: reply
        self.track_rows = 0

    @staticmethod
    def row_token(serial):
        return f"{serial + 9:x}-{serial}"

    def ch(self, n):
        return f"{self.project.id}.{self.row_token(n)}"

    def call(self, wire, writes=False, **kwargs):
        op = wire.split(":")[0]
        self.commands.append(op)
        if op == "inspect_headless_audio_export_signal_path":
            return {"signal_path_supported": True}
        if op == "inspect_native_project_path":
            return {"ok": True, "native_path_verified": True, "path": str(self.root / "sandbox.cpr")}
        if op == F.TRACK_ROWS:
            self.track_rows += 1
            rows = [("a1", "Stereo Out", "", "61e3fd8"),
                    ("b1", "Lead (track)", "native_instrument_track_event", ""),
                    ("c1", "Hat", "native_audio_track_event_UI_subtype_unassessed", ""),
                    ("d1", "Drums", "", "61e3fd8"), ("e1", "Verb", "", "61e3fd8"),
                    ("f1", "Kit", "native_folder_track", ""), ("ab1", "Notes", "native_midi_track_event", "")]
            return {"ok": True, "active_root": self.project.root, "selected_track_refs": self.selected,
                    "selected_set_complete": self.complete,
                    "tree": [dict(name=name, event_ref=ref, formal_track_compatible=True, native_class_family=family,
                                  native_class_rva=rva) for ref, name, family, rva in rows]}
        if op == "inspect_project_track_mixer_identity":
            serial = {"b1": 2, "c1": 3}[wire.split("track_ref=")[1]]
            return {"ok": True, "read_only": True, "join_is_native_identity": True,
                    "channel_handle_verified": True, "channel_track_id": self.row_token(serial)}
        if op == "start_headless_audio_export":
            self.started.append(dict(kv.split("=", 1) for kv in wire.split(":")[1:]))
        reply = super().call(wire, writes=writes, **kwargs)
        if op == "inspect_mixer_channel_state":
            for n, (name, role) in enumerate(self.strips, 1):
                if n > len(reply["channels"]):
                    reply["channels"].append(dict(track_id=self.row_token(n), serial=n, controls=[]))
                reply["channels"][n - 1].update(name=name, kind=role)
            reply.update(channels_reported=len(self.strips), channels_total=len(self.strips),
                         complete_channel_census=self.complete)
        if op == "start_headless_audio_export":
            job = self.started[-1]
            route = job.get("signal_path")
            reply.update(channel_serial=int(job["channel_serial"]), channel_kind=job["expected_channel_kind"],
                         signal_path={"requested": route, "after": route, "applied": True},
                         id=RID + 2 * len(self.started), job_id=len(self.started))
        if op == "poll_headless_audio_export":
            reply.update(id=RID + 2 * len(self.started) + 1, job_id=len(self.started))
        return self.hook(op, reply)


class Tests(unittest.TestCase):
    def setUp(self):
        root = self.enterContext(tempfile.TemporaryDirectory())
        self.host = h = Channels(Path(root))
        self.studio = F.CubaseStudio(h)
        self.addCleanup(self.studio.media.close)
        self.enterContext(patch.object(F, "active_project", return_value=h.project))
        self.enterContext(patch.object(F.CubaseStudio, "_silent_buses", return_value={}))
        self.enterContext(patch.dict(export_ops.PENDING_EXPORTS, clear=True))
        self.enterContext(patch.dict(F._EXPORTED_CHANNELS, clear=True))
        self.args = dict(action="mixdown_start", directory=root, file_stem="demo", start_seconds=0, length_seconds=.1)

    def render(self, **kwargs):
        return self.studio.audio_export_render(**(self.args | kwargs))

    def test_mcp_names_and_ids_one_job_per_channel_dedup_literal_selected_no_mutation(self):
        h = self.host
        h.mute = h.solo = True
        args = self.args | {"channels": ["Lead", h.ch(3), "Verb", "Drums", "selected", h.ch(2), "Stereo Out"]}
        server = S.create_server(self.studio, profile="core")
        out = asyncio.run(server.call_tool("audio_export_render", args)).structured_content
        self.assertEqual(out["status"], "completed", out)
        self.assertEqual(out["verified_count"], 6)
        self.assertEqual([int(row["channel_serial"]) for row in h.started], [2, 3, 5, 4, 8, 1])
        self.assertEqual([row["signal_path"] for row in h.started], ["complete"] * 5 + ["complete_master_fx"])
        self.assertEqual(h.writes, ["start_headless_audio_export"] * 6)
        self.assertEqual([Path(p).name for p in out["target_paths"]][:2], ["demo - Lead.wav", "demo - Hat.wav"])
        self.assertTrue(all(row["verified_poll"]["product_unchanged_since_finish"] for row in out["results"]))
        self.assertEqual(out["results"][0]["requested"], ["Lead", h.ch(2)])
        self.assertEqual(len({row["status_token"] for row in h.started}), 6)

    def test_selection_native_track_bindings_and_single_track_keyword(self):
        h = self.host
        with batch_scope.batch():
            out = self.render(channels="selected", file_stem=None)
        self.assertEqual(h.track_rows, 1)
        self.assertEqual([x["channel_serial"] for x in out["results"]], [2, 3, 4, 5])
        self.assertEqual(out["non_audio_tracks"][0]["name"], "Kit")
        self.assertEqual(Path(out["target_paths"][0]).name, "Lead.wav")
        self.assertEqual(self.render(track="Lead (track)")["channel_serial"], 2)
        self.assertEqual(self.render(channels=[h.project.id + ".c1","Hat"])["channel_count"], 1)

    def test_all_uses_native_mixer_roles_not_inputs_or_vca(self):
        out = self.render(channels="all")
        self.assertEqual([it["channel_serial"] for it in out["results"]], [1, 2, 3, 4, 5, 8])

    def test_explicit_or_empty_selection_never_falls_back_to_master(self):
        h = self.host
        for selection in ([], ["f1"], ["9a11"], None):
            h.selected = selection
            with self.assertRaises((ValueError, BridgeError)):
                self.render(channels="selected")
        h.complete = False
        h.selected = ["c1"]
        for selection in ("selected", "all", []):
            with self.assertRaises((ValueError, BridgeError)):
                self.render(channels=selection)
        self.assertEqual(h.writes, [])

    def test_midi_maps_shared_synth_not_a_solo(self):
        h = self.host
        h.selected = ["ab1", "b1"]
        route = dict(current_destinations=[{"port_ref":"a"}],
                     available_destinations=[{"port_ref":"a","instrument_track_name":"Lead"}])
        with patch.object(F, "read_midi_output_routing", return_value=route):
            out = self.render(channels="selected")
        self.assertEqual(out["completed_count"], 1)
        self.assertIn("other MIDI", out["midi_scope"])
        self.assertEqual(h.writes, ["start_headless_audio_export"])

    def test_same_name_distinct_channels_and_existing_files_get_distinct_paths(self):
        h = self.host
        h.strips[1:3] = [("Bass:/?", "Synth"), ("Bass:/?", "AudioChannel")]
        with self.assertRaises(ValueError):
            self.render(channels=["Drums", "Bass:/?"])
        self.assertFalse(h.started)
        collision = h.root / "demo - Bass___.wav"
        collision.write_bytes(b"my file")
        out = self.render(channels=[h.ch(2), h.ch(3)])
        self.assertEqual([Path(p).name for p in out["target_paths"]], ["demo - Bass___ 2.wav", "demo - Bass___ 3.wav"])
        self.assertEqual(collision.read_bytes(), b"my file")

    def test_unknown_channel_and_different_project_no_fallback_even_when_name_is_known(self):
        h = self.host
        old = f"{h.project.pid}.{h.project.thread}.99.{h.row_token(3)}"
        with patch.dict(F._CHANNEL_NAMES, {(str(h.project.pid), str(h.project.thread), h.row_token(3)):("99","Hat")}):
            for item in ({"channel": old}, {"channels": ["Lead", old]}, {"channels": ["Hat", "Missing"]},
                         {"project_id": "1.2.3", "channels": "selected"}):
                with self.assertRaises((ValueError, BridgeError)):
                    self.render(**item)
        self.assertEqual(h.writes, [])

    def test_paths_map_to_native_flags_never_software_bypass_or_fader_writes(self):
        h = self.host
        for mode, wire in F.CubaseStudio._RENDER_TYPE_SIGNAL_PATH.items():
            result = self.render(channels=["Lead", "Hat"], render_type=mode)
            self.assertEqual(h.started[-1]["signal_path"], wire)
            self.assertEqual(result["results"][0]["requested_render_type"], mode)
        self.assertEqual(h.writes, ["start_headless_audio_export"] * 8)

    def test_thirty_three_distinct_receipts_checked_before_next_job(self):
        h = self.host
        h.strips.extend([(f"Stem{i}", "AudioChannel") for i in range(33)])
        out = self.render(channels=[f"Stem{i}" for i in range(33)])
        self.assertEqual(out["verified_count"], 33)
        self.assertEqual([op for op in h.commands if op.endswith("headless_audio_export")],
                         ["start_headless_audio_export", "poll_headless_audio_export"] * 33)

    def test_one_playback_stop_and_resume_and_silence_nonblocking(self):
        h = self.host
        h.playing = True
        h.payload = bytes(2048)
        out = self.render(channels=["Hat", "Drums"])
        self.assertEqual(h.writes, ["transport_stop", "start_headless_audio_export", "start_headless_audio_export",
                                    "transport_play"])
        self.assertEqual(out["status"], "completed")
        self.assertTrue(out["results"][0]["signal"]["silent"])

    def test_drift_or_manual_drag_leaves_remaining_ids_untouched(self):
        h = self.host
        h.playing = True
        h.on_start = lambda: setattr(h, "mute", not h.mute)
        out = self.render(channels=["Hat", "Lead"])
        self.assertEqual(h.writes, ["transport_stop","start_headless_audio_export"])
        self.assertEqual(out["status"], "incomplete")
        self.assertEqual(out["not_attempted"], [h.ch(2)])
        self.assertTrue(out["collaboration"]["pause"])
        self.assertTrue(h.mute)
        with cooperation.handoffs() as turn, patch.object(cooperation, "captured", return_value=True):
            turn.drag_thread = 7
            out = self.render(channels=["Hat", "Lead"])
        self.assertEqual(out["not_attempted"], [h.ch(3), h.ch(2)])

    def test_mismatch_on_last_job_does_not_claim_verification(self):
        h = self.host
        for op, updates in [("poll", {"product_unchanged_since_finish":False}), ("poll", {"job_id": 234}),
                            ("poll", {"state": "failed"}), ("start", {"active_project_unchanged": False}),
                            ("start", {"channel_serial": 1}), ("start", {"channel_kind": "FxChannel"}),
                            ("start", {"target_path":str(h.root / "wrong.wav")})]:
            def hook(cmd, reply):
                if cmd == f"{op}_headless_audio_export":
                    reply.update(updates)
                return reply
            h.hook = hook
            result = self.render(channels=["Hat"])
            self.assertEqual(result["status"], "incomplete", updates)
            self.assertEqual(result["completed_count"], 1)
            self.assertEqual(result["verified_count"], 0)
            self.assertFalse(result["target_paths"])

    def test_missing_poll_or_dialog_suspends_later_jobs_without_losing_native_receipt(self):
        for exc in (BridgeError("no poll"), ModalDialogUp(897, {"modal_windows": [{"title":"Save"}]})):
            def hook(cmd, reply):
                if cmd.startswith("poll_headless"):
                    raise exc
                return reply
            self.host.hook = hook
            out = self.render(channels=["Drums", "Hat"])
            self.assertEqual(out["not_attempted"], [self.host.ch(3)])
            self.assertIn("poll_unconfirmed", out["verification_issues"])
            self.assertEqual(out["results"][0]["status"], "completed")
            self.assertEqual(out["status"], "incomplete")
            if isinstance(exc, ModalDialogUp):
                self.assertEqual(out["dialogs"], ["Save"])

    def test_pending_archive_is_pollable_never_restarts_the_same_channel(self):
        h = self.host
        def maybe():
            if len(h.started) == 2:
                raise BridgeError("pending", outcome="unknown", request_id=RID)
        h.on_start = maybe
        with patch.object(export_ops, "observe_mixdown_status", return_value={"busy":True}):
            out = self.render(channels=["Lead", "Hat", "Verb"])
            self.assertEqual((out["status"], out["job_id"]), ("running", RID))
            self.assertEqual(out["not_attempted"], [h.ch(5)])
            with patch.object(self.studio, "_export_dialogs", return_value=[]):
                poll = self.studio.audio_export_render("mixdown_poll", job_id=out["job_id"])
            self.assertFalse(poll["terminal"])
            self.assertEqual(len(h.started), 2)
        self.assertEqual(out["remaining_args"]["project_id"], h.project.id)
        self.assertEqual(out["remaining_args"]["channels"], [h.ch(5)])

    def test_response_budget_hands_back_exact_remainder_and_restores_scope(self):
        h = self.host
        with patch.object(C, "monotonic", return_value=0) as clock:
            h.on_start = lambda: setattr(clock, "return_value", 269)
            result = self.render(channels=["Lead","Hat"], render_type="channel_settings", expect_sound=True)
        self.assertEqual(result["reason"], "reply_budget")
        args = result["remaining_args"]
        self.assertEqual(args["channels"], [h.ch(3)])
        self.assertTrue(args["expect_sound"])
        self.assertEqual(self.studio.audio_export_render(**args)["completed_count"], 1)
        self.assertEqual([job["channel_serial"] for job in h.started], ["2","3"])
        s = mailbox.MailboxSession(h.root, timeout=15)
        with C.budget(s, 270):
            self.assertEqual(s.export_deadline, 270)
        self.assertIsNone(s.export_deadline)

    def test_disabled_auto_verify_is_reported_separately(self):
        result = self.render(channels="Hat", auto_verify=False)
        self.assertEqual(result["completed_count"], 1)
        self.assertEqual(result["verified_count"], 0)
        self.assertNotIn("verified_poll", result["results"][0])
        self.assertEqual(result["status"], "completed")

    def test_pending_does_not_change_selection_and_verification_is_explicit(self):
        h = self.host
        for field in ("target_path", "job_id", "product_unchanged_since_finish"):
            def hook(op, reply):
                if op == ("poll_headless_audio_export" if field.startswith("product") else "start_headless_audio_export"):
                    reply.pop(field, None)
                return reply
            h.hook = hook
            out = self.render(channels=["Hat", "Lead"])
            self.assertEqual(out["status"], "incomplete", field)
            self.assertEqual(out["verified_count"], 0)
            self.assertEqual(out["not_attempted"], [h.ch(2)])

    def test_ambiguous_group_channel_cannot_steal_selection_from_vca(self):
        self.host.strips[6] = ("Drums", "VCAChannel")
        self.host.selected = ["d1"]
        with self.assertRaisesRegex(BridgeError, "VCAChannel"):
            self.render(channels="selected")
        self.assertFalse(self.host.writes)

    def test_switch_during_project_folder_default_is_bound(self):
        h = self.host
        with patch.object(F, "active_project", side_effect=[h.project, replace(h.project, root="def")]):
            with self.assertRaisesRegex(ValueError, "not the active project"):
                self.render(channels="selected", directory=None)
        self.assertFalse(h.writes)
        self.assertFalse((h.root / "Mixdown").exists())

    def test_mcp_layer_preserves_explicit_channel_ids_across_project_switch(self):
        h = self.host
        old = f"{h.project.pid}.{h.project.thread}.99.{h.row_token(3)}"
        server = S.create_server(self.studio, profile="core")
        with patch.dict(F._CHANNEL_ID_REMAP, {old: h.ch(3)}):
            from mcp.server.mcpserver.exceptions import ToolError
            with self.assertRaisesRegex(ToolError, "different project"):
                asyncio.run(server.call_tool("audio_export_render", self.args | {"channels": [old]}))
        self.assertFalse(h.started)
