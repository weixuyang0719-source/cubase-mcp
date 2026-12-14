#pragma once
#include "instrument-parameter-deferred-readback.hpp"
#include "plugin-normalized-target.hpp"

static bool reacquireInstrumentBatchTarget(void*, const StripStandardSelector&, const StripStandardTarget&, StripStandardTarget&);

namespace instrument_parameter_edit {

static constexpr char operationPrefix[] = "set_instrument_parameter:";

struct Request {
    unsigned pid = 0;
    unsigned long long root = 0, node = 0, controller = 0;
    StripStandardSelector target{};
    unsigned parameter = 0;
    double desired = 0;
};

static bool parse(const char* wire, Request& request) {
    unsigned long long epoch = 0;
    unsigned bits = 0;
    int consumed = 0;
    if (!wire || strlen(wire) >= 256 ||
        sscanf(wire, "set_instrument_parameter:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:"
                     "node=%llx:controller=%llx:param=%u:value=%8x%n",
               &request.pid, &request.root, &epoch, &request.target.serial, &request.node, &request.controller,
               &request.parameter, &bits, &consumed) != 8 ||
        !consumed || wire[consumed] || !request.pid || !request.root || !epoch || !request.target.serial ||
        !request.node || !request.controller || !pluginValueBitsFinite(bits)) return false;
    char canonical[256]{};
    snprintf(canonical, sizeof(canonical), "set_instrument_parameter:expected_pid=%u:expected_root=%llx:"
             "track_id=%llx-%u:node=%llx:controller=%llx:param=%u:value=%08x",
             request.pid, request.root, epoch, request.target.serial, request.node, request.controller, request.parameter, bits);
    request.target.epoch = epoch;
    request.target.slot = 0;
    request.target.child = 0;
    request.desired = pluginBitsToFloat(bits);
    return !strcmp(wire, canonical) && request.desired >= 0 && request.desired <= 1;
}

struct Parameter {
    int count = 0;
    ControllerParameterInfo info{};
    double value = NAN;
};

struct ParameterIndex { int count; int index; };

static bool observe(void* controller, uint32_t id, Parameter& out, const ParameterIndex* hint = nullptr) {
    out = {};
    out.count = slot<int32_t(*)(void*)>(controller, 8)(controller);
    if (out.count < 1 || out.count > 65536) return false;
    using Info = Result(*)(void*, int32_t, ControllerParameterInfo*);
    const auto getInfo = slot<Info>(controller, 9);
    unsigned matches = 0;
    if (hint && hint->count == out.count && hint->index >= 0 && hint->index < out.count &&
        getInfo(controller, hint->index, &out.info) == OK && out.info.id == id) {
        matches = 1;
    }
    if (!matches) for (int index = 0; index < out.count; ++index) {
        ControllerParameterInfo info{};
        if (getInfo(controller, index, &info) != OK)
            return false;
        if (info.id == id) {
            out.info = info;
            ++matches;
        }
    }
    if (matches != 1 || out.info.stepCount < 0 || !std::isfinite(out.info.defaultNormalizedValue)) return false;
    out.value = slot<double(*)(void*, uint32_t)>(controller, 14)(controller, id);
    return std::isfinite(out.value) && out.value >= 0 && out.value <= 1;
}

static bool activeRootIs(uintptr_t root) {
    auto* project = currentProjectOwned();
    const bool matches = project && reinterpret_cast<uintptr_t>(project) == root;
    if (project) project->release();
    return matches;
}

static bool journal(FILE* file, unsigned long long id, const char* phase, const Request& request,
                    double before, double desired, double observed, const char* error) {
    fprintf(file, "{\"request\":%llu,\"phase\":\"%s\",\"section\":\"Instrument\",\"project_root\":\"%llx\","
            "\"track_id\":\"%llx-%u\",\"node\":\"%llx\",\"controller\":\"%llx\",\"param\":%u,"
            "\"before_normalized\":%.17g,\"target_normalized\":%.17g,\"observed_normalized\":",
            id, phase, request.root, request.target.epoch, request.target.serial, request.node, request.controller,
            request.parameter, before, desired);
    controllerNumber(file, observed);
    fputs(",\"error\":", file);
    jsonString(file, error);
    fputs("}\n", file);
    return pluginJournalCommit(file, ferror(file) ? -1 : 0);
}

// Official SDK slots on the qualified controller and the device's component handler.
struct SdkOps {
    void* controller;
    void* handler;
    bool legacyAdapter = false;
    int32_t begin(uint32_t id) { return slot<Result(*)(void*, uint32_t)>(handler, 3)(handler, id); }
    int32_t set(uint32_t id, double v) { return vst2_parameter_write::setNormalized(controller, id, v, legacyAdapter); }
    double get(uint32_t id) { return slot<double(*)(void*, uint32_t)>(controller, 14)(controller, id); }
    int32_t perform(uint32_t id, double v) { return slot<Result(*)(void*, uint32_t, double)>(handler, 4)(handler, id, v); }
    int32_t end(uint32_t id) { return slot<Result(*)(void*, uint32_t)>(handler, 5)(handler, id); }
    void sleepMs(unsigned ms) { Sleep(ms); }
    uint64_t nowMs() { return GetTickCount64(); }
};

// A deferred-readback edit whose value had not yet reached the controller when the edit request
// returned (DUNE 3: the host forwards performEdit to the processor only after the GUI thread is
// free). The edit stays pending -- visible in the native pending inventory, blocking other
// parameter writes -- until settle_instrument_parameter confirms the requested value (check),
// sends the original value back (undo, then check), or gives the outcome up as unknown.
struct DeferredReceipt {
    bool active = false, undoing = false, matching = false;
    unsigned long long receipt = 0;
    Request request{};
    ControllerParameterInfo info{};
    int count = 0;
    double before = NAN, desired = NAN;
    uint64_t started = 0, matchedSince = 0;
};
static DeferredReceipt deferredReceipt;
static bool deferredPending() { return deferredReceipt.active; }
static unsigned long long deferredSerial() { return deferredReceipt.receipt; }
static constexpr char settlePrefix[] = "settle_instrument_parameter:";
static constexpr unsigned appliedStableMs = 50, restoredStableMs = 300;

// Build 55 (item 4b): the outcome of the last run(), for set_plugin_parameters on an instrument (one run per entry).
struct RunStatus { bool ok = false, submitted = false, deferred = false; const char* error = nullptr; };
static RunStatus& lastRun() { static RunStatus s; return s; }

// Every refusal before the first edit call attests that nothing was submitted.
static void refuse(FILE* file, const char* error) {
    lastRun() = RunStatus{false, false, false, error};
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", file);
    jsonString(file, error);
    fputc('}', file);
}

static void run(FILE* file, void* channels, unsigned long long id, const char* wire, bool guiLease,
                const ParameterIndex* hint = nullptr, const StripStandardTarget* batchOwner = nullptr) {
    lastRun() = RunStatus{};
    Request request;
    if (!id || !parse(wire, request) || request.pid != GetCurrentProcessId() ||
        request.target.epoch != controlEpoch || !guiLease || !activeRootIs(request.root)) {
        refuse(file, "fresh_Instrument_project_channel_device_and_controller_required");
        return;
    }
    static bool busy = false;
    if (busy || collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any()) {
        refuse(file, "instrument_parameter_edit_conflicts_with_pending_edits");
        return;
    }
    struct BusyGuard { bool& busy; ~BusyGuard() { busy = false; } } guard{busy};
    busy = true;

    StripStandardTarget target;
    struct TargetRelease { StripStandardTarget& target; ~TargetRelease() { stripStandardRelease(target); } } release{target};
    const char* reason = nullptr;
    unsigned fullAcquires = 0, scopedAcquires = 0;
    auto acquire = [&](StripStandardTarget& out, const char** error) {
        if (batchOwner && reacquireInstrumentBatchTarget(channels, request.target, *batchOwner, out)) {
            ++scopedAcquires;
            return true;
        }
        ++fullAcquires;
        return mixerInstrumentParameterAcquire(channels, request.target, out, error);
    };
    if (!acquire(target, &reason)) {
        refuse(file, reason ? reason : "instrument_parameter_controller_unavailable");
        return;
    }
    if (reinterpret_cast<uintptr_t>(target.nodeIdentity) != request.node ||
        reinterpret_cast<uintptr_t>(target.controllerIdentity) != request.controller || !activeRootIs(request.root)) {
        refuse(file, "instrument_parameter_instance_changed_refresh_slots");
        return;
    }

    Parameter before;
    if (!observe(target.controller, request.parameter, before, hint)) {
        refuse(file, "instrument_parameter_identity_or_value_unverified");
        return;
    }
    if (before.info.flags & (2 | 16 | (1 << 15))) {
        refuse(file, "instrument_parameter_read_only_hidden_or_program_selector");
        return;
    }
    const double desired = plugin_normalized_target::fromWire(float(request.desired), before.info.stepCount);
    if (fabs(desired - before.value) <= 1e-7) {
        refuse(file, "no_change_requested");
        return;
    }

    // The same qualified Cubase device supplies the official host edit handler.
    const auto handlerResult = reinterpret_cast<BridgeUnknown*>(target.node)->query(
        componentHandlerIID, reinterpret_cast<void**>(&target.handler));
    if (handlerResult != OK || !pluginHandlerAbiMatches(target.handler)) {
        refuse(file, "instrument_parameter_component_handler_qi_failed");
        return;
    }

    // Every independent check reacquires the project, device and official controller
    // and tests the published ID and metadata on the same instance.
    auto observeSame = [&](Parameter& current) {
        if (!activeRootIs(request.root)) return false;
        StripStandardTarget fresh;
        const char* error = nullptr;
        const bool same = acquire(fresh, &error) &&
                          fresh.project == target.project && fresh.channel == target.channel &&
                          fresh.nodeIdentity == target.nodeIdentity && fresh.controllerIdentity == target.controllerIdentity &&
                          observe(fresh.controller, request.parameter, current, hint) && current.count == before.count &&
                          stripStandardInfoEqual(current.info, before.info);
        stripStandardRelease(fresh);
        return same && activeRootIs(request.root);
    };

    wchar_t journalPath[1024]{};
    swprintf_s(journalPath, L"%lsplugin-slot-journal.jsonl", bridgeDir);
    FILE* log = nullptr;
    if (_wfopen_s(&log, journalPath, L"ab") || !log) {
        refuse(file, "plugin_journal_unavailable");
        return;
    }
    struct CloseLog { FILE* file; ~CloseLog() { fclose(file); } } close{log};
    if (!journal(log, id, "param_before", request, before.value, desired, before.value, nullptr)) {
        refuse(file, "plugin_journal_commit_failed");
        return;
    }
    Parameter confirmed;
    if (!observeSame(confirmed) || confirmed.value != before.value ||
        collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any()) {
        refuse(file, "instrument_parameter_target_changed_before_submit");
        return;
    }

    // Immediate controllers keep the exact stripStandardGesture sequence; a controller whose readback
    // only follows the processor (DUNE 3) gets performEdit(requested) and a bounded, stable readback.
    namespace deferred = instrument_parameter_deferred;
    SdkOps ops{target.controller, target.handler};
    // Short in-request wait: enough when the processor applies the edit on the audio thread.
    const deferred::Settle settleConfig{250, 5, 50};
    const auto gesture = deferred::gesture(ops, request.parameter, desired, settleConfig);
    Parameter after;
    const bool same = observeSame(after);
    if (same && gesture.mode == deferred::Mode::Deferred && gesture.error && gesture.perform == OK && gesture.end == OK &&
        !strcmp(gesture.error, "deferred_controller_readback_not_settled") && !deferredReceipt.active &&
        journal(log, id, "param_deferred_pending", request, before.value, desired, after.value, nullptr)) {
        auto& r = deferredReceipt;
        r = DeferredReceipt{};
        r.active = true;
        r.receipt = id;
        r.request = request;
        r.info = before.info;
        r.count = before.count;
        r.before = before.value;
        r.desired = desired;
        r.started = GetTickCount64() - gesture.waitedMs;
        fprintf(file, "\"ok\":false,\"section\":\"Instrument\",\"param_id\":%u,\"before_normalized\":%.17g,"
                "\"target_normalized\":%.17g,\"changed\":false,\"controller_sync_verified\":false,"
                "\"host_notification_attempted\":true,\"same_instance_verified\":true,\"restored\":false,"
                "\"result_unknown\":false,\"deferred_pending\":true,\"receipt_id\":%llu,"
                "\"settle_operation\":\"settle_instrument_parameter:expected_pid=%u:expected_root=%llx:receipt=%llu\","
                "\"after_controller\":",
                request.parameter, before.value, desired, id, request.pid, request.root, id);
        controllerNumber(file, after.value);
        fprintf(file, ",\"readback_mode\":\"%s\",\"accepted_controller_normalized\":", deferred::modeName(gesture.mode));
        controllerNumber(file, gesture.accepted);
        fputs(",\"performed_normalized\":", file);
        controllerNumber(file, gesture.performed);
        fprintf(file, ",\"settle_ms\":%u,\"settle_polls\":%u,\"error\":\"deferred_controller_readback_pending\"}",
                gesture.waitedMs, gesture.polls);
        lastRun() = RunStatus{false, true, true, "deferred_controller_readback_pending"};
        return;
    }
    const bool verified = same && !gesture.error && gesture.controllerVerified && after.value == gesture.after;
    const char* error = verified ? nullptr : gesture.error ? gesture.error : "instrument_parameter_independent_readback_mismatch";
    // Deploy 32: never revert silently. A write Cubase/the plug-in did not confirm in time (DUNE 3 / HALion
    // while stopped: the processor-backed readback does not move) is KEPT and reported as unconfirmed with
    // what was read. The caller may undo explicitly (settle_instrument_parameter action=undo / a new write).
    const bool restored = false;
    const double finalValue = same ? after.value : NAN;
    const bool unconfirmed = !verified && gesture.begin == OK;
    const bool durable = journal(log, id, "param_finished", request, before.value, desired, finalValue, error);
    if (!durable) error = "plugin_finished_journal_commit_failed";
    const bool ok = verified && durable;
    fprintf(file, "\"ok\":%s,\"section\":\"Instrument\",\"param_id\":%u,\"before_normalized\":%.17g,"
            "\"changed\":%s,\"controller_sync_verified\":%s,\"host_notification_attempted\":%s,"
            "\"same_instance_verified\":%s,\"restored\":%s,\"result_unknown\":%s,\"after_controller\":",
            ok ? "true" : "false", request.parameter, before.value,
            std::isfinite(finalValue) && finalValue != before.value ? "true" : "false",
            verified ? "true" : "false", gesture.notificationAttempted ? "true" : "false",
            same ? "true" : "false", restored ? "true" : "false",
            !ok && gesture.begin == OK && !restored ? "true" : "false");
    controllerNumber(file, finalValue);
    if (batchOwner) fprintf(file,",\"batch_rejoins\":%u,\"full_reacquisitions\":%u",scopedAcquires,fullAcquires);
    fprintf(file, ",\"parameter_write_route\":\"%s\"", ops.legacyAdapter ?
            "component_handler_with_cubase_vst2_adapter" : "sdk_edit_controller");
    fprintf(file, ",\"readback_mode\":\"%s\",\"accepted_controller_normalized\":", deferred::modeName(gesture.mode));
    controllerNumber(file, gesture.accepted);
    fputs(",\"performed_normalized\":", file);
    controllerNumber(file, gesture.performed);
    fputs(",\"settled_controller_normalized\":", file);
    controllerNumber(file, gesture.after);
    fprintf(file, ",\"settle_ms\":%u,\"settle_polls\":%u", gesture.waitedMs, gesture.polls);
    fprintf(file, ",\"unconfirmed\":%s,\"write_kept\":%s,\"automatic_restore_attempted\":false",
            unconfirmed ? "true" : "false", gesture.begin == OK ? "true" : "false");
    fputs(",\"error\":", file);
    jsonString(file, error);
    fputc('}', file);
    lastRun() = RunStatus{ok, gesture.begin == OK, false, error};
}

// settle_instrument_parameter:expected_pid=<pid>:expected_root=<hex>:receipt=<id>:action=check|undo|release_unknown
static void settle(FILE* file, void* channels, unsigned long long id, const char* wire, bool guiLease) {
    namespace deferred = instrument_parameter_deferred;
    unsigned pid = 0;
    unsigned long long root = 0, receipt = 0;
    char action[20]{};
    int consumed = 0;
    if (!id || !wire || strlen(wire) >= 200 ||
        sscanf(wire, "settle_instrument_parameter:expected_pid=%u:expected_root=%llx:receipt=%llu:action=%19[a-z_]%n",
               &pid, &root, &receipt, action, &consumed) != 4 || !consumed || wire[consumed]) {
        refuse(file, "invalid_settle_instrument_parameter");
        return;
    }
    const bool check = !strcmp(action, "check"), undo = !strcmp(action, "undo"), giveUp = !strcmp(action, "release_unknown");
    auto& r = deferredReceipt;
    if ((!check && !undo && !giveUp) || !r.active || r.receipt != receipt || pid != GetCurrentProcessId() ||
        root != r.request.root) {
        refuse(file, "exact_pending_instrument_parameter_receipt_required");
        return;
    }
    wchar_t journalPath[1024]{};
    swprintf_s(journalPath, L"%lsplugin-slot-journal.jsonl", bridgeDir);
    FILE* log = nullptr;
    if (_wfopen_s(&log, journalPath, L"ab") || !log) {
        refuse(file, "plugin_journal_unavailable");
        return;
    }
    struct CloseLog { FILE* file; ~CloseLog() { fclose(file); } } close{log};
    const auto& request = r.request;
    auto header = [&](bool ok, bool changed, bool restored, bool unknown, bool pending, double value) {
        fprintf(file, "\"ok\":%s,\"section\":\"Instrument\",\"param_id\":%u,\"before_normalized\":%.17g,"
                "\"target_normalized\":%.17g,\"changed\":%s,\"controller_sync_verified\":%s,"
                "\"host_notification_attempted\":true,\"same_instance_verified\":%s,\"restored\":%s,"
                "\"result_unknown\":%s,\"deferred_pending\":%s,\"undoing\":%s,\"receipt_id\":%llu,"
                "\"receipt_released\":%s,\"readback_mode\":\"deferred_processor_readback\",\"settle_ms\":%llu,"
                "\"after_controller\":",
                ok ? "true" : "false", request.parameter, r.before, r.desired, changed ? "true" : "false",
                ok ? "true" : "false", std::isfinite(value) ? "true" : "false", restored ? "true" : "false",
                unknown ? "true" : "false", pending ? "true" : "false", r.undoing ? "true" : "false", r.receipt,
                pending ? "false" : "true", (unsigned long long)(GetTickCount64() - r.started));
        controllerNumber(file, value);
    };
    auto finish = [&](const char* error) {
        fputs(",\"error\":", file);
        jsonString(file, error);
        fputc('}', file);
    };
    if (giveUp) {
        journal(log, id, "param_deferred_released_unknown", request, r.before, r.desired, NAN,
                "deferred_instrument_parameter_outcome_unknown");
        header(false, false, false, true, false, NAN);
        r = DeferredReceipt{};
        finish("deferred_instrument_parameter_outcome_unknown");
        return;
    }
    if (!guiLease || !activeRootIs(root)) {
        refuse(file, "instrument_parameter_receipt_project_inactive");
        return;
    }
    StripStandardTarget target;
    struct TargetRelease { StripStandardTarget& target; ~TargetRelease() { stripStandardRelease(target); } } release{target};
    const char* reason = nullptr;
    Parameter now;
    const bool same = mixerInstrumentParameterAcquire(channels, request.target, target, &reason) &&
                      reinterpret_cast<uintptr_t>(target.nodeIdentity) == request.node &&
                      reinterpret_cast<uintptr_t>(target.controllerIdentity) == request.controller &&
                      observe(target.controller, request.parameter, now) && now.count == r.count &&
                      stripStandardInfoEqual(now.info, r.info) && activeRootIs(root);
    if (!same) {
        header(false, false, false, false, true, NAN);
        finish("instrument_parameter_receipt_instance_unverified");
        return;
    }
    if (check) {
        const uint64_t t = GetTickCount64();
        const double wanted = r.undoing ? r.before : r.desired;
        const bool match = fabs(now.value - wanted) <= deferred::deferredTolerance;
        if (!match) r.matching = false;
        else if (!r.matching) { r.matching = true; r.matchedSince = t; }
        if (match && t - r.matchedSince >= (r.undoing ? restoredStableMs : appliedStableMs)) {
            const bool applied = !r.undoing;
            const char* error = applied ? nullptr : "deferred_controller_readback_not_settled";
            if (!journal(log, id, "param_finished", request, r.before, r.desired, now.value, error)) {
                header(false, false, false, false, true, now.value);
                finish("plugin_finished_journal_commit_failed");
                return;
            }
            header(applied, applied, !applied, false, false, now.value);
            r = DeferredReceipt{};
            finish(error);
            return;
        }
        header(false, false, false, false, true, now.value);
        finish("deferred_controller_readback_pending");
        return;
    }
    // undo: send the original value through the same official gesture, then wait for check.
    if (!r.undoing) {
        const auto handlerResult = reinterpret_cast<BridgeUnknown*>(target.node)->query(
            componentHandlerIID, reinterpret_cast<void**>(&target.handler));
        if (handlerResult != OK || !pluginHandlerAbiMatches(target.handler)) {
            header(false, false, false, false, true, now.value);
            finish("instrument_parameter_component_handler_qi_failed");
            return;
        }
        SdkOps ops{target.controller, target.handler};
        const auto gesture = deferred::gesture(ops, request.parameter, r.before, deferred::Settle{0, 5, 0});
        if (gesture.begin != OK || gesture.perform != OK || gesture.end != OK) {
            header(false, false, false, gesture.begin == OK, true, now.value);
            finish(gesture.error ? gesture.error : "instrument_parameter_undo_gesture_failed");
            return;
        }
        r.undoing = true;
        r.matching = false;
        journal(log, id, "param_deferred_undo_sent", request, r.before, r.desired, now.value, nullptr);
    }
    header(false, false, false, false, true, now.value);
    finish("deferred_controller_restore_pending");
}

} // namespace instrument_parameter_edit
