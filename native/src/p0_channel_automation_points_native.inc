#pragma once
#include "bridge-edit-ambient.hpp"
#include "p0_channel_automation_points_wire.hpp"
#include "p0_channel_automation_points_profile.hpp"

namespace p0_channel_automation {

static bool pendingAllowed(uint64_t self) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerAutomation);
    if (pending.overflow) return false;
    for (unsigned i = 0; i < pending.count; ++i) {
        if (!self || pending.receiptIds[i] != self ||
            strcmp(pending.names[i], "existing_automation_points_including_undone_or_unowned")) return false;
    }
    return true;
}

static bool readWriteFlags(void* channel, float (&flags)[2]) {
    Ref read(parameter(channel, "readEnable")), write(parameter(channel, "writeEnable"));
    if (!read || !write) return false;
    flags[0] = instrumentLoadRaw(read.get());
    flags[1] = instrumentLoadRaw(write.get());
    // Deploy 32: Write may be on (a user edits points with Write armed); both flags must only be readable 0/1.
    return (flags[0] == 0 || flags[0] == 1) && (flags[1] == 0 || flags[1] == 1);
}

static bool projectNotRecording(NativeTransportState& transport) {
    const char* reason = nullptr;
    return readNativeTransport(transport, &reason) ;
}

static int faderMode(const Binding& binding, uintptr_t base) {
    if (!binding.liveParameter || !pointsBinary(base, memoryRead)) return -1;
    auto primary = reinterpret_cast<BridgeUnknown*>(uintptr_t(binding.liveParameter.get()) - parameterInterface);
    if (!vtable(primary, base + faderPrimary) || !vtable(binding.liveParameter.get(), base + faderView) ||
        !automationMethodRvaV2(primary, 0x288 / 8, base, faderLawMode) ||
        !automationMethodRvaV2(binding.liveParameter.get(), 24, base, automation1530::codecMin) ||
        !automationMethodRvaV2(binding.liveParameter.get(), 25, base, automation1530::codecMax)) return -1;
    using Get = float(*)(void*);
    if (slot<Get>(binding.liveParameter.get(), 24)(binding.liveParameter.get()) != 0.0f ||
        slot<Get>(binding.liveParameter.get(), 25)(binding.liveParameter.get()) != 32767.0f) return -1;
    const int mode = slot<int(*)(void*)>(primary, 0x288 / 8)(primary);
    return mode == 0 || mode == 1 ? mode : -1;
}

struct Prepared {
    Scope scope;
    Binding binding;
    uintptr_t image = uintptr_t(GetModuleHandleW(nullptr));
    uint64_t receipt = 0;
    float flags[2]{};
    int gainMode = -1;
    const char* error = nullptr;

    // build 54: the open and every capture run under SEH (they read inside the lane-walk memo's cached window)
    bool open(void* channels, const Scope& target) { bool ok = false; auto body = [&] { ok = openUnguarded(channels, target); };
        if (!nativeGuardedWindow(body, "channel_points_open")) { error = "host_fault_during_cached_read_window_nothing_submitted"; return false; } return ok; }
    bool openUnguarded(void* channels, const Scope& target) {
        scope = target;
        if (!bind(channels, scope, binding, image, error)) return false;
        if (!binding.lane) {
            error = "channel_automation_existing_lane_required";
            return false;
        }
        error = "channel_automation_known_Read_Write_flags_required";
        if (!readWriteFlags(binding.channel, flags)) return false;
        gainMode = gainParameter(scope.parameter) ? faderMode(binding, image) : -1;
        return true;
    }

    bool fresh(Binding& current) {
        auto& timing = channelCaptureTiming;
        ++timing.freshChecks;
        PluginPointDirectory directory;
        error = "channel_automation_project_or_pending_receipt_changed";
        { PhaseTimer t(timing.guards); if (!stableProject(scope) || !pendingAllowed(receipt)) return false; }
        { PhaseTimer t(timing.directory); if (!directory.acquire()) return false; }
        { PhaseTimer t(timing.bind); if (!bind(directory.channels, scope, current, image, error)) return false; }
        PhaseTimer flagsTimer(timing.flags);
        error = "channel_automation_parameter_collection_or_lane_changed";
        if (!sameLane(binding, current)) return false;
        float currentFlags[2]{};
        error = "channel_automation_Read_Write_or_gain_law_changed";
        return readWriteFlags(current.channel, currentFlags) && currentFlags[0] == flags[0] &&
               (gainMode < 0 || faderMode(current, image) == gainMode);
    }

    uint64_t token(const ApxFrame& frame) const {
        uint64_t hash = ppxFrameToken(frame, uintptr_t(binding.liveParameter.get()));
        if (!hash) return 0;
        auto append = [&](const char* data, size_t size) {
            for (size_t i = 0; i < size; ++i) {
                hash ^= static_cast<unsigned char>(data[i]);
                hash *= 1099511628211ULL;
            }
        };
        append(frame.secondsKey.data(), frame.secondsKey.size());
        append(reinterpret_cast<const char*>(&flags[0]), sizeof(flags[0]));
        append(reinterpret_cast<const char*>(&gainMode), sizeof(gainMode));
        return hash ? hash : 1;
    }

    bool capture(ApxFrame& frame, std::vector<BridgeUnknown*>* held = nullptr) { bool ok = false; auto body = [&] { ok = captureUnguarded(frame, held); };
        if (!nativeGuardedWindow(body, "channel_points_capture")) { frame.complete = false; error = "host_fault_during_cached_read_window_nothing_submitted"; return false; } return ok; }
    bool captureUnguarded(ApxFrame& frame, std::vector<BridgeUnknown*>* held) {
        NativeTransportState before{}, after{};
        ++channelCaptureTiming.captures;
        error = "channel_automation_transport_unreadable";
        { PhaseTimer t(channelCaptureTiming.transport); if (!projectNotRecording(before)) return false; }
        Binding current;
        if (!fresh(current)) return false;
        { PhaseTimer t(channelCaptureTiming.pointFrame); if (!pointFrame(scope, current, image, frame, error, held)) return false; }
        Binding confirmed;
        if (!fresh(confirmed) || !sameLane(current, confirmed)) {
            frame.complete = false;
            return false;
        }
        error = "channel_automation_transport_changed_during_point_capture";
        frame.complete = projectNotRecording(after) && transportHeld(after, before);
        return frame.complete;
    }
};

struct PointOwnership {
    uint64_t receipt = 0;
    Scope scope;
};
static PointOwnership pointOwnership;

static bool ownsPointReceipt(uint64_t receipt) {
    return receipt && apxReceipt.valid && apxReceipt.serial == receipt && pointOwnership.receipt == receipt;
}

static bool matchesReceiptScope(const PointReceiptRequest& request) {
    if (!ownsPointReceipt(request.number)) return false;
    const auto& a = request.scope;
    const auto& b = pointOwnership.scope;
    return a.pid == b.pid && a.root == b.root && a.epoch == b.epoch && a.serial == b.serial &&
           !strcmp(a.parameterKey, b.parameterKey);
}

struct PointWriter : ApxBackend {
    std::shared_ptr<Prepared> target;
    const PointRequest& wire;
    std::function<bool(BridgeUnknown*, BridgeUnknown*, uintptr_t, ApxFrame&)> receiptCapture;
    bool changesValue;

    PointWriter(uint64_t requestId, const PointRequest& command, std::shared_ptr<Prepared> prepared)
        : ApxBackend(requestId, prepared->binding.owner.get()), target(std::move(prepared)), wire(command),
          changesValue(std::any_of(command.edit.edits.begin(), command.edit.edits.end(),
                                  [](const ApxSpec& edit) { return writesPointValue(edit.action); })) {}

    const char* open(const ApxRequest&) {
        if (!pendingAllowed(0) || apxReceipt.valid || apxSerial == UINT64_MAX) return "channel_automation_foreign_receipt_pending";
        project = currentProjectOwned();
        if (!project || project != target->binding.project.get() || !stableProject(target->scope))
            return "channel_automation_active_project_changed";
        history = checkedProjectHistory(project, &readError);
        if (!history || !epiHistoryProfile(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))))
            return "channel_automation_idle_verified_history_required";
        takeRec = bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));   // build 43
        auto old = bridge_edit::top<Entry>(history);
        if (old && !(prior = epiRetainHistoryEntry(old))) return "channel_automation_prior_history_unavailable";
        const bool captured = target->capture(before, &beforeHeld);
        endLaneWalkMemo();  // Deploy 22: everything after this point (queue, precommit, readback) walks afresh.
        if (!captured) return target->error;
        if (before.lane != wire.lane || before.owner != wire.edit.expectedOwner || target->token(before) != wire.frame)
            return "channel_automation_target_or_point_frame_changed";
        for (const auto& point : before.rows) if (point.propertyStore) return "channel_automation_unqualified_point_properties";
        for (const auto& edit : wire.edit.edits)
            if (edit.action != 1 && beforeIndex.find(before, edit.id) < 0) return "channel_automation_point_not_in_expected_lane";   // build 53 (B7): hashed

        if (changesValue && wire.valueUnit == PointValueUnit::LinearGain &&
                             (target->gainMode < 0 || automationResolveGainConverterV5(liveBroker, base, converter) ||
                             target->gainMode != converter.mode)) return "channel_automation_fader_gain_law_unqualified";
        context.canonical = owner;
        context.canonical->addRef();
        context.collection = target->binding.collection.get();
        context.collection->addRef();
        context.lane = target->binding.lane.get();
        context.lane->addRef();
        context.key = int(target->scope.parameter.key);
        using Get = BridgeUnknown*(*)(void*, void*);
        context.rootContext = slot<Get>(project, 16)(project, nullptr);
        if (context.rootContext) context.context = slot<Get>(context.rootContext, 3)(context.rootContext, context.lane);
        if (!context.context || automationSecondsContextKey(context.context, base) != before.secondsKey)
            return "channel_automation_exact_point_time_context_changed";
        if (!liveBroker || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&edit) != OK || !edit)
            return "channel_automation_edit_aggregate_unavailable";
        if (!automationMethodRvaV2(edit, 5, base, automation1530::aggregateAdd) ||
            !automationMethodRvaV2(edit, 6, base, automation1530::aggregateRemove) ||
            slot<Result(*)(void*, int)>(edit, 3)(edit, 0) != OK ||
            !midiNoteTimeEditModeZero(edit, reinterpret_cast<const unsigned char*>(base)))
            return "channel_automation_mode_zero_aggregate_required";

        auto kept = target;
        receiptCapture = [kept](BridgeUnknown* p, BridgeUnknown* o, uintptr_t image, ApxFrame& observation) {
            return p == kept->binding.project.get() && o == kept->binding.owner.get() &&
                   image == kept->image && kept->capture(observation);
        };
        sizeFor(wire.edit.edits.size());   // R91 (52.1): detached slots sized with the request
        swprintf_s(label, L"Codex channel automation %lu %llu %llu", GetCurrentProcessId(),
                   static_cast<unsigned long long>(request), static_cast<unsigned long long>(++apxSerial));
        return nullptr;
    }

    bool stableTime() {
        return stableProject(target->scope) && pendingAllowed(0) &&
               automationSecondsContextKey(context.context, base) == before.secondsKey;
    }

    // Build 53 (B6, live d52: channel points ~0.1 s per point): stableTime() (project scope + pending scan + the
    // seconds-context key: two time-context probes) ran twice PER POINT. Staging is synchronous on the bridge thread
    // without pumping messages; the check now runs once before the first staged point and again in precommit (unchanged).
    bool timeChecked = false;
    const char* stage(int index, const ApxSpec& point) {
        if (!timeChecked) { if (!stableTime()) return "channel_automation_project_or_time_context_changed_before_queue"; timeChecked = true; }
        if (!slotOk(index)) return "automation_point_slot_out_of_request_range";   // R91
        auto& row = canonical[index];
        if (point.action != 1) { const int at = beforeIndex.find(before, point.id); if (at < 0) return "channel_automation_point_not_in_expected_lane"; row = before.rows[at]; }
        if (point.action == 1 || point.action == 3 || point.action == 4)
            if (auto error = makeDetached(index, point.time)) return error;
        if (writesPointValue(point.action) && wire.valueUnit == PointValueUnit::LinearGain) {
            double roundtrip = 0;
            if (!automationLinearGainToNativeV5(converter, base, point.linearGain, row.value) ||
                row.value < 0 || row.value > 32767 ||
                !automationNativeToLinearGainV5(converter, base, row.value, roundtrip) ||
                fabs(roundtrip - point.linearGain) > 8e-7 * point.linearGain)
                return "channel_automation_linear_gain_outside_representable_domain";
        } else if (writesPointValue(point.action) &&
                   !encodeStockPointValue(wire.valueUnit, point.linearGain, row.value)) {
            return "channel_automation_stock_value_outside_parameter_domain";
        }
        return queueCanonical(index, point.action, point.id, point.time);
    }

    bool precommit() {
        return stableTime() && same() && !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) &&
               bridge_edit::top<Entry>(history) == prior &&
               midiNoteTimeEditModeZero(edit, reinterpret_cast<const unsigned char*>(base)) &&
               target->capture(queued) && apxFrameEqual(before, queued) && target->token(queued) == wire.frame &&
               apxBuildExpected(before, wire.edit, canonical, expected);
    }
    bool noop() { return apxFrameEqual(before, expected); }
    bool readAfter() { return same() && target->capture(after, &afterHeld); }
    bool recoverImmediately() { return false; }
    uint64_t storeReceipt(bool verified, bool read) {
        const auto id = ApxBackend::storeReceipt(verified, read);
        target->receipt = id;
        pointOwnership = {id, target->scope};
        apxReceipt.capturePolicy.swap(receiptCapture);
        return id;
    }
    uint64_t rememberUnowned() {
        const auto id = storeReceipt(false, false);
        apxReceipt.unowned = true;
        return id;
    }
};

static void emitPointFrame(FILE* f, const ApxFrame& frame, const Prepared& target, AutomationGainConverterV5* converter = nullptr) {
    if (!frame.complete) { fputs("null", f); return; }
    fprintf(f, "{\"owner\":\"%llx\",\"lane\":\"%llx\",\"frame\":\"%llx\",\"points\":",
            static_cast<unsigned long long>(frame.owner), static_cast<unsigned long long>(frame.lane),
            static_cast<unsigned long long>(target.token(frame)));
    apxEmitRows(f, frame, converter);
    fputc('}', f);
}

enum class PointAction { Preview, Edit, Undo, Redo, Retain, Reconcile };

static void pointOperation(FILE* f, void* channels, uint64_t id, const char* wire, PointAction action, bool dispatcherThread) {
    if (!dispatcherThread) { controlError(f, "channel_automation_main_dispatch_thread_required"); return; }
    if (action != PointAction::Preview && action != PointAction::Edit) {
        PointReceiptRequest request;
        if (!parsePointReceipt(wire, request) || !matchesReceiptScope(request) || !stableProject(request.scope)) {
            controlError(f, "channel_automation_exact_process_project_channel_lane_receipt_required");
            return;
        }
        const auto pid = request.scope.pid;
        const auto receipt = request.number;
        if (action == PointAction::Undo) undoExistingAutomationPointEdit(f, pid, receipt);
        if (action == PointAction::Redo) redoExistingAutomationPointEdit(f, pid, receipt);
        if (action == PointAction::Retain) retainExistingAutomationPointEdit(f, pid, receipt);
        if (action == PointAction::Reconcile) reconcileExistingAutomationPointEdit(f, pid, receipt);
        return;
    }

    PointRequest request;
    const bool edit = action == PointAction::Edit;
    if (!(edit ? parsePointEdits(wire, request) : parseScope(wire, request.scope)) ||
        !stableProject(request.scope)) { controlError(f, "channel_automation_invalid_exact_scope_or_point_edit"); return; }
    LaneWalkMemoScope walkMemo;  // read-only stretch: open + preview captures, or open + the edit's before capture
    auto target = std::make_shared<Prepared>();
    if (!automationLaneProfileVerified() || !binary(target->image, memoryRead) ||
        !apxPointNativeBinary(reinterpret_cast<const unsigned char*>(target->image)) || !pendingAllowed(0)) {
        controlError(f, "channel_automation_pinned_point_engine_and_unencumbered_scope_required");
        return;
    }
    if (!target->open(channels, request.scope)) { controlError(f, target->error); return; }

    if (!edit) {
        ApxFrame before, after;
        if (!target->capture(before) || !target->capture(after) || !apxFrameEqual(before, after)) {
            controlError(f, "channel_automation_complete_stable_point_frame_unavailable");
            return;
        }
        AutomationGainConverterV5 converter;
        const bool gain = target->gainMode >= 0 && !automationResolveGainConverterV5(liveBroker, target->image, converter) &&
                          target->gainMode == converter.mode;
        const bool knownProperties = std::none_of(after.rows.begin(), after.rows.end(),
                                                   [](const ApxRow& row) { return row.propertyStore != 0; });
        const auto unit = pointValueUnit(request.scope.parameter);
        const bool stock = unit == PointValueUnit::PanNormalized || unit == PointValueUnit::MuteBinary;
        fprintf(f, "\"ok\":true,\"read_only_project\":true,\"parameter_key\":\"%s\","
                   "\"time_unit\":\"project_canonical_seconds\",\"stored_value_unit\":\"native_float_value\","
                   "\"add_and_set_value\":%s,\"move_and_delete\":%s,\"value_unit\":\"%s\",\"snapshot\":",
                request.scope.parameterKey, (gain || stock) && knownProperties ? "true" : "false",
                knownProperties ? "true" : "false", pointValueUnitName(unit));
        emitPointFrame(f, after, *target, gain ? &converter : nullptr);
        emitChannelCaptureTiming(f);
        fprintf(f, ",\"lane_owner_walks\":%u,\"lane_owner_walks_reused\":%u}", laneWalkMemo.walks, laneWalkMemo.reuses);
        return;
    }

    PointWriter backend(id, request, target);
    const auto result = apxRun(backend, request.edit);
    fprintf(f, "\"ok\":%s,\"parameter_key\":\"%s\",\"no_op\":%s,\"mutation_submitted\":%s,"
               "\"queued_edits\":%d,\"effect_verified\":%s,\"independent_readback\":%s,"
               "\"native_history_owned\":%s,\"receipt\":%llu,\"time_unit\":\"project_canonical_seconds\","
               "\"stored_value_unit\":\"native_float_value\",\"before\":",
            result.error ? "false" : "true", request.scope.parameterKey, result.no_op ? "true" : "false",
            result.submitted ? "true" : "false", result.queued, result.effect ? "true" : "false",
            result.readback ? "true" : "false", result.owned ? "true" : "false",
            static_cast<unsigned long long>(result.receipt));
    auto converter = backend.converter.service ? &backend.converter : nullptr;
    emitPointFrame(f, backend.beforeOutput(), *target, converter);
    fputs(",\"after\":", f);
    emitPointFrame(f, result.no_op ? backend.beforeOutput() : backend.afterOutput(), *target, converter);
    fputs(",\"error\":", f);
    jsonString(f, result.error);
    if(result.take)bridge_edit::takeReplyFields(f,result.effect,result.takeUnchanged,false);
    automation_lane_display::emit(f, result, backend.project, backend.context.lane);
    emitChannelCaptureTiming(f);
    fprintf(f, ",\"lane_owner_walks\":%u,\"lane_owner_walks_reused\":%u}", laneWalkMemo.walks, laneWalkMemo.reuses);
}

} // namespace p0_channel_automation
