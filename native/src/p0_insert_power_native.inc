#pragma once
#include "p0_insert_power_core.hpp"
#include "p0_insert_power_profile.hpp"

namespace p0_insert_power {

struct State {
    p0_insert_slots::State effect;
    p0_insert_power_profile::DeviceBinding device;
    bool slotOn = false;

    bool matches(bool on) const { return slotOn == on && effect.power == on && device.matches(on); }
};

struct Receipt {
    Request request;
    State original;
    unsigned long long number;
    bool inFlight;
};

static std::unique_ptr<Receipt>& owned() {
    static auto* receipt = new std::unique_ptr<Receipt>();
    return *receipt;
}
static unsigned long long pendingSerial() { return owned() ? owned()->number : 0; }
static BridgeUnknown* ownerIdentity() { return owned() ? owned()->original.effect.project.get() : nullptr; }
static void cleanup() { owned().reset(); }

static bool eligibleWrite(unsigned long long receipt = 0) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerParameter);
    if (pending.overflow) return false;
    for (unsigned i = 0; i < pending.count; ++i)
        if (!receipt || pending.receiptIds[i] != receipt || strcmp(pending.names[i], "insert_slot_power")) return false;
    return p0_insert_slots::notRecording();
}

static bool capture(void* channels, const Request& request, State& state, const char*& error) {
    auto& effect = state.effect;
    const bool strip = request.section == p0_insert_slots::Section::Strips;
    if (!p0_insert_slots::capture(channels, request, effect, error)) return false;

    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    // Narrow Strip support to VstCtrlInternalEffect (primary VT 0x6175660) and
    // its verified direct subclass VstCtrlEQ (primary VT 0x62603f8, Build 57).
    error = strip ? "qualified_VstCtrlInternalEffect_Strip_power_binding_required" :
                    "qualified_VST3_Insert_power_binding_required";
    if (!p0_insert_power_profile::binary(image, read) ||
        !p0_insert_power_profile::binding(image, effect.owner, uintptr_t(effect.powerParameter.get()), state.device, read))
        return false;
    void* owner = reinterpret_cast<void*>(effect.owner);
    if ((strip && state.device.device != effect.stripDevice) ||
        uintptr_t(slot<void*(*)(void*)>(owner, 0x3a8 / 8)(owner)) != state.device.device) return false;
    state.slotOn = slot<bool(*)(void*)>(owner, 0x138 / 8)(owner);
    if (strip) {
        error = "Strip_power_binding_changed_during_observation";
        p0_insert_slots::Ref service(pluginSelectionService());
        if (!p0_insert_slots::currentStripBinding(channels, request, effect, service.get())) return false;
    } else {
        error = "Insert_power_binding_changed_during_observation";
        if (!p0_insert_slots::currentOwner(channels, request, effect) ||
            insertSlotNode(effect.channel, request.index) != effect.mixerSlot ||
            !pluginRetainSlotMatches(effect.channel, request.index, effect.cid, effect.plugin.get())) return false;
    }
    error = nullptr;
    return true;
}

static bool sameBinding(const State& a, const State& b) {
    const auto& x = a.effect;
    const auto& y = b.effect;
    return x.project == y.project && x.channelIdentity == y.channelIdentity && x.channel == y.channel &&
           x.slotIdentity == y.slotIdentity && x.owner == y.owner && x.mixerSlot == y.mixerSlot &&
           x.plugin == y.plugin && x.bypassParameter == y.bypassParameter && x.powerParameter == y.powerParameter &&
           x.stripDevice == y.stripDevice && x.stripCategory == y.stripCategory &&
           x.bypass == y.bypass && pluginUIDEqual(x.cid, y.cid) && a.device.sameObjects(b.device);
}

static bool sameSnapshot(const State& a, const State& b) {
    return sameBinding(a, b) && a.effect.power == b.effect.power &&
           a.slotOn == b.slotOn && a.device.sameValues(b.device);
}

static const char* jsonBool(bool choice) { return choice ? "true" : "false"; }

static void emitState(FILE* output, const State* state) {
    if (!state) { fputs("null", output); return; }
    char cid[34]{};
    instrumentLoadUidText(state->effect.cid, cid, sizeof(cid));
    fprintf(output, "{\"power\":%s,\"slot_power\":%s,\"source_power\":%s,\"device_power\":%s,"
                    "\"adapter_active\":%s,\"component_active_flag\":%s,\"bypassed\":%s,"
                    "\"plugin_class_id\":\"%s\",\"plugin_instance\":\"%llx\"}",
            jsonBool(state->effect.power), jsonBool(state->slotOn), jsonBool(state->device.sourceOn),
            jsonBool(state->device.deviceOn), jsonBool(state->device.adapterOn), jsonBool(state->device.componentActive),
            jsonBool(state->effect.bypass), cid, (unsigned long long)uintptr_t(state->effect.plugin.get()));
}

static void emit(FILE* output, const Request& request, bool ok, bool submitted, bool verified, bool released,
                 bool unknown, const State* state, const char* error, const char* foregroundUnchanged = "null") {
    const auto receipt = owned() && p0_insert_slots::sameScope(request, owned()->request) ? pendingSerial() : 0;
    fprintf(output, "\"ok\":%s,\"read_only\":%s,\"slot_index\":%d,\"submitted\":%s,\"effect_verified\":%s,"
                    "\"receipt_released\":%s,\"receipt_id\":%llu,\"result_unknown\":%s,"
                    "\"native_undo_verified\":false,\"foreground_window_unchanged\":%s,\"after\":",
            jsonBool(ok), jsonBool(!submitted), request.index, jsonBool(submitted), jsonBool(verified),
            jsonBool(released), receipt, jsonBool(unknown), foregroundUnchanged);
    emitState(output, state);
    const bool strip = request.section == p0_insert_slots::Section::Strips;
    if (strip) fputs(",\"section\":\"Strips\"", output);
    if (receipt) {
        fputs(",\"retain_operation\":", output);
        p0_insert_slots::emitReceiptWire(output, request, strip ? "retain_strip_slot_power" : "retain_insert_slot_power", receipt);
        fputs(",\"undo_operation\":", output);
        p0_insert_slots::emitReceiptWire(output, request, strip ? "undo_strip_slot_power" : "undo_insert_slot_power", receipt);
    }
    fputs(",\"error\":", output);
    jsonString(output, error);
    fputc('}', output);
}

static bool journal(const Request& request, unsigned long long id, unsigned long long receipt, const char* phase,
                    const State* observation, bool desired) {
    wchar_t name[1024]{};
    swprintf_s(name, L"%lsinsert-slot-power-journal.jsonl", bridgeDir);
    FILE* journalFile = nullptr;
    if (_wfopen_s(&journalFile, name, L"ab") || !journalFile) return false;
    fprintf(journalFile, "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"pid\":%u,\"root\":\"%llx\","
                         "\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"requested_power\":%s,\"snapshot\":",
            id, receipt, phase, request.pid, request.root, request.epoch, request.serial,
            request.section == p0_insert_slots::Section::Strips ? "Strips" : "Inserts", request.index, jsonBool(desired));
    emitState(journalFile, observation);
    fputs("}\n", journalFile);
    const bool durable = pluginJournalCommit(journalFile, ferror(journalFile) ? -1 : 0);
    fclose(journalFile);
    return durable;
}

static void setPower(BridgeUnknown* parameter, bool on) {
    slot<void(*)(void*, bool)>(parameter, 15)(parameter, true);
    slot<void(*)(void*, float, bool)>(parameter, 29)(parameter, on ? 1.0f : 0.0f, true);
    slot<void(*)(void*, bool)>(parameter, 15)(parameter, false);
}

static void run(FILE* output, void* channels, unsigned long long id, const char* operation, const char* name,
                Action action, p0_insert_slots::Section section = p0_insert_slots::Section::Inserts) {
    Request request;
    request.section = section;
    const bool strip = section == p0_insert_slots::Section::Strips;
    auto refuse = [&](const char* error, const State* state = nullptr) {
        emit(output, request, false, false, false, false, false, state, error);
    };
    if (!id || !parse(operation, name, action, request) || !p0_insert_slots::active(request)) {
        refuse(strip ? "invalid_or_stale_scoped_Strip_power_request" : "invalid_or_stale_scoped_Insert_power_request");
        return;
    }
    const auto host = hostMenuOwner();
    if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId()) {
        refuse(strip ? "qualified_Strip_owner_thread_required" : "qualified_Insert_owner_thread_required");
        return;
    }

    const bool resolution = action == Action::Retain || action == Action::Undo;
    if (resolution && (!owned() || pendingSerial() != request.receipt || owned()->inFlight ||
                       !p0_insert_slots::sameScope(request, owned()->request))) {
        refuse(strip ? "exact_idle_Strip_power_receipt_required" : "exact_idle_Insert_power_receipt_required");
        return;
    }
    if (action == Action::Set && (owned() || !eligibleWrite())) {
        refuse(strip ? "finish_pending_edits_before_Strip_power" : "finish_pending_edits_before_Insert_power");
        return;
    }

    State before;
    const char* error = nullptr;
    if (!capture(channels, request, before, error)) { refuse(error); return; }
    if (resolution && pendingSerial() != request.receipt) {
        refuse("Insert_power_receipt_lost_during_observation");
        return;
    }
    if (action == Action::Inspect) {
        if (strip && !before.matches(before.effect.power)) {
            refuse("Strip_effective_power_and_activation_disagree", &before);
            return;
        }
        emit(output, request, true, false, false, false, false, &before, nullptr);
        return;
    }
    if (action == Action::Set) {
        NativePluginUID cid{};
        if (!parsePluginCID(request.cid, &cid) || !pluginUIDEqual(cid, before.effect.cid) ||
            request.instance != uintptr_t(before.effect.plugin.get()) || !before.matches(request.before)) {
            refuse(strip ? "Strip_instance_or_expected_power_changed_before_setter" : "Insert_instance_or_expected_power_changed_before_setter", &before);
            return;
        }
    } else if (!sameBinding(owned()->original, before)) {
        refuse("Insert_power_receipt_slot_or_plugin_binding_changed", &before);
        return;
    }

    const bool desired = action == Action::Undo ? owned()->original.effect.power :
                         action == Action::Retain ? owned()->request.value : request.value;
    const bool requestedAlready = before.matches(desired);
    const bool originalAlready = resolution && sameSnapshot(owned()->original, before);
    if (action == Action::Set && requestedAlready) {
        emit(output, request, true, false, true, false, false, &before, nullptr);
        return;
    }
    if (action == Action::Retain && !requestedAlready && !originalAlready) {
        refuse("Insert_power_result_requires_restoration_before_retain", &before);
        return;
    }
    if (action == Action::Undo && !requestedAlready && before.effect.power == desired) {
        refuse("Insert_power_source_already_restored_but_activation_disagrees", &before);
        return;
    }

    const auto receipt = resolution ? request.receipt : id;
    const bool resolveWithoutSetter = action == Action::Retain || requestedAlready;
    const auto foreground = GetForegroundWindow();
    const char* phase = action == Action::Retain ? "retain" : action == Action::Undo ? "undo_before" : "before";
    if (!journal(request, id, receipt, phase, &before, desired)) {
        refuse("Insert_power_write_ahead_failed", &before);
        return;
    }
    State confirmed;
    if (!capture(channels, request, confirmed, error) || !sameSnapshot(before, confirmed)) {
        refuse("Insert_power_target_changed_after_journal");
        return;
    }
    if (resolution && pendingSerial() != receipt) {
        refuse("Insert_power_receipt_lost_before_resolution");
        return;
    }
    if (resolveWithoutSetter) {
        cleanup();
        emit(output, request, requestedAlready, false, requestedAlready, true, false, &confirmed,
             requestedAlready ? nullptr : "original_Insert_power_observed_receipt_released");
        return;
    }
    if (foreground != GetForegroundWindow() || !eligibleWrite(resolution ? receipt : 0)) {
        refuse("Insert_power_transport_or_foreground_changed_before_setter", &confirmed);
        return;
    }

    if (action == Action::Set) owned().reset(new Receipt{request, std::move(before), id, true});
    else owned()->inFlight = true;
    setPower(confirmed.effect.powerParameter.get(), desired);

    if (pendingSerial() != receipt) {
        emit(output, request, false, true, false, false, true, nullptr, "Insert_power_owner_lost_after_submit");
        return;
    }

    State after;
    const bool capturedAfter = capture(channels, request, after, error);
    if (pendingSerial() != receipt) {
        emit(output, request, false, true, false, false, true, nullptr, "Insert_power_owner_lost_during_readback");
        return;
    }
    const bool stable = capturedAfter && sameBinding(owned()->original, after);
    const bool verified = stable && after.matches(desired);
    const bool original = stable && sameSnapshot(owned()->original, after);
    const auto foregroundAfter = GetForegroundWindow();
    const bool sameForeground = foregroundAfter == foreground;
    const bool durable = journal(request, id, receipt, action == Action::Undo ? "undo_after" : "after",
                                 stable ? &after : nullptr, desired);
    // A synchronous plug-in callback may have caused the scope to be torn down.
    if (pendingSerial() != receipt) {
        emit(output, request, false, true, false, false, true, nullptr, "Insert_power_owner_lost_during_verification");
        return;
    }
    owned()->inFlight = false;
    const bool release = durable && original;
    if (release) cleanup();
    const char* failure = !durable ? "Insert_power_after_journal_failed" :
                          !stable || (!verified && !original) ? "Insert_power_result_unverified" :
                          !sameForeground ? "foreground_window_changed_during_Insert_power" :
                          !verified ? "Insert_power_unchanged" : nullptr;
    emit(output, request, !failure, true, verified, release, !durable || !stable || (!verified && !original),
         stable ? &after : nullptr, failure, foreground || foregroundAfter ? jsonBool(sameForeground) : "null");
}

} // namespace p0_insert_power
