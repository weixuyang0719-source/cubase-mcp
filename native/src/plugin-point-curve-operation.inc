#pragma once
#include "bridge-edit-ambient.hpp"
#include "plugin-point-write-operation.inc"
#include "p0_channel_automation_curve_native.inc"
#include "plugin-automation-section-core.hpp"

namespace plugin_point_curve {
using namespace p0_channel_automation_curve;

constexpr char operation[] = "edit_plugin_automation_curve:";
struct Wire {
    PpxWire scope;
    ShapeSpec shape;
    uintptr_t node = 0, controller = 0, owner = 0, collection = 0;
};

static bool parse(const char* command, Wire& wire) {
    if (!command || strncmp(command, operation, sizeof(operation) - 1) || strlen(command) > 950) return false;
    const char* binding = command + sizeof(operation) - 1;
    const char* tail = strstr(binding, ":expected_node=");
    if (!tail) return false;
    const auto preview = "preview_plugin_automation_points:" + std::string(binding, tail);
    Wire parsed;
    // Deploy 18: Insert slots and the Instrument slot share this curve writer (same binding, owner and frame checks).
    const auto& selector = parsed.scope.selector;
    if (!ppxParse(preview.c_str(), false, parsed.scope) ||
        !plugin_automation_section::writerScope(selector.inserts, selector.instrument, selector.target.slot,
                                                selector.target.child) ||
        parsed.scope.loadReceipt) return false;
    const auto fields = apxSplit(tail + 1, ':');
    if (fields.size() < 9 || fields.size() > 10) return false;
    const char* keys[] = {"expected_node=", "expected_controller=", "expected_owner=", "expected_collection=",
                          "expected_lane=", "expected_descriptor=", "expected_frame=", "point_id="};
    uint64_t tokens[8]{};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        const auto prefix = strlen(keys[i]);
        if (fields[i].compare(0, prefix, keys[i]) ||
            !apxUnsignedToken(fields[i].substr(prefix), 16, i == 6 ? UINT64_MAX : UINTPTR_MAX, tokens[i]) ||
            !tokens[i]) return false;
    }
    if (!parseShape(fields, 8, parsed.shape)) return false;
    parsed.node = uintptr_t(tokens[0]);
    parsed.controller = uintptr_t(tokens[1]);
    parsed.owner = uintptr_t(tokens[2]);
    parsed.collection = uintptr_t(tokens[3]);
    auto& edit = parsed.scope.edit;
    edit.expectedLane = uintptr_t(tokens[4]);
    edit.expectedDescriptor = uintptr_t(tokens[5]);
    edit.expectedFrame = tokens[6];
    edit.edits.push_back({shapeOnly, uintptr_t(tokens[7]), 0, 0});
    wire = std::move(parsed);
    return true;
}

struct CurveWriter : PluginPointBackend {
    const Wire& wire;
    NativeCurveCommand curve;

    CurveWriter(uint64_t request, const Wire& source, std::shared_ptr<PluginPointBinding> binding)
        : PluginPointBackend(request, std::move(binding)), wire(source) {}

    const char* stage(int index, const PpxSpec& spec) {
        const int at = apxRowIndex(before, spec.id);
        if (index || canonical.empty() || spec.action != shapeOnly || at < 0 || curveCount(before, spec.id) != 1)
            return "plugin_automation_curve_exact_existing_point_required";
        canonical[0] = before.rows[at];
        BridgeUnknown* generic = nullptr;
        for (auto* held : beforeHeld) if (uintptr_t(held) == spec.id) generic = held;
        return curve.stage(generic, context.lane, edit, base, wire.shape, canonical[0],
                           [&] { return same() && scope->stableProject(); });
    }

    bool precommit() {
        if (!curve.shapePlanned || canonical.size() != 1 || !same() || !scope->stableProject() ||
            bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) || bridge_edit::top<Entry>(history) != prior ||
            !midiNoteTimeEditModeZero(edit, reinterpret_cast<const unsigned char*>(base)) ||
            !scope->capture(queued) || !apxFrameEqual(before, queued) ||
            ppxStateToken(queued, *scope) != pluginRequest.expectedFrame ||
            bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) || bridge_edit::top<Entry>(history) != prior ||
            !curve.current(context.lane, edit, base)) return false;
        const int at = apxRowIndex(before, canonical[0].id);
        if (at < 0) return false;
        expected = before;
        expected.rows[at] = canonical[0];
        return true;
    }

    bool effect() {
        return notificationOwner(context.lane, base) == curve.nativeOwner && apxFrameEqual(expected, after);
    }
};

static void run(FILE* out, void* channels, uint64_t request, const char* command, bool profile, bool dispatchThread) {
    auto refused = [&](const char* reason) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,\"error\":", out);
        jsonString(out, reason);
        fputc('}', out);
    };
    Wire wire;
    if (!request || !parse(command, wire)) {
        refused("plugin_automation_curve_exact_scope_and_shape_required");
        return;
    }
    const auto base = uintptr_t(GetModuleHandleW(nullptr));
    if (!profile || !dispatchThread || wire.scope.edit.expectedPid != GetCurrentProcessId() ||
        !apxPointNativeBinary(reinterpret_cast<const unsigned char*>(base)) || !curveBinary(base)) {
        refused("plugin_automation_curve_native_profile_and_dispatch_required");
        return;
    }
    auto binding = std::make_shared<PluginPointBinding>();
    if (!binding->resolve(channels, wire.scope.selector, wire.scope.edit.expectedRoot, 0)) {
        refused(binding->error);
        return;
    }
    if (uintptr_t(binding->target.nodeIdentity) != wire.node || uintptr_t(binding->target.controllerIdentity) != wire.controller ||
        uintptr_t(binding->owner) != wire.owner || uintptr_t(binding->collectionCanonical) != wire.collection) {
        refused("plugin_automation_curve_exact_instance_or_collection_changed");
        return;
    }
    CurveWriter writer(request, wire, binding);
    const auto result = apxRunWithValidator(writer, wire.scope.edit, [](const PpxRequest& edit) -> const char* {
        return edit.expectedPid && edit.expectedRoot && edit.expectedLane && edit.expectedDescriptor &&
            edit.expectedFrame && edit.edits.size() == 1 && edit.edits[0].action == shapeOnly && edit.edits[0].id ?
            nullptr : "plugin_automation_curve_single_explicit_point_required";
    });
    const auto& after = result.no_op ? writer.beforeOutput() : writer.afterOutput();
    const auto point = wire.scope.edit.edits[0].id;
    const int index = apxRowIndex(after, point);
    const int kind = index >= 0 && result.readback && after.complete ? observedKind(after.rows[index], base) : -1;
    fprintf(out, "\"ok\":%s,\"no_op\":%s,\"submitted\":%s,\"submit_count\":%d,\"queued_edits\":%d,"
                 "\"precommit_unchanged\":%s,\"history_ownership\":%s,\"effect_verified\":%s,"
                 "\"independent_fresh_readback\":%s,\"receipt_id\":%llu,\"receipt_process_id\":%lu,"
                 "\"receipt_preserved\":%s,\"expected_root\":\"%llx\",\"point_id\":\"%llx\","
                 "\"parameter_id\":%u,\"section\":\"%s\",\"slot\":%d,\"child\":0,"
                 "\"node_identity\":\"%llx\",\"controller_identity\":\"%llx\",\"owner_identity\":\"%llx\","
                 "\"collection_identity\":\"%llx\",\"lane_generic\":\"%llx\","
                 "\"descriptor_before\":\"%llx\",\"frame_before\":\"%llx\",\"curve_shape\":",
            result.error ? "false" : "true", result.no_op ? "true" : "false", result.submitted ? "true" : "false",
            result.submitted ? 1 : 0, result.queued, result.precommit ? "true" : "false", result.owned ? "true" : "false",
            result.effect ? "true" : "false", result.readback ? "true" : "false",
            (unsigned long long)result.receipt, (unsigned long)GetCurrentProcessId(), result.receipt ? "true" : "false",
            (unsigned long long)wire.scope.edit.expectedRoot, (unsigned long long)point,
            wire.scope.selector.parameterID,
            plugin_automation_section::name(wire.scope.selector.inserts, wire.scope.selector.instrument),
            wire.scope.selector.target.slot, (unsigned long long)wire.node,
            (unsigned long long)wire.controller, (unsigned long long)wire.owner, (unsigned long long)wire.collection,
            (unsigned long long)wire.scope.edit.expectedLane, (unsigned long long)wire.scope.edit.expectedDescriptor,
            (unsigned long long)wire.scope.edit.expectedFrame);
    jsonString(out, kind < 0 ? nullptr : shapeName(Shape(kind)));
    fputs(",\"time_unit\":\"project_seconds\",\"value_unit\":\"SDK_normalized\",\"continuous_only\":true,"
          "\"automation_read_write_setter_called\":false,\"original_plugin_load_receipt_consumed\":false,"
          "\"canonical_after_points\":", out);
    ppxEmitRows(out, after.complete ? after : ApxFrame{}, binding->codec);
    fputs(",\"before_points\":", out);
    ppxEmitRows(out, writer.beforeOutput(), binding->codec);
    fputs(",\"error\":", out);
    jsonString(out, result.error);
    if(result.take)bridge_edit::takeReplyFields(out,result.effect,result.takeUnchanged,false);
    automation_lane_display::emit(out, result, writer.project, writer.context.lane);
    fputc('}', out);
}
} // namespace plugin_point_curve
