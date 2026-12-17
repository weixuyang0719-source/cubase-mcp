"""D94. Native-shaped in-memory responses only. No host, mailbox files or plugins."""
import contextlib
import unittest
from unittest.mock import patch

from cubase_mcp import facade as F
from cubase_mcp.adapters import plugin_ops as P, plugin_browser as B
from cubase_mcp.core import automation as A, instruments as I
from cubase_mcp.core import transaction as T
from cubase_mcp.core.host import Project
from cubase_mcp.core.mailbox import BridgeError

PROJECT = Project(12, 25, "abc", capabilities=frozenset(
    {"inspect_plugin_automation_lanes", "inspect_channel_automation_lane"}))
TARGET = 36
NATIVE = f"ac-{TARGET}"
CHANNEL = f"{PROJECT.id}.{NATIVE}"
PLUGIN = f"{CHANNEL}.instrument.0.b1.c2"
CID = "A" * 32
NAME = f"Piano {TARGET}"


class Frame:
    capabilities = {"read_batch"}

    def __init__(self):
        self.st = F.CubaseStudio(self)
        self.tree = [dict(name=f"Piano {i}", event_ref=f"{i + 4096:x}", formal_track_compatible=True,
                          native_class_family="native_instrument_track_event") for i in range(1, 51)]
        self.tree.extend(dict(event_ref=f"{i + 8192:x}", native_class_family="audio_event") for i in range(1200))
        self.channels = [dict(name=f"Piano {i}", id=f"{PROJECT.id}.ac-{i}") for i in range(1, 51)]
        self.bind = {node["event_ref"]: f"ac-{i}" for i, node in enumerate(self.tree[:50], 1)}
        self.operations, self.exchanges = [], []
        self.mixer_count = self.slot_count = self.loads = 0
        self.value, self.total, self.controller = .4, 2050, "c2"
        self.cid = CID
        self.fault = None
        self.titles = {}
        self.id_base = 5000

    def session(self):
        return contextlib.nullcontext(self)

    def call(self, command, **opts):
        assert not opts.get("writes")
        self.exchanges.append(command.partition(":")[0])
        if command.startswith("read_batch:items="):
            wires = [bytes.fromhex(c).decode("ascii") for c in command.split("=", 1)[1].split(",")]
            items = list(map(self.one, wires))
            reply = dict(ok=True, read_batch=True, read_only=True, count=len(items), items=items,
                         items_us=[500] * len(items))
            if self.fault == "partial":
                items.pop()
            if self.fault == "switch":
                reply.update(active_root="ffff")
            if self.fault == "wrong_lane":
                for wire, item in zip(wires, items):
                    if ":track_id=ac-7:" in wire:
                        item.update(parameter_key="volume", lane_present=False, points=[])
            return reply
        return self.one(command)

    def one(self, command):
        op, *rest = command.split(":")
        self.operations.append(op)
        args = dict(kv.split("=", 1) for kv in rest if "=" in kv)
        if op == F.TRACK_ROWS:
            return dict(ok=True, tree=self.tree)
        if op == "inspect_project_track_mixer_identity":
            return dict(ok=True, read_only=True, join_is_native_identity=True,
                        channel_handle_verified=True, channel_track_id=self.bind[args["track_ref"]])
        if op == "inspect_instrument_load":
            rows = [dict(track_id=f"ac-{i}", serial=i, current_raw=1, current_uid=CID, selection_result=0,
                         kind="Synth", instrument_key="effectType", key_resolved=True,
                         parameter_class_is_the_selection_class=True, selection_service_available=True,
                         current_raw_finite=True, slot_is_empty=False, current_display_whole=True,
                         current_display="Instrument") for i in range(1, 51)]
            return dict(ok=True, pid=PROJECT.pid, thread=PROJECT.thread, read_only=True, commands_executed=False,
                        slot_index=None, report_cap=None, channels=rows, channels_reported=50, channels_total=50)
        if op == "inspect_channel_automation_lane":
            active = (args["track_id"] in ("ac-7", "ac-10"))
            return dict(ok=True, lane_present=active, parameter_key=args["parameter_key"], points_complete=True,
                        points=[dict(normalized=.3, time=1.0)] if active else [])
        first, limit = int(args["offset"]), int(args["limit"])
        span = range(first, min(self.total, first + limit))
        if op == "inspect_plugin_automation_lanes":
            rows = [dict(sdk_index=i, parameter_id=i+5000, lane="present", point_count=i,
                         title=f"p{i}", title_complete=True, writer_eligible=True) for i in span]
            if self.fault == "stale":
                rows[-1]["parameter_id"] = 9
            if self.fault == "short":
                rows.pop()
            return dict(ok=True, read_only=True, create_called=False, pid=PROJECT.pid, thread=PROJECT.thread,
                        section=args["section"], slot=int(args["slot"]), offset=first, two_complete_scans_agree=True,
                        instance_unchanged=True, node_identity="b1", controller_identity=self.controller,
                        parameter_count=self.total, rows=rows)
        assert op == "inspect_mixer_automation_parameter_bindings", command
        ctx = dict(pid=PROJECT.pid, project_root_token=PROJECT.root, track_id=rest[0], section=args["section"],
                   slot=int(args["slot"]), child=0, controller_source="formal_Instrument_receiver_standard_IEditController",
                   node_identity_token="b1", controller_identity_token=self.controller, reported_parameter_count=self.total)
        if self.fault == "channel_mismatch" and rest[0] == "ac-12":
            ctx.update(track_id="ac-11")
        rows = [dict(sdk_index=i, parameter_id=i+self.id_base, published_parameter_readable=True, normalized=self.value,
                     read_only=False, hidden=False, can_automate=True, title_complete=True, units_complete=True, units="%",
                     title=self.titles.get(i, f"p{i}" if i else "S1 Program Change"), step_count=0) for i in span]
        total = self.total
        if first and self.fault == "count_changed":
            total += 1
            ctx.update(reported_parameter_count=total)
        if first and self.fault == "repeated_id":
            rows[-1].update(parameter_id=self.id_base, hidden=True)
        return dict(ok=True, read_only_project=True, metadata_only=True, controlled_page_state_unchanged=True,
                    main_thread_us=500, project_root_unchanged=True, section=args["section"], slot=int(args["slot"]), child=0, context=ctx,
                    offset=first, reported_parameter_count=total, parameters=rows, has_more=first + len(rows) < total)

    def mixer(self, *args, controls_only=False):
        self.mixer_count += 1
        return dict(channels=[dict(row, role="Synth") for row in self.channels], complete=True, total_channels=50)

    def slots(self, **kwargs):
        self.slot_count += 1
        return dict(instruments=dict(slots=[dict(state="loaded", class_id=self.cid, name="Instrument", channel_id=CHANNEL)]))

    def load(self, *args, **kwargs):
        self.loads += 1
        self.cid = CID
        return dict(status="applied")

    @contextlib.contextmanager
    def setup(self):
        with contextlib.ExitStack() as stack:
            for source in (F._PLUGIN_ID_ALIAS, F._CHANNEL_ID_REMAP, F._PLUGIN_REGISTRY, F._TRACK_CHANNEL_JOIN,
                           F._CHANNEL_NAMES, P._PUBLISHED_CACHE):
                stack.enter_context(patch.dict(source, {}, clear=True))
            if hasattr(P, "_PUBLISHED_COMPLETE"):  # D93 offline comparison only
                stack.enter_context(patch.object(P, "_PUBLISHED_COMPLETE", set()))
            stack.enter_context(patch.object(T, "READ_BATCH", True))
            stack.enter_context(patch.object(F, "active_project", return_value=PROJECT))
            stack.enter_context(patch.object(F, "read_mixer_state", self.mixer))
            F._PLUGIN_REGISTRY[PLUGIN] = {"track_name": NAME}
            F._remember_channel_names(self.channels)
            yield self

    def browser(self):
        with patch.object(self.st, "plugins_read_slots", self.slots), patch.object(self.st, "plugin_load", self.load), \
             patch.object(B, "profile_for", return_value={"class_ids": [CID]}), \
             patch.object(B, "query_for", return_value="preset"), \
             patch.object(B, "load_by_browser", return_value={"status": "loaded"}) as actual:
            result = self.st._load_sound_by_browser({"name": "preset", "_class_id": CID}, {}, NAME, None, "auto")
            assert actual.call_args.kwargs["cid"] == CID
            return result

    def all_slots(self):
        with patch.object(I, "read_mixer_state", self.mixer):
            return self.st.plugins_read_slots(kind="instruments")["instruments"]

    def join(self, label=NAME):
        return self.st._instrument_track_ref(self, PROJECT, label, CHANNEL)[0]

    def read(self, **kw):
        return self.st.plugin_parameters_read(PLUGIN, **kw)

    def lanes(self):
        return A.read_plugin_automation_rows(self, PROJECT, PLUGIN, {5000+i: i for i in range(11, 19)})

    def conflicts(self):
        return self.st._automation_read_conflicts(self, PROJECT, [
            (f"{PROJECT.id}.ac-{i}", f"Piano {i}", "pan") for i in range(1, 13)])


class InteractionTests(unittest.TestCase):
    def setUp(self):
        self.frame = self.enterContext(Frame().setup())

    def test_one_native_identity_even_after_renaming(self):
        f = self.frame
        self.assertEqual(f.join(NAME), f.tree[TARGET-1]["event_ref"])
        self.assertEqual(len(f.operations), 2)
        a, b = f.tree[TARGET-1]["event_ref"], f.tree[1]["event_ref"]
        F._TRACK_CHANNEL_JOIN[(PROJECT.id, a)] = CHANNEL
        f.bind[a], f.bind[b] = f.bind[b], f.bind[a]
        self.assertEqual(f.join(), b)

    def test_mixer_id_needs_unique_binding_not_one_matching_name(self):
        f = self.frame
        original = f.tree[TARGET-1]["event_ref"]
        self.assertEqual(f.join(CHANNEL), original)
        self.assertEqual(f.operations.count("inspect_project_track_mixer_identity"), 50)
        f.bind[f.tree[0]["event_ref"]] = NATIVE
        self.assertRaisesRegex(BridgeError, "unique Instrument", f.join, CHANNEL)
        self.assertRaisesRegex(BridgeError, "unique Instrument", f.join, PROJECT.id + ".ac-99")
        self.assertEqual(f.join(NAME), original)

    def test_duplicate_name_needs_identity(self):
        f = self.frame
        f.tree[0]["name"] = NAME
        self.assertEqual(f.join(), f.tree[TARGET-1]["event_ref"])
        self.assertEqual(len(f.operations), 51)
        f.bind[f.tree[0]["event_ref"]] = NATIVE
        self.assertRaises(BridgeError, f.join)

    def test_browser_one_slot_read_and_new_slot_after_load(self):
        f = self.frame
        self.assertEqual(f.browser()["status"], "loaded")
        self.assertEqual((f.slot_count, f.loads), (1, 0))
        f.cid = "B" * 32
        self.assertEqual(f.browser()["status"], "loaded")
        self.assertEqual((f.slot_count, f.loads), (3, 1))

    def test_direct_read_current_value_and_empty_search_has_hint(self):
        f = self.frame
        for v in [.4, .7]:
            f.value = v
            self.assertEqual(f.read(limit=1)["parameters"][0]["normalized"], v)
        f.operations.clear()
        self.assertIn("note", f.read(query="unmatched"))
        self.assertEqual(len(f.operations), 9)
        self.assertEqual(f.mixer_count, 0)

    def test_stale_controller_does_not_read_new_instance(self):
        f = self.frame
        f.controller = "d3"
        with patch.object(f.st, "_same_instance_plugin_id", return_value=(None, "foreign")):
            self.assertRaisesRegex(BridgeError, "plugin instance changed", f.read)
        self.assertEqual(f.mixer_count, 1)

    def test_reissued_channel_goes_through_normal_resolution(self):
        f = self.frame
        f.controller = "d3"
        new_id = PLUGIN.replace("ac-36", "ac-99").replace(".c2", ".d3")
        note = {"plugin_id_refreshed": {"to": new_id}}
        with patch.object(f.st, "_current_plugin_id", return_value=(new_id, note)):
            result = f.read()
        self.assertEqual(result["plugin_id"], new_id)
        self.assertEqual(result["plugin_id_refreshed"], note["plugin_id_refreshed"])
        self.assertEqual(len(f.operations), 2)

    def test_adjacent_lanes_exact_and_gap_preserved(self):
        f = self.frame
        self.assertEqual([r["point_count"] for r in f.lanes()], list(range(11, 19)))
        self.assertEqual(len(f.exchanges), 1)
        for fault in ("short", "stale"):
            f.fault = fault
            self.assertIsNone(f.lanes())
        f.fault = None
        start = len(f.exchanges)
        rows = A.read_plugin_automation_rows(f, PROJECT, PLUGIN, {5001: 1, 5002: 2, 6990: 1990})
        self.assertEqual(len(rows), 3)
        self.assertEqual(len(f.exchanges) - start, 2)

    def test_all_slots_validate_identity_even_if_batch_partial(self):
        f = self.frame
        response = f.all_slots()
        self.assertTrue(response["complete"])
        self.assertEqual(len(response["slots"]), 50)
        self.assertEqual(response["slots"][TARGET-1]["plugin_id"], PLUGIN)
        self.assertIn("read_batch", f.exchanges)
        self.assertLess(len(f.exchanges), 51)
        f.fault = "partial"
        self.assertEqual(response, f.all_slots())
        f.fault = "channel_mismatch"
        rows = f.all_slots()["slots"]
        self.assertIn("parameter_read_error", rows[11])
        self.assertNotIn("plugin_id", rows[11])
        self.assertEqual(rows[TARGET-1]["plugin_id"], PLUGIN)
        f.fault = None
        f.capabilities = set()
        self.assertEqual(response, f.all_slots())

    def test_mixer_windows_do_not_drop_read_on_lanes(self):
        f = self.frame
        self.assertEqual([r["channel"] for r in f.conflicts()], ["Piano 7", "Piano 10"])
        self.assertLess(len(f.exchanges), 12)
        f.fault = "wrong_lane"
        start = len(f.exchanges)
        self.assertEqual([r["channel"] for r in f.conflicts()], ["Piano 7", "Piano 10"])
        self.assertEqual(f.exchanges[start:].count("inspect_channel_automation_lane"), 1)
        f.fault = "partial"
        self.assertEqual([r["channel"] for r in f.conflicts()], ["Piano 7", "Piano 10"])
        f.fault = "switch"
        self.assertRaises(BridgeError, f.conflicts)

    def test_later_page_rename_and_duplicate_affect_actual_named_writes(self):
        f = self.frame
        f.id_base, f.total = 0, 512
        f.titles = {420: "K420", 485: "K485"}
        request = [F.AgentPluginParamInput(parameter_id="K420", normalized=.45)]
        with F._batch_scope.batch(), patch.object(F, "set_plugin_parameters", return_value={
                 "status": "no_change", "changes": [], "unchanged_parameter_ids": []}) as setter:
            f.st.plugin_parameters_set(PLUGIN, request)
            self.assertEqual(setter.call_args.args[3][0].parameter_id, 420)
            f.titles = {485: "K420", 420: "K485"}
            result = f.st.plugin_parameters_set(PLUGIN, request)
            self.assertEqual(setter.call_args.args[3][0].parameter_id, 485)
            self.assertEqual(result["parameter_names_resolved"][0]["parameter_id"], 485)
            f.titles[420] = "K420"
            with self.assertRaisesRegex(ValueError, "matches 2 parameters"):
                f.st.plugin_parameters_set(PLUGIN, request)
            self.assertEqual(setter.call_count, 2)
            self.assertEqual(len(f.operations), 6)
            f.st.plugin_parameters_set(PLUGIN, [F.AgentPluginParamInput(parameter_id=420, normalized=.45)])
            self.assertEqual(setter.call_args.args[3][0].parameter_id, 420)
            self.assertEqual(len(f.operations), 6)

    def test_inconsistent_pages_cannot_form_a_parameter_listing(self):
        f = self.frame
        f.total = 1024
        for fault, reason in (("count_changed", "count changed"), ("repeated_id", "repeated parameter ID")):
            with self.subTest(fault=fault):
                f.fault = fault
                self.assertIsNone(P._published_parameters(f, PROJECT, PLUGIN, None))
                with self.assertRaisesRegex(BridgeError, reason):
                    P.search_plugin_parameters(f, PROJECT, PLUGIN, query="p1")
                with patch.object(F, "set_plugin_parameters") as setter, self.assertRaises(ValueError):
                    f.st.plugin_parameters_set(PLUGIN, [F.AgentPluginParamInput(parameter_id="p1", normalized=.5)])
                setter.assert_not_called()

    def test_whole_names_only_requests_needed_pages(self):
        f = self.frame
        self.assertEqual(len(P._published_parameters(f, PROJECT, PLUGIN, None)), f.total)
        self.assertEqual(len(f.exchanges), 3)
        f.total = 5
        self.assertEqual(len(P._published_parameters(f, PROJECT, PLUGIN, None)), 5)
        P.forget_published(PLUGIN)
        self.assertIn(5000, P._published_parameters(f, PROJECT, PLUGIN, [5000]))
        self.assertEqual(len(f.exchanges), 5)
