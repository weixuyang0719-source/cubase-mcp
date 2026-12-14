#pragma once
#include "mixer-field-cas-core.hpp"

namespace mixer_field_cas {

struct Owned {
    BridgeUnknown* value;
    explicit Owned(BridgeUnknown* p = nullptr) : value(p) {}
    ~Owned() { if (value) value->release(); }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
};

struct Observation {
    float raw = NAN;
    float read = NAN;
    float write = NAN;
    float record = NAN;
    float monitor = NAN;
    char display[1024]{};
    bool displayComplete = false;
};

static float readRelated(void* channel, const char* key) {
    Owned p(parameterInScope(channel, key, nullptr, 0, nullptr));
    return p.value ? instrumentLoadRaw(p.value) : NAN;
}

// Only on an explicitly guarded Mute. No display formatting or send/plug-in traversal.
static bool sameSoloContext(void* channels, unsigned long long expected) {
    const int count = slot<int32_t(*)(void*)>(channels, 10)(channels);
    if (count < 0 || count > bridge_ceiling::kMixerChannels) return false;
    SoloContext context;
    for (int i = 0; i < count; ++i) {
        void* ch = slot<void*(*)(void*, int32_t)>(channels, 11)(channels, i);
        int handle = ch ? handleFor(ch) : -1;
        if (handle < 0) return false;
        context.addChannel(channelHandles[handle].serial);
        for (int field : {3, 8}) {
            Owned p(parameterInScope(ch, mixerSceneKeys[field], nullptr, 0, nullptr));
            context.addSwitch(p.value != nullptr, p.value ? instrumentLoadRaw(p.value) : 0);
        }
    }
    return context.value() == expected;
}

static void emitObservation(FILE* f, const Request& req, const Observation& state) {
    fputs("{\"raw\":", f);
    controllerNumber(f, state.raw);
    fputs(",\"display\":", f);
    if (state.displayComplete) emitUtf8(f, state.display);
    else fputs("null", f);
    if (req.definition->domain == Domain::SendPosition) {
        fputs(",\"position\":", f);
        jsonString(f, sendPosition(state.raw));
    }
    if (isAutomationWrite(req)) {
        fputs(",\"automation_read_raw\":", f);
        controllerNumber(f, state.read);
        fputs(",\"automation_write_raw\":", f);
        controllerNumber(f, state.write);
    }
    if (!strcmp(req.field, "recordEnable") || !strcmp(req.field, "monitor")) {
        fputs(",\"record_enable_raw\":", f);
        controllerNumber(f, state.record);
        fputs(",\"monitor_raw\":", f);
        controllerNumber(f, state.monitor);
    }
    fputc('}', f);
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"mutation_submitted\":false,\"setter_calls\":0,"
          "\"effect_verified\":false,\"result_unknown\":false,\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void emitCompensationStep(FILE* f, const Request& req, const char* field, int slotIndex,
                                 float expected, float value, int expectedRead = -1) {
    fprintf(f, "\"set_mixer_field_raw:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:field=%s:"
               "send_slot=%d:expected_raw=%.9g:value=%.9g",
            req.pid, req.root, req.epoch, req.serial, field, slotIndex, double(expected), double(value));
    if (expectedRead >= 0) fprintf(f, ":expected_read=%d", expectedRead);
    fputc('"', f);
}

static void emitCompensation(FILE* f, const Request& req, const Observation& before, const Observation& after) {
    fputs("{\"kind\":\"conditional_parameter_restore\",\"atomic\":false,\"scope\":", f);
    jsonString(f, isAutomationWrite(req) ? "target_channel_read_and_write_modes" : "requested_field_only");
    fputs(",\"operations\":[", f);
    if (before.raw != after.raw) {
        emitCompensationStep(f, req, req.field, req.slot, after.raw, before.raw,
                             isAutomationWrite(req) ? int(after.read) : -1);
        // W off preserves R. If W on enabled R, explicitly restore R only
        // after the first guarded W-off command reports verified completion.
        if (isAutomationWrite(req) && before.read != after.read) {
            fputc(',', f);
            emitCompensationStep(f, req, "readEnable", 0, after.read, before.read);
        }
    }
    fputs("]}", f);
}

} // namespace mixer_field_cas

static void setMixerFieldRaw(FILE* f, void* channels, unsigned long long requestId, const char* op) {
    using namespace mixer_field_cas;
    Request req;
    if (!requestId || !parse(op, req)) { refuse(f, "invalid_mixer_field_raw_request"); return; }
    if (req.pid != GetCurrentProcessId() || req.epoch != controlEpoch) {
        refuse(f, "mixer_field_session_changed");
        return;
    }
    NativeProjectActivationRuntime runtime;
    const auto registry = runtime.snapshot();
    auto registryCurrent = [&]() {
        const auto broker = runtime.brokerRoot();
        const auto current = runtime.snapshot();
        return nativeActivationSameRegistry(registry, current) && runtime.brokerAvailable() &&
               registry.activeRoot == req.root && broker == req.root && !current.busy && !current.blocked;
    };
    if (!registryCurrent()) { refuse(f, "mixer_field_active_project_changed"); return; }
    NativeTransportState transport;
    const char* why = nullptr;
    if (!req.inspect && (!readNativeTransport(transport, &why) )) {
        refuse(f, "mixer_field_transport_unreadable");
        return;
    }
    Owned project(pluginCurrentProjectIdentity());
    auto* channel = pluginResolveChannel(channels, req.serial);
    Owned channelIdentity(pluginStandardIdentity((BridgeUnknown*)channel));
    if (!project.value || !channel || !channelIdentity.value) {
        refuse(f, "mixer_field_project_or_channel_unavailable");
        return;
    }
    auto current = [&]() {
        NativeTransportState t;
        return req.epoch == controlEpoch && registryCurrent() && pluginSameProject(project.value) &&
               pluginResolveChannel(channels, req.serial) == channel &&
               pluginResolveChannel(channels, 0, channelIdentity.value) == channel &&
               (req.inspect || (readNativeTransport(t, &why) && transportHeld(t,transport)));
    };
    auto noConflictingEdits = [&]() {
        return !collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any();
    };
    char parameterKey[64]{};
    key(req, parameterKey);
    Owned target(parameterInScope(channel, parameterKey, nullptr, 0, nullptr));
    Owned identity(pluginStandardIdentity(target.value));
    if (!target.value || !identity.value) { refuse(f, "mixer_field_parameter_unavailable"); return; }
    auto roleQualified = [&](BridgeUnknown* fresh) {
        return req.definition->domain != Domain::SendPosition ||
               p0MixerSendPosition(fresh, p0MixerSendSlot(channel, req.slot));
    };
    if (!roleQualified(target.value)) { refuse(f, "mixer_field_send_pre_post_identity_unqualified"); return; }
    auto sameParameter = [&](BridgeUnknown* fresh) {
        Owned known(pluginStandardIdentity(fresh));
        return known.value && known.value == identity.value && roleQualified(fresh);
    };
    auto observe = [&](Observation& result) {
        if (!current()) return false;
        Owned fresh(parameterInScope(channel, parameterKey, nullptr, 0, nullptr));
        if (!sameParameter(fresh.value)) return false;
        result.raw = instrumentLoadRaw(fresh.value);
        bool whole = false;
        result.displayComplete = instrumentLoadDisplay(fresh.value, result.display, sizeof(result.display), &whole) && whole;
        result.write = isAutomationWrite(req) ? result.raw : readRelated(channel, "writeEnable");
        if (isAutomationWrite(req)) result.read = readRelated(channel, "readEnable");
        if (!strcmp(req.field, "recordEnable") || !strcmp(req.field, "monitor")) {
            result.record = !strcmp(req.field, "recordEnable") ? result.raw : readRelated(channel, "recordEnable");
            result.monitor = !strcmp(req.field, "monitor") ? result.raw : readRelated(channel, "monitor");
        }
        return result.displayComplete && std::isfinite(result.raw) && current();
    };
    Observation before;
    if (req.inspect) {
        if (!observe(before) || (isAutomationWrite(req) && !switchValue(before.read))) {
            refuse(f, "fresh_scoped_mixer_field_observation_unavailable");
            return;
        }
        fprintf(f, "\"ok\":true,\"read_only\":true,\"field\":\"%s\",\"key\":\"%s\",\"send_slot\":%d,\"current\":",
                req.field, parameterKey, req.slot);
        emitObservation(f, req, before);
        fputc('}', f);
        return;
    }
    if (!observe(before) || before.raw != req.expected || !automationGuard(req, before.write, before.read, false) ||
        !noConflictingEdits()) {
        refuse(f, "mixer_field_expected_value_identity_or_context_changed_no_setter");
        return;
    }
    wchar_t path[1024]{};
    swprintf_s(path, L"%lscontrol-journal.jsonl", bridgeDir);
    FILE* journal = nullptr;
    if (_wfopen_s(&journal, path, L"ab") || !journal) {
        refuse(f, "mixer_field_journal_unavailable_no_setter");
        return;
    }
    fprintf(journal, "{\"request\":%llu,\"kind\":\"mixer_field_raw\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\","
                     "\"track_id\":\"%llx-%u\",\"field\":\"%s\",\"send_slot\":%d,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"before\":",
            requestId, req.pid, req.root, req.epoch, req.serial, req.field, req.slot, double(before.raw), double(req.value));
    emitObservation(journal, req, before);
    fputs("}\n", journal);
    const bool durable = pluginJournalCommit(journal, ferror(journal) ? -1 : 0);

    // Re-resolve the exact parameter and dependent state after durable I/O.
    // This callback performs one gesture on the same held, scope-proven input.
    auto submitIdentity = [&]() {
        Owned fresh(parameterInScope(channel, parameterKey, nullptr, 0, nullptr));
        return sameParameter(fresh.value);
    };
    bool soloChanged = false;
    auto submitScope = [&]() {
        if (!current()) return false;
        if (req.expectedSolo && !sameSoloContext(channels, req.expectedSolo)) {
            soloChanged = true;
            return false;
        }
        const float write = readRelated(channel, "writeEnable");
        const float read = isAutomationWrite(req) ? readRelated(channel, "readEnable") : NAN;
        return automationGuard(req, write, read, false) && current();
    };
    struct SubmitOps {
        BridgeUnknown* p;
        decltype(submitIdentity)& identityFn;
        decltype(submitScope)& scopeFn;
        decltype(noConflictingEdits)& pendingFn;
        float raw() { return instrumentLoadRaw(p); }
        bool identity() { return identityFn(); }
        bool current() { return scopeFn(); }
        bool pendingClear() { return pendingFn(); }
        void begin() { slot<void(*)(void*,bool)>(p, 15)(p, true); }
        void set(float v) { slot<void(*)(void*,float,bool)>(p, 29)(p, v, true); }
        void end() { slot<void(*)(void*,bool)>(p, 15)(p, false); }
    } submit{target.value, submitIdentity, submitScope, noConflictingEdits};
    if (!durable || !guardedSubmit(submit, req)) {
        fclose(journal);
        refuse(f, soloChanged ? "mixer_field_solo_context_changed_no_setter"
                             : "mixer_field_write_ahead_or_pre_submit_guard_failed_no_setter");
        return;
    }

    Observation after;
    const bool stable = observe(after) && noConflictingEdits();
    const bool accepted = stable && after.raw == req.value && automationGuard(req, after.write, after.read, true);
    fprintf(journal, "{\"request\":%llu,\"kind\":\"mixer_field_raw\",\"phase\":\"complete\",\"accepted\":%s,\"context_stable\":%s,\"after\":",
            requestId, accepted ? "true" : "false", stable ? "true" : "false");
    emitObservation(journal, req, after);
    fputs("}\n", journal);
    const bool journalComplete = pluginJournalCommit(journal, ferror(journal) ? -1 : 0);
    fclose(journal);

    fprintf(f, "\"ok\":%s,\"mutation_submitted\":true,\"setter_calls\":1,\"before_raw\":%.9g,\"requested_raw\":%.9g,\"after_raw\":",
            accepted && journalComplete ? "true" : "false", double(before.raw), double(req.value));
    controllerNumber(f, after.raw);
    if (req.expectedSolo) fprintf(f, ",\"verified_solo_context\":\"%016llx\"", req.expectedSolo);
    fputs(",\"observed_display\":", f);
    if (after.displayComplete) emitUtf8(f, after.display);
    else fputs("null", f);
    fprintf(f, ",\"same_parameter_and_project_verified\":%s,\"journal_complete\":%s,\"native_compare_and_set\":true,"
               "\"effect_verified\":%s,\"result_unknown\":%s,\"whole_scene_atomic\":false,\"automatic_retry\":false,"
               "\"automatic_rollback\":false,\"native_undo_verified\":false,\"before\":",
            stable ? "true" : "false", journalComplete ? "true" : "false", accepted ? "true" : "false",
            accepted && journalComplete ? "false" : "true");
    emitObservation(f, req, before);
    fputs(",\"after\":", f);
    emitObservation(f, req, after);
    fputs(",\"compensation\":", f);
    if (accepted && journalComplete) emitCompensation(f, req, before, after);
    else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, accepted && journalComplete ? nullptr : "mixer_field_raw_not_verified_preserve_receipt");
    fputc('}', f);
}
