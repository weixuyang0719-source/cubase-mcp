#pragma once
#include "bridge-edit-ambient.hpp"
#include "p0_channel_automation_curve_wire.hpp"
#include "p0_channel_automation_curve_profile.hpp"

namespace p0_channel_automation_curve {
using p0_channel_automation::PointWriter;
using p0_channel_automation::Prepared;
using p0_channel_automation::Ref;
using p0_channel_automation::query;
using p0_channel_automation::memoryRead;

template<class T> static bool readField(uintptr_t object, uintptr_t off, T& value) {
    return object && off <= UINTPTR_MAX - object && memoryRead(object + off, &value, sizeof(value));
}
static bool equalField(uintptr_t object, uintptr_t off, uintptr_t expected) {
    uintptr_t found = 0;
    return readField(object, off, found) && found == expected;
}
static bool imageAddress(uintptr_t address, uintptr_t image, bool executable) {
    MEMORY_BASIC_INFORMATION info{};
    if (!address || !VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) ||
        info.Type != MEM_IMAGE || info.State != MEM_COMMIT || uintptr_t(info.AllocationBase) != image ||
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    const DWORD p = info.Protect & 0xff;
    return !executable || p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ ||
           p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}
static bool curveBinary(uintptr_t image) {
    for (const auto& pin : shapePins) {
        unsigned char b[0x150]{};
        if (pin.n > sizeof(b) || !imageAddress(image + pin.rva, image, true) ||
            !memoryRead(image + pin.rva, b, pin.n)) return false;
        uint64_t hash = 14695981039346656037ULL;
        for (unsigned i = 0; i < pin.n; ++i) hash = (hash ^ b[i]) * 1099511628211ULL;
        if (hash != pin.hash) return false;
    }
    return true;
}

// Resolve the same notification recipient as the stock channel automation shape gesture.
// In a normal project lane the +0x230 get resolves the attached element collection,
// not the mixer parameter owner and not a MIDI Part context. Reject the alternate GUI lane.
static uintptr_t notificationOwner(BridgeUnknown* lane, uintptr_t image) {
    const auto gav = uintptr_t(lane);
    if (gav < 0x20 || !equalField(gav, 0, image + 0x6005c08)) return 0;
    const uintptr_t lp = gav - 0x20;
    uint32_t flags = 0;
    uintptr_t attached = 0, table = 0, willChange = 0, didChange = 0;
    if (!equalField(lp, 0, image + 0x6005740) || !readField(lp, 0x78, flags) ||
        (flags & 0x80000) || !equalField(image + 0x6005740, 0x230, image + 0x224d1f0) ||
        !readField(lp, 0x58, attached) || !readField(attached, 0, table) ||
        !imageAddress(table, image, false) || !readField(table, 0xf8, willChange) ||
        !readField(table, 0x50, didChange) || !imageAddress(willChange, image, true) ||
        !imageAddress(didChange, image, true)) return 0;
    using Get = uintptr_t(*)(void*);
    const auto native = reinterpret_cast<Get>(image + 0x224d1f0)(reinterpret_cast<void*>(lp));
    return native == attached ? attached : 0;
}

static bool verifyNativeCommand(uintptr_t image, uintptr_t cmd, uintptr_t point,
                                uintptr_t recipient, uintptr_t detached) {
    return equalField(cmd, 0, image + 0x61cfac8) && equalField(cmd, 0x10, image + 0x61cfbd0) &&
           equalField(image + 0x61cfac8, 0xc8, image + 0x3162bd0) &&
           equalField(image + 0x61cfac8, 0xd0, image + 0x3162c80) &&
           equalField(cmd, 0x28, point) && equalField(cmd, 0x30, point + 0x40) &&
           equalField(cmd, 0x38, recipient) && equalField(cmd, 0x40, detached);
}
static bool queueFrame(BridgeUnknown* agg, uintptr_t image, uintptr_t command) {
    const auto view = uintptr_t(agg);
    if (view < 0x10) return false;
    auto p = view - 0x10;
    uintptr_t macro = 0, head = 0;
    int mode = -1, refs = 0, count = -1;
    if (!equalField(p, 0, image + 0x61d3b68) || !readField(p, 8, refs) || refs != 1 ||
        !readField(p, 0x20, mode) || mode || !readField(p, 0x28, macro)) return false;
    if (!command) return !macro;
    return equalField(macro, 0, image + 0x5ee1460) &&
           equalField(macro, 0x10, image + 0x5ee1568) &&
           equalField(macro, 0x30, image + 0x5f36738) &&
           equalField(image + 0x5f36738, 0xe0, image + 0x4586b30) &&
           readField(macro, 0x40, count) && count == 1 && readField(macro, 0x48, head) &&
           head && equalField(macro, 0x50, head) && equalField(head, 0, 0) &&
           equalField(head, 8, command) && equalField(head, 0x10, 0);
}

static uint64_t curveReceipt = 0;
static size_t curveCount(const ApxFrame& f, uintptr_t id) {
    return std::count_if(f.rows.begin(), f.rows.end(), [&](const ApxRow& row) { return row.id == id; });
}

// The stock command accepts an exact MParamEvent and the notification recipient of its
// typed lane. The caller owns the lane binding, frame checks, history and receipts.
struct NativeCurveCommand {
    uintptr_t nativeCommand = 0, nativePoint = 0, nativeOwner = 0, queuedShape = 0;
    bool shapePlanned = false;

    template<class Stable> const char* stage(BridgeUnknown* generic, BridgeUnknown* lane, BridgeUnknown* edit,
            uintptr_t base, const ShapeSpec& shapeRequest, ApxRow& next, Stable stable) {
        if (!stable() || !queueFrame(edit, base, 0))
            return "channel_automation_curve_exact_point_or_private_edit_required";
        // Stock curve swap ignores a null replacement; a shape-less source is not reversible.
        if (observedKind(next, base) < 0) return "channel_automation_curve_reversible_original_shape_required";
        if (matchesShape(next, shapeRequest, base)) {
            shapePlanned = true;
            return nullptr;
        }

        Ref typed(query(generic, automationPointFloatIID));
        if (!generic || !apxPointRole(generic, typed.get(), base))
            return "channel_automation_curve_typed_MParamEvent_required";
        nativePoint = uintptr_t(generic) - 0x20;
        if (!equalField(nativePoint, 0x40, base + 0x6002ce0) ||
            !equalField(base + 0x6002ce0, 0x18, base + 0x315c880) ||
            !equalField(base + 0x6002ce0, 0x20, base + 0x315c8c0) ||
            !(nativeOwner = notificationOwner(lane, base)))
            return "channel_automation_curve_notify_owner_or_float_curve_role_unqualified";

        // Factory instances are detached. Use the original typed RationalBezier setter
        // only on this new object; never write bytes to an existing automation point.
        using Make = BridgeUnknown**(*)(BridgeUnknown**, int);
        BridgeUnknown* raw = nullptr;
        const auto slotOut = reinterpret_cast<Make>(base + 0x3163380)(&raw, int(shapeRequest.shape));
        const uintptr_t shapeVt = base + (shapeRequest.shape == Shape::Bezier ? 0x5f91908 : 0x61cfdc0);
        if (slotOut != &raw || !raw || !equalField(uintptr_t(raw), 0, shapeVt) ||
            !equalField(shapeVt, 0x10, base + 0x39c19c0))
            return "channel_automation_curve_factory_type_unverified";
        Ref curve(raw);
        if (shapeRequest.shape == Shape::Bezier)
            reinterpret_cast<void(*)(void*,const float*)>(base + 0x31636d0)(raw, shapeRequest.xyw);

        const auto detached = ccReadCurveShape(nullptr, apxMemoryRead, uintptr_t(raw), base);
        if (!detached.available) return "channel_automation_curve_detached_readback_unavailable";
        next.shape = detached.parameterNamesVerified ? 2 : 1;
        next.shapeVT = shapeVt;
        next.interpolatorVT = detached.interpolatorVtable;
        next.xyw[0] = detached.x; next.xyw[1] = detached.y; next.xyw[2] = detached.w;
        if (!matchesShape(next, shapeRequest, base)) return "channel_automation_curve_factory_effect_unverified";
        if (!stable() || notificationOwner(lane, base) != nativeOwner || !queueFrame(edit, base, 0))
            return "channel_automation_curve_stale_before_queue";

        // Exact stock MChangeCurveCommand constructor and native aggregate
        // enqueue. Its Execute swaps the old/new retained objects and native Undo re-executes.
        using Allocate = void*(*)(size_t);
        using Construct = void*(*)(void*,void*,void*,void*,BridgeUnknown* const*);
        using Enqueue = void(*)(void*,void*);
        const auto memory = reinterpret_cast<Allocate>(base + 0x4ccb324)(0x48);
        if (!memory) return "channel_automation_curve_command_allocation_failed";
        const auto command = reinterpret_cast<Construct>(base + 0x3162af0)(
            memory, reinterpret_cast<void*>(nativePoint), reinterpret_cast<void*>(nativePoint + 0x40),
            reinterpret_cast<void*>(nativeOwner), &raw);
        if (command != memory || !verifyNativeCommand(base, uintptr_t(command), nativePoint, nativeOwner, uintptr_t(raw))) {
            if (command == memory && equalField(uintptr_t(command), 0, base + 0x61cfac8) &&
                equalField(base + 0x61cfac8, 0x10, base + 0x1980640))
                reinterpret_cast<BridgeUnknown*>(command)->release();
            return "channel_automation_curve_command_identity_changed";
        }
        auto aggregate = reinterpret_cast<void*>(uintptr_t(edit) - 0x10);
        reinterpret_cast<Enqueue>(base + 0x3183740)(aggregate, command);
        nativeCommand = uintptr_t(command);
        queuedShape = uintptr_t(raw);
        shapePlanned = queueFrame(edit, base, nativeCommand);
        return shapePlanned ? nullptr : "channel_automation_curve_native_macro_rejected";
    }

    bool current(BridgeUnknown* lane, BridgeUnknown* edit, uintptr_t base) const {
        return queueFrame(edit, base, nativeCommand) && (!nativeCommand ||
            (notificationOwner(lane, base) == nativeOwner &&
             verifyNativeCommand(base, nativeCommand, nativePoint, nativeOwner, queuedShape)));
    }
};

struct Writer : PointWriter {
    const Request& shapeRequest;
    NativeCurveCommand curve;

    Writer(uint64_t req, const Request& wire, std::shared_ptr<Prepared> prep)
        : PointWriter(req, wire.point, std::move(prep)), shapeRequest(wire) {}

    const char* stage(int index, const ApxSpec& spec) {
        const int at = apxRowIndex(before, spec.id);
        if (index || canonical.empty() || spec.action != shapeOnly || at < 0 || curveCount(before, spec.id) != 1)
            return "channel_automation_curve_exact_point_or_private_edit_required";
        canonical[0] = before.rows[at];
        BridgeUnknown* generic = nullptr;
        for (auto* held : beforeHeld) if (uintptr_t(held) == spec.id) generic = held;
        return curve.stage(generic, context.lane, edit, base, shapeRequest, canonical[0], [&] { return stableTime(); });
    }

    bool precommit() {
        if (!curve.shapePlanned || canonical.size() != 1 || !stableTime() || !same() ||
            bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) || bridge_edit::top<Entry>(history) != prior ||
            !midiNoteTimeEditModeZero(edit, reinterpret_cast<const unsigned char*>(base)) ||
            !target->capture(queued) || !apxFrameEqual(before, queued) || target->token(queued) != wire.frame ||
            !queueFrame(edit, base, curve.nativeCommand) || !stableTime() ||
            bridge_edit::top<Entry>(history) != prior || !curve.current(context.lane, edit, base)) return false;
        const int at = apxRowIndex(before, canonical[0].id);
        if (at < 0) return false;
        expected = before;
        expected.rows[at] = canonical[0];
        return curve.nativeCommand != 0 || apxFrameEqual(before, expected);
    }

    bool effect() {
        const int at = apxRowIndex(after, wire.edit.edits[0].id);
        return at >= 0 && matchesShape(after.rows[at], shapeRequest, base) && apxFrameEqual(expected, after);
    }
    uint64_t storeReceipt(bool verified, bool reobserved) {
        curveReceipt = PointWriter::storeReceipt(verified, reobserved);
        return curveReceipt;
    }
    uint64_t rememberUnowned() {
        const auto id = storeReceipt(false, false);
        apxReceipt.unowned = true;
        return id;
    }
};

enum class Action { Edit, Undo, Retain, Reconcile };
static void run(FILE* out, void* channels, uint64_t id, const char* wire, Action action, bool dispatchThread) {
    if (!dispatchThread) { controlError(out, "channel_automation_main_dispatch_thread_required"); return; }
    using namespace p0_channel_automation;
    if (action != Action::Edit) {
        PointReceiptRequest receipt;
        if (!parsePointReceipt(wire, receipt) || receipt.number != curveReceipt ||
            !matchesReceiptScope(receipt) || !stableProject(receipt.scope)) {
            controlError(out, "channel_automation_curve_exact_process_project_channel_lane_receipt_required");
            return;
        }
        if (action == Action::Undo) undoExistingAutomationPointEdit(out, receipt.scope.pid, receipt.number);
        if (action == Action::Retain) retainExistingAutomationPointEdit(out, receipt.scope.pid, receipt.number);
        if (action == Action::Reconcile) reconcileExistingAutomationPointEdit(out, receipt.scope.pid, receipt.number);
        return;
    }

    Request command;
    if (!id || !p0_channel_automation_curve::parse(wire, command) || !stableProject(command.point.scope)) {
        controlError(out, "channel_automation_curve_invalid_exact_scope_or_shape");
        return;
    }
    auto prep = std::make_shared<Prepared>();
    if (!automationLaneProfileVerified() || !binary(prep->image, memoryRead) ||
        !apxPointNativeBinary(reinterpret_cast<const unsigned char*>(prep->image)) ||
        !curveBinary(prep->image) || !pendingAllowed(0)) {
        controlError(out, "channel_automation_curve_pinned_engine_and_unencumbered_scope_required");
        return;
    }
    if (!prep->open(channels, command.point.scope)) { controlError(out, prep->error); return; }

    Writer writer(id, command, prep);
    const auto result = apxRunWithValidator(writer, command.point.edit, [](const ApxRequest& r) -> const char* {
        return r.expectedPid && r.expectedProject && r.expectedOwner && r.edits.size() == 1 &&
               r.edits[0].action == shapeOnly && r.edits[0].id && !r.edits[0].time && !r.edits[0].linearGain ?
               nullptr : "channel_automation_curve_single_point_shape_required";
    });
    const auto point = command.point.edit.edits[0].id;
    const auto& observed = result.no_op ? writer.beforeOutput() : writer.afterOutput();
    const auto row = apxRowIndex(observed, point);
    const int kind = row >= 0 && result.readback && observed.complete ?
                     observedKind(observed.rows[row], prep->image) : -1;
    fprintf(out, "\"ok\":%s,\"parameter_key\":\"%s\",\"point_id\":\"%llx\",\"no_op\":%s,"
                 "\"native_command_queued\":%s,\"mutation_submitted\":%s,\"effect_verified\":%s,"
                 "\"independent_readback\":%s,\"native_history_owned\":%s,\"receipt\":%llu,\"shape_kind\":",
            result.error ? "false" : "true", command.point.scope.parameterKey,
            static_cast<unsigned long long>(point), result.no_op ? "true" : "false",
            writer.curve.shapePlanned && writer.curve.nativeCommand ? "true" : "false", result.submitted ? "true" : "false",
            result.effect ? "true" : "false", result.readback ? "true" : "false",
            result.owned ? "true" : "false", static_cast<unsigned long long>(result.receipt));
    jsonString(out, kind < 0 ? nullptr : shapeName(Shape(kind)));
    fputs(",\"shape_xyw\":", out);
    if (kind == int(Shape::Bezier)) {
        const auto& xyw = observed.rows[row].xyw;
        fprintf(out, "[%.9g,%.9g,%.9g]", double(xyw[0]), double(xyw[1]), double(xyw[2]));
    } else fputs("null", out);
    fputs(",\"before\":", out);
    emitPointFrame(out, writer.beforeOutput(), *prep);
    fputs(",\"after\":", out);
    emitPointFrame(out, observed, *prep);
    fputs(",\"error\":", out);
    jsonString(out, result.error);
    if(result.take)bridge_edit::takeReplyFields(out,result.effect,result.takeUnchanged,false);
    automation_lane_display::emit(out, result, writer.project, writer.context.lane);
    fputc('}', out);
}

} // namespace p0_channel_automation_curve

