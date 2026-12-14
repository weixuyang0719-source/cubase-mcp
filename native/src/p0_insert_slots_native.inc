#pragma once
#include "p0_insert_slots_core.hpp"
#include "p0_insert_slots_profile.hpp"
#include <memory>

namespace p0_insert_slots {

struct Release { void operator()(BridgeUnknown* object) const { if (object) object->release(); } };
using Ref = std::unique_ptr<BridgeUnknown, Release>;

struct State {
    Ref project, channelIdentity, slotIdentity, plugin, bypassParameter, powerParameter;
    void* channel = nullptr;
    void* mixerSlot = nullptr;
    uintptr_t owner = 0;
    uintptr_t stripDevice = 0;
    uint32_t stripCategory = 0;
    NativePluginUID cid{};
    bool bypass = false, power = false;
};

struct Receipt {
    Request request;
    State before;
    unsigned long long number = 0;
    bool inFlight = false;
};

static std::unique_ptr<Receipt>& owned() {
    // Project/bridge cleanup releases native references on the dispatch thread.
    static auto* holder = new std::unique_ptr<Receipt>();
    return *holder;
}
static unsigned long long pendingSerial() { return owned() ? owned()->number : 0; }
static BridgeUnknown* ownerIdentity() { return owned() ? owned()->before.project.get() : nullptr; }
static void cleanup() { owned().reset(); }

static bool active(const Request& req) {
    if (req.pid != GetCurrentProcessId() || req.epoch != controlEpoch) return false;
    Ref project(currentProjectOwned());
    return project && uintptr_t(project.get()) == req.root;
}

static bool currentOwner(void* channels, const Request& req, const State& s) {
    return active(req) && s.project && s.channelIdentity && pluginSameProject(s.project.get()) &&
           pluginResolveChannel(channels, req.serial) == s.channel &&
           pluginResolveChannel(channels, 0, s.channelIdentity.get()) == s.channel;
}

static void* stripSlotNode(void* channels, const Request& req, void* expectedChannel) {
    const StripStandardSelector selector{req.epoch, req.serial, req.index, 0};
    void* channel = nullptr;
    void* parent = nullptr;
    return stripModuleParent(channels, selector, &channel, &parent, nullptr) &&
           channel == expectedChannel ? parent : nullptr;
}

static bool bindStripChild(void* parent, uintptr_t owner, Ref& selection, Ref& instance,
                           uintptr_t& device, uint32_t& category) {
    // The stock Strip factory passes type 2 to APluginSlot; the category stays
    // with the module role even when the channel's stages are reordered.
    uint32_t type = 0;
    if (!nativeWindowContextRead(owner + 0x284, &type, sizeof(type)) || type != 2 ||
        !nativeWindowContextRead(owner + 0x610, &category, sizeof(category)) || category < 4 || category > 9 ||
        !nativeWindowContextRead(owner + 0x260, &device, sizeof(device)) || !device ||
        slot<int32_t(*)(void*)>(parent, 10)(parent) != 1) return false;
    selection.reset(parameter(parent, "effectType"));
    auto* child = static_cast<BridgeUnknown*>(slot<void*(*)(void*, int32_t)>(parent, 11)(parent, 0));
    if (uintptr_t(selection.get()) != owner + 0x5b8 || !child) return false;
    instance.reset(pluginStandardIdentity(child));
    void* rawAccess = nullptr;
    if (!instance || child->query(controllerAccessIID, &rawAccess) != OK || !rawAccess) return false;
    Ref access(static_cast<BridgeUnknown*>(rawAccess));
    uintptr_t actualDevice = 0;
    return stripProcessingAccessLayout(access.get(), actualDevice) && actualDevice == device;
}

static bool currentStripBinding(void* channels, const Request& req, const State& state,
                                BridgeUnknown* service, BridgeUnknown* originalSelection = nullptr) {
    Ref selection, instance;
    uintptr_t device = 0;
    uint32_t category = 0;
    NativePluginUID cid{};
    return service && stripSlotNode(channels, req, state.channel) == state.mixerSlot &&
           bindStripChild(state.mixerSlot, state.owner, selection, instance, device, category) &&
           (!originalSelection || selection.get() == originalSelection) && instance == state.plugin &&
           device == state.stripDevice && category == state.stripCategory &&
           readPluginSelection(service, selection.get(), &cid) == OK && pluginUIDEqual(cid, state.cid) &&
           currentOwner(channels, req, state);
}

static bool capture(void* channels, const Request& req, State& out, const char*& error) {
    error = "exact_active_project_and_Mixer_channel_required";
    if (!active(req)) return false;
    out.project.reset(pluginCurrentProjectIdentity());
    out.channel = pluginResolveChannel(channels, req.serial);
    out.channelIdentity.reset(pluginStandardIdentity((BridgeUnknown*)out.channel));
    if (!currentOwner(channels, req, out)) return false;

    auto read = [](uintptr_t address, void* bytes, size_t length) { return nativeWindowContextRead(address, bytes, length); };
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    const bool strip = req.section == Section::Strips;
    out.mixerSlot = strip ? stripSlotNode(channels, req, out.channel) : insertSlotNode(out.channel, req.index);
    error = "qualified_APluginSlot_required";
    using namespace p0_insert_slot_profile;
    if (!binary(image, read) || !owner(image, uintptr_t(out.mixerSlot), out.owner, read)) return false;
    out.slotIdentity.reset(pluginStandardIdentity((BridgeUnknown*)out.mixerSlot));
    Ref selection;
    error = strip ? "exact_occupied_strip_instance_required" : "exact_occupied_insert_instance_required";
    if (!out.slotIdentity) return false;
    if (strip) {
        if (!bindStripChild(out.mixerSlot, out.owner, selection, out.plugin, out.stripDevice, out.stripCategory)) return false;
    } else {
        out.plugin.reset(pluginInstanceOwned(out.channel, req.index));
        if (!out.plugin) return false;
        char key[64];
        sprintf_s(key, "inserts:slot%d:effectType", req.index + 1);
        selection.reset(parameter(out.channel, key));
    }
    Ref service(pluginSelectionService());
    if (!service || !effectTypeParameterSupported(selection.get()) ||
        readPluginSelection(service.get(), selection.get(), &out.cid) != OK || pluginUIDZero(out.cid)) return false;

    error = "exact_host_on_and_bypass_parameters_required";
    out.bypassParameter.reset(parameter(out.mixerSlot, "bypass"));
    out.powerParameter.reset(parameter(out.mixerSlot, "on"));
    if (!member(image, out.owner, uintptr_t(out.bypassParameter.get()), bypassOffset, read) ||
        !member(image, out.owner, uintptr_t(out.powerParameter.get()), onOffset, read)) return false;
    const float bypass = instrumentLoadRaw(out.bypassParameter.get());
    const float power = instrumentLoadRaw(out.powerParameter.get());
    if ((bypass != 0 && bypass != 1) || (power != 0 && power != 1)) return false;
    out.bypass = bypass == 1;
    out.power = power == 1;

    // The owner getter reads its own named bypass member through the native
    // integer route. Compare with the public normalized host parameter read.
    const bool nativeBypass = slot<bool(*)(void*)>((void*)out.owner, 0x3c0 / 8)((void*)out.owner);
    error = "host_bypass_or_slot_instance_changed_during_observation";
    if (nativeBypass != out.bypass || !currentOwner(channels, req, out)) return false;
    if (strip) {
        if (!currentStripBinding(channels, req, out, service.get(), selection.get())) return false;
    } else if (insertSlotNode(out.channel, req.index) != out.mixerSlot ||
               !pluginRetainSlotMatches(out.channel, req.index, out.cid, out.plugin.get())) return false;
    error = nullptr;
    return true;
}

static bool sameBinding(const State& before, const State& after) {
    return before.project == after.project && before.channelIdentity == after.channelIdentity &&
           before.slotIdentity == after.slotIdentity && before.plugin == after.plugin &&
           before.bypassParameter == after.bypassParameter && before.powerParameter == after.powerParameter &&
           before.owner == after.owner && before.channel == after.channel && before.power == after.power &&
           before.stripDevice == after.stripDevice && before.stripCategory == after.stripCategory &&
           pluginUIDEqual(before.cid, after.cid);
}

// Deploy 32: was stopped(); playback is allowed (a user edits inserts while playing), recording is not.
static bool notRecording() {
    NativeTransportState state;
    const char* error = nullptr;
    return readNativeTransport(state, &error) ;
}

static bool eligibleWrite(unsigned long long originalReceipt = 0) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerParameter);
    if (pending.overflow) return false;
    for (unsigned i = 0; i < pending.count; ++i) {
        if (!originalReceipt || pending.receiptIds[i] != originalReceipt ||
            strcmp(pending.names[i], "insert_slot_bypass")) return false;
    }
    return notRecording();
}

static void emitState(FILE* f, const State* s, Section section) {
    if (!s) { fputs("null", f); return; }
    char cid[34]{};
    instrumentLoadUidText(s->cid, cid, sizeof(cid));
    fprintf(f, "{\"bypassed\":%s,\"%s\":%s,\"plugin_class_id\":\"%s\",\"plugin_instance\":\"%llx\"}",
            s->bypass ? "true" : "false", section == Section::Strips ? "host_on" : "power",
            s->power ? "true" : "false", cid,
            (unsigned long long)uintptr_t(s->plugin.get()));
}

static bool journal(const Request& r, unsigned long long request, unsigned long long receipt,
                    const char* phase, const State* observation, bool desired) {
    wchar_t name[1024]{};
    swprintf_s(name, L"%lsinsert-slot-bypass-journal.jsonl", bridgeDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, name, L"ab") || !f) return false;
    fprintf(f, "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"pid\":%u,\"root\":\"%llx\","
               "\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"requested_bypass\":%s,\"snapshot\":",
            request, receipt, phase, r.pid, r.root, r.epoch, r.serial, r.section == Section::Strips ? "Strips" : "Inserts",
            r.index, desired ? "true" : "false");
    emitState(f, observation, r.section);
    fputs("}\n", f);
    const bool durable = pluginJournalCommit(f, ferror(f) ? -1 : 0);
    fclose(f);
    return durable;
}

static void emitReceiptWire(FILE* f, const Request& req, const char* operation, unsigned long long receipt) {
    fprintf(f, "\"%s:expected_pid=%u:expected_root=%llx:track_id=%llx-%u%s:slot=%d:receipt=%llu\"",
            operation, req.pid, req.root, req.epoch, req.serial, req.section == Section::Strips ? ":section=Strips" : "",
            req.index, receipt);
}

static void emit(FILE* f, const Request& req, bool ok, bool readOnly, bool submitted, bool verified,
                 bool released, bool unknown, const State* after, const char* error) {
    const auto receipt = owned() && sameScope(req, owned()->request) ? owned()->number : 0;
    const bool strip = req.section == Section::Strips;
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"section\":\"%s\",\"slot_index\":%d,\"submitted\":%s,\"effect_verified\":%s,"
               "\"receipt_released\":%s,\"receipt_id\":%llu,\"result_unknown\":%s,\"native_undo_verified\":false,\"after\":",
            ok ? "true" : "false", readOnly ? "true" : "false", strip ? "Strips" : "Inserts", req.index, submitted ? "true" : "false",
            verified ? "true" : "false", released ? "true" : "false", receipt, unknown ? "true" : "false");
    emitState(f, after, req.section);
    if (receipt) {
        fputs(",\"retain_operation\":", f);
        emitReceiptWire(f, req, strip ? "retain_strip_slot_bypass" : "retain_insert_slot_bypass", receipt);
        fputs(",\"undo_operation\":", f);
        emitReceiptWire(f, req, strip ? "undo_strip_slot_bypass" : "undo_insert_slot_bypass", receipt);
    }
    fputs(",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void setBypass(BridgeUnknown* parameter, bool value) {
    slot<void(*)(void*,bool)>(parameter, 15)(parameter, true);
    slot<void(*)(void*,float,bool)>(parameter, 29)(parameter, value ? 1.0f : 0.0f, true);
    slot<void(*)(void*,bool)>(parameter, 15)(parameter, false);
}

static void run(FILE* f, void* channels, unsigned long long id, const char* operation,
                const char* name, Action action, Section section = Section::Inserts) {
    Request req;
    req.section = section;
    auto refuse = [&](const char* reason) { emit(f, req, false, true, false, false, false, false, nullptr, reason); };
    if (!id || !parse(operation, name, action, req) || !active(req)) {
        refuse("invalid_or_stale_scoped_insert_request");
        return;
    }
    const auto host = hostMenuOwner();
    if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId()) {
        refuse("qualified_insert_owner_thread_required");
        return;
    }
    if (action == Action::Bypass && (owned() || !eligibleWrite())) {
        refuse("finish_pending_edits_before_insert_bypass");
        return;
    }
    const bool resolution = action == Action::Retain || action == Action::Undo;
    if (resolution && (!owned() || owned()->number != req.receipt || owned()->inFlight || !sameScope(req, owned()->request))) {
        refuse("exact_idle_insert_bypass_receipt_required");
        return;
    }
    State before;
    const char* error = nullptr;
    if (!capture(channels, req, before, error)) { refuse(error); return; }
    if (action == Action::Inspect) {
        emit(f, req, true, true, false, false, false, false, &before, nullptr);
        return;
    }
    if (action == Action::Bypass) {
        NativePluginUID cid{};
        if (!parsePluginCID(req.cid, &cid) || !pluginUIDEqual(cid, before.cid) ||
            req.instance != uintptr_t(before.plugin.get()) || req.before != before.bypass) {
            refuse("insert_plugin_or_expected_bypass_changed_no_setter");
            return;
        }
    } else if (!sameBinding(owned()->before, before)) {
        refuse("insert_receipt_slot_or_plugin_identity_changed");
        return;
    }

    const bool desired = action == Action::Undo ? owned()->before.bypass :
                         action == Action::Retain ? owned()->request.value : req.value;
    if (action == Action::Bypass && desired == before.bypass) {
        emit(f, req, true, true, false, true, false, false, &before, nullptr);
        return;
    }
    const auto receipt = resolution ? req.receipt : id;
    const bool noSetter = action == Action::Retain || (action == Action::Undo && desired == before.bypass);
    const char* phase = action == Action::Retain ? "retain" : action == Action::Undo ? "undo_before" : "before";
    if (!journal(req, id, receipt, phase, &before, desired)) { refuse("insert_bypass_write_ahead_failed"); return; }
    State confirmed;
    if (!capture(channels, req, confirmed, error) || !sameBinding(before, confirmed) || before.bypass != confirmed.bypass) {
        refuse("insert_bypass_target_changed_after_journal");
        return;
    }
    if (noSetter) {
        const bool retained = action != Action::Retain || confirmed.bypass == owned()->request.value;
        cleanup();
        emit(f, req, retained, true, false, retained, true, false, &confirmed,
             retained ? nullptr : "original_bypass_value_observed_receipt_released");
        return;
    }
    if (!eligibleWrite(action == Action::Undo ? receipt : 0)) {
        refuse("insert_bypass_transport_or_pending_state_changed_before_setter");
        return;
    }
    if (action == Action::Bypass) owned().reset(new Receipt{req, std::move(before), id, true});
    else owned()->inFlight = true;
    setBypass(confirmed.bypassParameter.get(), desired);

    if (pendingSerial() != receipt) {
        emit(f, req, false, false, true, false, false, true, nullptr, "insert_bypass_owner_lost_after_submit");
        return;
    }
    owned()->inFlight = false;
    State after;
    const bool stable = capture(channels, req, after, error) && sameBinding(owned()->before, after);
    const bool verified = stable && after.bypass == desired;
    const bool recorded = journal(req, id, receipt, action == Action::Undo ? "undo_after" : "after",
                                  stable ? &after : nullptr, desired);
    const bool knownUnchanged = stable && after.bypass == owned()->before.bypass;
    const bool releaseReceipt = recorded && ((action == Action::Undo && verified) || (action == Action::Bypass && knownUnchanged));
    if (releaseReceipt) cleanup();
    emit(f, req, verified && recorded, false, true, verified, releaseReceipt, !recorded || !stable,
         stable ? &after : nullptr, !recorded ? "insert_bypass_after_journal_failed" :
         !stable ? "insert_bypass_result_unverified" : !verified ? "insert_bypass_value_unchanged" : nullptr);
}

} // namespace p0_insert_slots
