#pragma once
#include "p0_background_plugin_load_core.hpp"
#include "p0_background_plugin_load_profile.hpp"
#include "p0_insert_slots_profile.hpp"
#include "p0_insert_power_profile.hpp"
#include "p0_background_plugin_load_power.hpp"
#include "plugin-file-drop.hpp"
#include "plugin-editor-input.hpp"
#include "plugin-file-activity.hpp"
#include <vector>

namespace p0_background_plugin_load {

// WHY THE SLOT IS SWITCHED ON AFTER SetFx (twelfth deploy, live-proven 2026-12-03).
// SetFx (vt+0x450) instantiates the plug-in but leaves the slot's own "on" parameter
// (APluginSlot +0x348, the same member Insert power uses) at 0. With it off the device power
// source, device flag 8, the VST3 adapter and IComponent::setActive all stay false, so an
// Instrument renders silence and an Insert does not process -- and the "off" is saved with the
// project. Cubase's ordinary selected-load handler (0x1d45760, after its SetFx at 0x1d45ed0)
// sets that "on" parameter to 1 when it is 0 (0x1d45eef..0x1d45f25). This path does the same,
// through the same edit bracket + normalized setter Insert power uses, and then reads the
// device activation back independently.

using Ref = p0_insert_slots::Ref;
using SetFxParams = p0_background_plugin_load_profile::SetFxParams<NativePluginUID>;
static_assert(sizeof(SetFxParams) == 0x30 && offsetof(SetFxParams, openEditor) == 0x19 &&
              offsetof(SetFxParams, skipDiscardQuestion) == 0x1a && offsetof(SetFxParams, normalLifecycle) == 0x1b &&
              offsetof(SetFxParams, inputLanes) == 0x20 && offsetof(SetFxParams, outputLanes) == 0x28);

static constexpr const char* receiptKind = "scoped_suppress_editor_load";

struct Snapshot {
    Ref project, channelIdentity, parameter, service, instance;
    uintptr_t slotOwner = 0, device = 0;
    void* channel = nullptr;
    NativePluginUID cid{};
    int32_t category = 0;
    float raw = 0.0f;
    bool empty = false, editorKnown = false, editorOpen = false;
    // Slot power ("on") and the device activation it drives. Unknown stays unknown (null in JSON).
    bool powerKnown = false, powerOn = false, activationKnown = false;
    p0_insert_power_profile::DeviceBinding activation;

    bool processorActive() const { return activationKnown && activation.matches(true); }
    p0_background_plugin_load_power::Observation power() const {
        return {powerKnown, powerOn, activationKnown, processorActive()};
    }
    bool sameSlot(const Snapshot& other) const {
        return project == other.project && channelIdentity == other.channelIdentity && channel == other.channel &&
               slotOwner == other.slotOwner && parameter == other.parameter && category == other.category;
    }
    bool sameState(const Snapshot& other) const {
        return sameSlot(other) && device == other.device && instance == other.instance && pluginUIDEqual(cid, other.cid) &&
               raw == other.raw && empty == other.empty && editorKnown == other.editorKnown && editorOpen == other.editorOpen &&
               powerKnown == other.powerKnown && powerOn == other.powerOn;
    }
};

static uintptr_t slotPowerParameter(uintptr_t slotOwner) {
    static_assert(p0_background_plugin_load_power::onMemberOffset == p0_insert_slot_profile::onOffset, "slot on member");
    return p0_background_plugin_load_power::parameterFor(slotOwner);
}

// Read the slot "on" parameter and, when it qualifies, the device activation it drives.
template<class Read> static void capturePower(uintptr_t image, Snapshot& out, Read& read) {
    const uintptr_t on = slotPowerParameter(out.slotOwner);
    if (!out.device || !p0_insert_slot_profile::binary(image, read) ||
        !p0_insert_slot_profile::member(image, out.slotOwner, on, p0_insert_slot_profile::onOffset, read)) return;
    const float value = instrumentLoadRaw(reinterpret_cast<BridgeUnknown*>(on));
    out.powerKnown = value == 0.0f || value == 1.0f;
    out.powerOn = value == 1.0f;
    if (!out.powerKnown) return;
    p0_insert_power_profile::DeviceBinding binding;
    out.activationKnown = p0_insert_power_profile::binary(image, read) &&
                          p0_insert_power_profile::binding(image, out.slotOwner, on, binding, read) &&
                          binding.device == out.device;
    if (out.activationKnown) out.activation = binding;
}

// The same pinned edit bracket (slot 15) and normalized setter (slot 29) Insert power uses.
static void switchSlotOn(uintptr_t parameter) {
    auto* p = reinterpret_cast<void*>(parameter);
    native_phases::next("power_begin");
    slot<void(*)(void*, bool)>(p, 15)(p, true);
    native_phases::next("power_on");
    slot<void(*)(void*, float, bool)>(p, 29)(p, 1.0f, true);
    native_phases::next("power_end");
    slot<void(*)(void*, bool)>(p, 15)(p, false);
}

struct Record {
    Request request;
    Snapshot original;
    NativePluginUID requested{};
    uintptr_t loadedDevice = 0;
    bridge_lifetime::InterfaceCodeLease loadedCode;
    Ref loadedInstance;
    unsigned long long number = 0;
    // Deploy 33: load on an OCCUPIED slot = replace in place through the same SetFx entry the slot menu uses
    // (0x1d46f10 -> observer bracket 0x1d4e860 whose listeners include MixerHistory::TrackedCallListener::
    // afterChangeSlot(slot, previousSlot, bool)). The host's MixConsole history is the safety net; our own
    // receipt undo (which can only load "empty") is not offered for a replace.
    bool replaced = false;
};

static std::shared_ptr<Record>& owned() {
    static auto* p = new std::shared_ptr<Record>();
    return *p;
}
static unsigned long long pendingSerial() { return owned() ? owned()->number : 0; }
static BridgeUnknown* ownerCanonical() { return owned() ? owned()->original.project.get() : nullptr; }
static void clear() { owned().reset(); }

static bool pendingOnly(unsigned long long receipt) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerParameter);
    return !pending.overflow && (receipt ? pending.count == 1 && pending.receiptIds[0] == receipt &&
           !strcmp(pending.names[0], receiptKind) : pending.count == 0);
}

static bool sameActiveProject(const Request& request) {
    if (!p0_insert_slots::active(request.scope)) return false;
    NativeProjectActivationRuntime runtime;
    const auto active = runtime.snapshot();
    return active.available && active.activeRoot == request.scope.root && !active.busy && !active.blocked &&
           instrument_state_return_operation::brokerMatches(runtime, request.scope.root);
}

static bool synthSlot(const Request& request, const Snapshot& observation, uintptr_t image,
                      uintptr_t& owner, uintptr_t& device, project_track_tree::TrackRoute& route) {
    Ref project(currentProjectOwned());
    if (!project || uintptr_t(project.get()) != request.scope.root) return false;
    uintptr_t primary = 0;
    if (!route.current(project.get()) || !route.instrument(request.trackRef, primary)) {
        if (route.faulted) return false;
        // A native replacement can rename or move the track. Start over from the
        // live project, require the same unique ID and match its mixer identity below.
        if (!route.bind(project_track_tree::captureOwners(project.get()), request.trackRef) ||
            !route.instrument(request.trackRef, primary)) return false;
    }
    vst_instrument_routing::Instrument receiver;
    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    std::string error;
    if (!vst_instrument_routing::receiver(read, image, request.trackRef, primary, receiver, error)) return false;
    Ref canonical(pluginStandardIdentity((BridgeUnknown*)receiver.channel));
    if (!canonical || canonical != observation.channelIdentity) return false;
    owner = receiver.slot;
    device = receiver.device;
    return owner != 0;
}

static bool captureSlotState(void* channels, const Request& request, Snapshot& out, const char*& error, project_track_tree::TrackRoute& route) {
    error = "same_active_PID_root_and_scope_required";
    if (!sameActiveProject(request)) return false;
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    out.project.reset(pluginCurrentProjectIdentity());
    out.channel = pluginResolveChannel(channels, request.scope.serial);
    out.channelIdentity.reset(pluginStandardIdentity((BridgeUnknown*)out.channel));
    if (!out.project || !out.channel || !out.channelIdentity) return false;

    error = "exact_SetFx_Insert_or_Synth_receiver_required";
    const bool instrument = request.kind == TargetKind::Instrument;
    if (instrument) {
        if (!synthSlot(request, out, image, out.slotOwner, out.device, route)) return false;
        out.parameter.reset(parameter(out.channel, "effectType"));
        if (out.device) out.instance.reset(pluginStandardIdentity((BridgeUnknown*)out.device));
    } else {
        if (!p0_insert_slot_profile::binary(image, read) ||
            !p0_insert_slot_profile::owner(image, uintptr_t(insertSlotNode(out.channel, request.scope.index)),
                                        out.slotOwner, read) ||
            !read(out.slotOwner + 0x260, &out.device, sizeof(out.device))) return false;
        char key[64]{};
        sprintf_s(key, "inserts:slot%d:effectType", request.scope.index + 1);
        out.parameter.reset(parameter(out.channel, key));
        const int children = insertSlotChildren(out.channel, request.scope.index);
        if (children != (out.device ? 1 : 0)) return false;
        if (out.device) out.instance.reset(pluginInstanceOwned(out.channel, request.scope.index));
    }
    using namespace p0_background_plugin_load_profile;
    if (!receiver(image, out.slotOwner, instrument, read) ||
        uintptr_t(out.parameter.get()) != out.slotOwner + 0x5a8 + 0x10 ||
        !effectTypeParameterSupported(out.parameter.get()) ||
        !read(out.slotOwner + 0x5a8 + 0x68, &out.category, sizeof(out.category))) return false;

    error = "stable_typed_selection_and_native_device_required";
    out.service.reset(pluginSelectionService());
    if (!out.service) return false;
    const auto status = readPluginSelection(out.service.get(), out.parameter.get(), &out.cid);
    out.raw = instrumentLoadRaw(out.parameter.get());
    out.empty = !out.device && pluginUIDZero(out.cid) && out.raw == 0.0f && (instrument || status == 1);
    if (!out.empty && (!out.device || !out.instance || status != OK || pluginUIDZero(out.cid) || !(out.raw > 0.0f)))
        return false;
    if (out.device) {
        uintptr_t edit = out.slotOwner + 0x3e8 + 0x10;
        if (p0_insert_slot_profile::binary(image, read) &&
            p0_insert_slot_profile::member(image, out.slotOwner, edit, 0x3e8, read)) {
            const float editRaw = instrumentLoadRaw((BridgeUnknown*)edit);
            out.editorKnown = editRaw == 0.0f || editRaw == 1.0f;
            out.editorOpen = editRaw == 1.0f;
        }
        capturePower(image, out, read);
    }
    if (!sameActiveProject(request) || !pluginSameProject(out.project.get()) ||
        pluginResolveChannel(channels, 0, out.channelIdentity.get()) != out.channel) return false;
    error = nullptr;
    return true;
}

// D104. Each read of existing slot state has an independent guarded
// metadata window. It ends before journal, SetFx, power, or the next read.
static bool capture(void* channels, const Request& request, Snapshot& out, const char*& error, project_track_tree::TrackRoute& route) {
    bool ok=false;
    auto read=[&]{NativeRegionCacheScope regions;ok=captureSlotState(channels,request,out,error,route);};
    if(!nativeGuardedWindow(read,"slot_snapshot")){error="slot_snapshot_host_fault";return false;}
    return ok;
}
static bool categoryAccepts(const Snapshot& target, const NativePluginUID& requested) {
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    using Check = bool(*)(const NativePluginUID*, int32_t);
    auto check = reinterpret_cast<Check>(image + p0_background_plugin_load_profile::registryAcceptsCid);
    return check(&requested, target.category);
}

static uintptr_t submit(uintptr_t slotOwner, const NativePluginUID& cid, bool skipDiscardQuestion) {
    SetFxParams params{};
    params.cid = cid;
    params.skipDiscardQuestion = skipDiscardQuestion;
    auto owner = reinterpret_cast<void*>(slotOwner);
    using Set = void*(*)(void*, const SetFxParams*);
    return uintptr_t(slot<Set>(owner, 0x450 / 8)(owner, &params));
}

// SEH backstop for the clear (POD-only frame, as nativeGuardedCopy): an access violation inside the host's
// SetFx is reported, not swallowed silently; any other exception keeps propagating.
static bool submitGuarded(uintptr_t slotOwner, const NativePluginUID* cid, uintptr_t* returned) {
    SetFxParams params{};
    params.cid = *cid;
    params.skipDiscardQuestion = 1;
    auto owner = reinterpret_cast<void*>(slotOwner);
    using Set = void*(*)(void*, const SetFxParams*);
    auto entry = slot<Set>(owner, 0x450 / 8);
    __try {
        *returned = uintptr_t(entry(owner, &params));
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

static const char* jsonBool(bool state) { return state ? "true" : "false"; }
static const char* section(TargetKind kind) { return kind == TargetKind::Insert ? "Inserts" : "Synth"; }

static void stateJson(FILE* file, const Snapshot* state) {
    if (!state) { fputs("null", file); return; }
    char cid[34]{};
    instrumentLoadUidText(state->cid, cid, sizeof(cid));
    fprintf(file, "{\"empty\":%s,\"class_id\":\"%s\",\"raw\":%.9g,\"device\":\"%llx\",\"instance\":\"%llx\",\"editor_open\":%s,"
                  "\"slot_power_on\":%s,\"processor_active\":%s",
            jsonBool(state->empty), cid, double(state->raw), (unsigned long long)state->device,
            (unsigned long long)uintptr_t(state->instance.get()), state->editorKnown ? jsonBool(state->editorOpen) : "null",
            state->powerKnown ? jsonBool(state->powerOn) : "null",
            state->activationKnown ? jsonBool(state->processorActive()) : "null");
    if (state->activationKnown) {
        const auto& a = state->activation;
        fprintf(file, ",\"activation\":{\"source_power\":%s,\"device_power\":%s,\"adapter_active\":%s,\"component_active\":%s}",
                jsonBool(a.sourceOn), jsonBool(a.deviceOn), jsonBool(a.adapterOn), jsonBool(a.componentActive));
    }
    fputc('}', file);
}

#include "plugin-journal-row.inc"

static bool journal(const Request& request, unsigned long long operation, unsigned long long receipt,
                    const char* phase, const NativePluginUID& cid, const Snapshot* state,bool canDefer=false) {
    const bool prior=!strncmp(phase,"before_",7);
    native_phases::next(prior?"journal_before_open":"journal_after_open");
    wchar_t path[1024]{};
    swprintf_s(path, L"%lsscoped-plugin-load-journal.jsonl", bridgeDir);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"ab") || !file) return false;
    native_phases::next(prior?"journal_before_format":"journal_after_format");
    char cidText[34]{};
    instrumentLoadUidText(cid, cidText, sizeof(cidText));
    const auto& s = request.scope;
    fprintf(file, "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"pid\":%u,\"root\":\"%llx\","
                  "\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"track_ref\":\"%llx\",\"cid\":\"%s\",\"state\":",
            operation, receipt, phase, s.pid, s.root, s.epoch, s.serial, section(request.kind), s.index, request.trackRef, cidText);
    stateJson(file, state);
    fputs("}\n", file);
    if(canDefer&&operation==receipt&&!strcmp(phase,"after_load")&&pendingReply.takeAfterJournal(file,operation,true))return true;
    native_phases::next(prior?"journal_before_commit":"journal_after_commit");
    const bool durable = pluginJournalCommit(file, ferror(file) ? -1 : 0);
    return fclose(file) == 0 && durable;
}

// Build 55 (item 4a): set by run() for one request when the load op carried :with_parameters=.
struct WithParameters { void* channels = nullptr; int limit = 0; };
static WithParameters& withParameters() { static WithParameters w; return w; }

static void emit(FILE* file, const Request& request, const Snapshot* state, const char* error, bool ok = false,
                 bool submitted = false, bool verified = false, bool released = false, bool unknown = false,
                 const char* focus = "null", const char* prefs = "null", bool requiresUI = false,
                 bool powerSubmitted = false) {
    const auto receipt = owned() && sameScope(request, owned()->request) ? pendingSerial() : 0;
    fprintf(file, "\"ok\":%s,\"read_only\":%s,\"submitted\":%s,\"effect_verified\":%s,\"receipt_id\":%llu,"
                  "\"receipt_released\":%s,\"result_unknown\":%s,\"host_auto_open_suppressed\":%s,"
                  "\"foreground_window_unchanged\":%s,\"host_preferences_unchanged_observed\":%s,"
                  "\"requires_foreground_ui\":%s,\"native_undo_verified\":false,\"slot_power_on_submitted\":%s,"
                  "\"slot_power_contract\":\"after_SetFx_slot_on_set_like_host_handler_0x1d45eef\",\"after\":",
            jsonBool(ok), jsonBool(!submitted), jsonBool(submitted), jsonBool(verified), receipt, jsonBool(released),
            jsonBool(unknown), jsonBool(submitted && request.action == Action::Load), focus, prefs, requiresUI ? "true" : "null",
            jsonBool(powerSubmitted));
    stateJson(file, state);
    if (receipt) {
        auto wire = [&](const char* action) {
            const auto& s = request.scope;
            fprintf(file, "\"%s:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=%s",
                    action, s.pid, s.root, s.epoch, s.serial, section(request.kind));
            if (request.kind == TargetKind::Insert) fprintf(file, ":slot=%d", s.index);
            else fprintf(file, ":track_ref=%llx", request.trackRef);
            fprintf(file, ":receipt=%llu\"", receipt);
        };
        fputs(",\"retain_operation\":", file);
        wire("retain_scoped_plugin_load");
        fputs(",\"undo_operation\":", file);
        wire("undo_scoped_plugin_load");
    }
    if (owned() && owned()->replaced && sameScope(request, owned()->request)) {
        fputs(",\"replaced\":", file);
        stateJson(file, &owned()->original);
        // d42 live (build 44): undo_mixconsole_step after a bridge replace left the NEW plug-in (as a new instance) and did
        // not bring the replaced one back. Until the MixConsole history object is read, no undo route is claimed.
        // Build 45 (d42 second half): the MixConsole Undo does restore the replaced class (as a new instance) -- after
        // the reply. The undo wire carries the slot clause, so the step waits for and verifies the slot content.
        if (request.kind == TargetKind::Insert) {
            char original[34]{};
            instrumentLoadUidText(owned()->original.cid, original, sizeof(original));
            const auto& s = request.scope;
            fprintf(file, ",\"undo_route\":\"mixconsole_history\",\"replace_undo\":\"undo_mixconsole_step:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:slot=%d:expect_cid=%s\",\"replace_undo_available\":true,"
                          "\"replace_undo_verified_by\":\"slot_plugin_class_read_back_polled_up_to_2000ms\",\"replace_undo_note\":\"undoes the TOP MixConsole step: send it before any other MixConsole change; the replaced plug-in comes back as a new instance; whether its parameter values come back is not verified\"",
                    s.pid, s.root, s.epoch, s.serial, s.index, original);
        } else {
            fputs(",\"undo_route\":null,\"replace_undo\":null,\"replace_undo_available\":false,\"replace_undo_note\":\"instrument slot: the MixConsole step verification reads Insert slots only\"", file);
        }
    }
    if (withParameters().limit && request.action == Action::Load) {
        if (ok && withParameters().channels) {
            const std::string wire = parameterWire(request, withParameters().limit);
            fputs(",\"parameters_request\":", file);
            jsonString(file, ("inspect_plugin_parameter_values:" + wire).c_str());
            fputs(",\"parameters\":{", file);
            native_phases::next("parameters");
    pluginParameterValuesOperation(file, withParameters().channels, wire.c_str(), false, true);
        } else {
            fputs(",\"parameters\":null,\"parameters_note\":\"not_read_because_the_load_was_not_verified\"", file);
        }
    }
    fputs(",\"error\":", file);
    jsonString(file, error);
    fputc('}', file);
}

static bool matchesLoaded(const Record& record, const Snapshot& state) {
    return record.original.sameSlot(state) && record.loadedDevice && record.loadedDevice == state.device &&
           record.loadedInstance && record.loadedInstance == state.instance && pluginUIDEqual(record.requested, state.cid);
}

// ---- Deploy 25: clear an occupied slot through the selector's own SetFx entry ("No Effect" /
// "No VST Instrument"). Same pinned entry, params block and empty-UID construction as the live-proven
// rollback above (undo_scoped_plugin_load: Inserts x2, Synth x1, journal after_undo empty), generalised
// from "our own receipt" to "the slot holds exactly the class the caller names". No receipt is created:
// the removal is final for the bridge; restoring = plugin_load again (settings are not restored).
static void emitClear(FILE* file, const Request& request, const Snapshot* before, const Snapshot* after,
                      const char* error, bool ok, bool submitted, bool verified, bool alreadyEmpty, bool unknown,
                      const char* focus = "null", const char* prefs = "null", bool editorOpen = false) {
    char removed[34]{};
    if (before && !before->empty) instrumentLoadUidText(before->cid, removed, sizeof(removed));
    fprintf(file, "\"ok\":%s,\"operation\":\"clear_scoped_plugin_slot\",\"section\":\"%s\",\"read_only\":%s,"
                  "\"submitted\":%s,\"effect_verified\":%s,\"already_empty\":%s,\"result_unknown\":%s,"
                  "\"receipt_id\":0,\"receipt_pending\":false,\"discard_question_skipped\":%s,"
                  "\"foreground_window_unchanged\":%s,\"host_preferences_unchanged_observed\":%s,"
                  "\"requires_foreground_ui\":%s,\"native_undo_verified\":false,\"settings_restorable\":false,"
                  "\"removed_class_id\":",
            jsonBool(ok), section(request.kind), jsonBool(!submitted), jsonBool(submitted), jsonBool(verified),
            jsonBool(alreadyEmpty), jsonBool(unknown), jsonBool(submitted), focus, prefs, editorOpen ? "true" : "null");
    if (removed[0]) jsonString(file, removed);
    else fputs("null", file);
    fputs(",\"before\":", file);
    stateJson(file, before);
    fputs(",\"after\":", file);
    stateJson(file, after);
    fputs(",\"error\":", file);
    jsonString(file, error);
    fputc('}', file);
}

static void runClear(FILE* file, void* channels, unsigned long long id, const Request& request) {
    native_phases::next("clear_check");
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    const char* error = nullptr;
    // No scoped load may be in flight or awaiting retain/undo (that path owns the same SetFx machinery).
    if (owned()) {
        emitClear(file, request, nullptr, nullptr, "settle_scoped_plugin_load_receipt_before_clear",
                  false, false, false, false, false);
        return;
    }
    // Stricter than load: no blocker AND no advisory recovery record (an old retained load receipt may hold
    // a strong reference to the very instance this would destroy).
    {
        const auto inventory = collectNativeEditInventory(NativeEditConflictDomain::MixerParameter);
        if (!inventory.ownerVerified || inventory.blockers.any() || inventory.recoveries.count ||
            inventory.recoveries.overflow || !p0_insert_slots::notRecording()) {
            emitClear(file, request, nullptr, nullptr, "resolve_pending_changes_before_SetFx_clear",
                      false, false, false, false, false);
            return;
        }
    }
    NativePluginUID expected{};
    if (!parsePluginCID(request.scope.cid, &expected) || pluginUIDZero(expected)) {
        emitClear(file, request, nullptr, nullptr, "nonzero_expected_class_id_required", false, false, false, false, false);
        return;
    }
    project_track_tree::TrackRoute route;
    Snapshot before;
    native_phases::next("capture_before");
    if (!capture(channels, request, before, error, route)) {
        emitClear(file, request, nullptr, nullptr, error, false, false, false, false, false);
        return;
    }
    if (before.empty) {
        // Zero-effect answer: nothing to remove; no write, no journal.
        emitClear(file, request, &before, &before, nullptr, true, false, true, true, false);
        return;
    }
    if (!before.device || !before.instance || !pluginUIDEqual(before.cid, expected)) {
        emitClear(file, request, &before, nullptr, "slot_does_not_hold_the_expected_plugin_class",
                  false, false, false, false, false);
        return;
    }
    // D151: the caller named ONE instance. Same class, other device (replaced since the caller looked, or the same
    // name on another track) is not what it asked to remove. Refused here: before the journal, before SetFx.
    if (request.expectedInstance && uintptr_t(before.instance.get()) != uintptr_t(request.expectedInstance)) {
        fprintf(file, "\"write_attempted\":false,\"target_guard\":{\"protocol\":\"%s\",\"verified\":false,"
                      "\"expected\":{\"node_identity_token\":\"%llx\"},\"observed\":{\"node_identity_token\":\"%llx\"},"
                      "\"token_kind\":\"live_object_identity_not_a_lifecycle_token\"},",
                plugin_target_guard::capabilityFlag, request.expectedInstance, (unsigned long long)uintptr_t(before.instance.get()));
        emitClear(file, request, &before, nullptr, plugin_target_guard::instanceChanged, false, false, false, false, false);
        return;
    }
    if (!before.editorKnown || before.editorOpen) {
        // Same precondition as the proven background undo: the host would otherwise close a visible window.
        emitClear(file, request, &before, nullptr, "verified_closed_plugin_editor_required_for_background_clear",
                  false, false, false, false, false, "null", "null", before.editorKnown && before.editorOpen);
        return;
    }
    const auto foreground = GetForegroundWindow();
    unsigned char preferencesBefore[2]{};
    native_phases::next("journal_prepare");
    const bool prepared=volume_wal::writer.pluginActive(id);
    if (!read(image + 0x75ee7f0, preferencesBefore, sizeof(preferencesBefore)) ||
        !(prepared ? takePrepared(id,request,0,"before_clear",before.cid,before,foreground,preferencesBefore)
                   : journal(request,id,0,"before_clear",before.cid,&before))) {
        emitClear(file, request, &before, nullptr, prepared?"SetFx_clear_context_changed_during_journal":"durable_SetFx_clear_write_ahead_required",
                  false, false, false, false, false);
        return;
    }
    native_phases::next("capture_confirm");
    Snapshot confirmed;
    if (!capture(channels, request, confirmed, error, route) || !before.sameState(confirmed) || owned() ||
        !pendingOnly(0) || !p0_insert_slots::notRecording() || bridgeStopping || foreground != GetForegroundWindow()) {
        emitClear(file, request, &before, nullptr, "SetFx_slot_transport_or_foreground_changed_before_clear",
                  false, false, false, false, false);
        return;
    }
    NativePluginUID empty{};
    empty.vtable = reinterpret_cast<void*>(image + plugin_selector1530::uidVT);
    // Do not keep the plug-in pinned across its destruction: drop the instance reference first.
    native_phases::next("clear_release");
    const auto removedCid = confirmed.cid;
    confirmed.instance.reset();
    before.instance.reset();
    uintptr_t returned = 0;
    native_phases::next("setfx");
    if (!submitGuarded(confirmed.slotOwner, &empty, &returned)) {
        // An access violation inside the host's own teardown: never retried, state unknown. The caller must
        // re-read the slot; the project should be saved as a copy and checked before further structural edits.
        journal(request, id, 0, "clear_native_exception", removedCid, nullptr);
        emitClear(file, request, &before, nullptr, "SetFx_clear_native_access_violation_state_unknown",
                  false, true, false, false, true);
        return;
    }

    native_phases::next("capture_after");
    Snapshot after;
    const bool stable = capture(channels, request, after, error, route) && before.sameSlot(after);
    native_phases::next("focus_check");
    const bool verified = stable && !returned && after.empty && !after.device && !after.instance;
    const auto afterFocus = GetForegroundWindow();
    const bool focusSame = foreground == afterFocus;
    unsigned char preferencesAfter[2]{};
    const bool prefsKnown = read(image + 0x75ee7f0, preferencesAfter, sizeof(preferencesAfter));
    const bool prefsSame = prefsKnown && ! compat_pins::compare(preferencesAfter, preferencesBefore, sizeof(preferencesAfter));
    const bool recorded = journal(request, id, 0, "after_clear", removedCid, stable ? &after : nullptr);
    native_phases::next("emit");
    const bool okay = verified && recorded && focusSame && prefsSame;
    const bool unknown = !stable || (!verified && !after.empty);
    const char* failure = !stable ? "SetFx_clear_slot_unreadable_after_submit" :
                          !verified ? "SetFx_clear_independent_readback_not_empty" :
                          !recorded ? "SetFx_clear_after_journal_failed" :
                          !focusSame ? "foreground_changed_during_SetFx_clear" :
                          !prefsSame ? "preferences_changed_or_unobserved_during_SetFx_clear" : nullptr;
    emitClear(file, request, &before, stable ? &after : nullptr, failure, okay, true, verified, false, unknown,
              foreground || afterFocus ? jsonBool(focusSame) : "null", prefsKnown ? jsonBool(prefsSame) : "null");
}

#include "p0_plugin_editor_native.inc"

static void run(FILE* file, void* channels, unsigned long long id, const char* operation) {
    Request request;
    const char* error = nullptr;
    std::string stripped = operation ? operation : "";
    int parameterLimit = 0;
    const bool suffixOk = takeWithParameters(stripped, parameterLimit);
    if (operation) operation = stripped.c_str();
    struct ParametersScope { ~ParametersScope() { withParameters() = WithParameters{}; } } parametersScope;
    withParameters() = WithParameters{channels, suffixOk ? parameterLimit : 0};
    if (!id || !operation || !suffixOk || !parse(operation, request)) {
        emit(file, request, nullptr, "invalid_or_stale_scoped_SetFx_request");
        return;
    }
    native_phases::next("plugin_check");
    const auto queryStart=std::chrono::steady_clock::now();
    const bool isActiveProject = sameActiveProject(request);
    if (!isActiveProject && request.action != Action::Retain) {
        emit(file, request, nullptr, "invalid_or_stale_scoped_SetFx_request");
        return;
    }
    static bool busy = false;
    if (busy) {
        emit(file, request, nullptr, "scoped_SetFx_request_already_running");
        return;
    }
    struct BusyGate { bool& active; ~BusyGate() { active = false; } } busyGate{busy};
    busy = true;
    const auto host = hostMenuOwner();
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
    if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId() ||
        !p0_background_plugin_load_profile::binary(image, read)) {
        emit(file, request, nullptr, "pinned_SetFx_binary_and_host_dispatch_thread_required");
        return;
    }
    if (!isActiveProject) {
        // Build 57: pure bookkeeping retain for a scoped load whose owner project is proven live in the background.
        auto record = owned();
        const auto receipt = request.scope.receipt;
        if (request.scope.pid != GetCurrentProcessId()) {
            emit(file, request, nullptr, "invalid_or_stale_scoped_SetFx_request");
            return;
        }
        if (!record || !sameScope(request, record->request) || record->number != receipt) {
            emit(file, request, nullptr, "exact_scoped_SetFx_receipt_required");
            return;
        }
        const auto allPend = collectNativeActivationPending();
        bool dispatchBusy = allPend.overflow;
        for (unsigned i = 0; i < allPend.count; ++i) {
            if (!strcmp(allPend.names[i], "native_command_dispatch_in_flight")) dispatchBusy = true;
        }
        if (dispatchBusy) {
            emit(file, request, nullptr, "resolve_pending_changes_before_SetFx");
            return;
        }
        NativeProjectActivationRuntime actRt;
        auto rootIsUniqueOpen = [&] {
            const auto snap = actRt.snapshot();
            if (!snap.available || snap.busy || snap.blocked) return false;
            unsigned hits = 0;
            for (int i = 0; i < snap.count; ++i) if (snap.rows[i].root == request.scope.root) ++hits;
            return hits == 1;
        };
        bool canonMatch = false;
        NativeReceiptOwnerEvidence evidence{image};
        if (!rootIsUniqueOpen() || !record->original.project ||
            !evidence.canonicalMatches(request.scope.root, reinterpret_cast<uintptr_t>(record->original.project.get()), canonMatch) ||
            !canonMatch) {
            emit(file, request, nullptr, "invalid_or_stale_scoped_SetFx_request");
            return;
        }
        if (!journal(request, id, receipt, "settle_background", record->requested, nullptr)) {
            emit(file, request, nullptr, "durable_SetFx_settlement_failed");
            return;
        }
        if (!rootIsUniqueOpen() || pendingSerial() != receipt) {
            emit(file, request, nullptr, "SetFx_target_changed_during_settlement");
            return;
        }
        clear();
        fputs("\"ok\":true,\"read_only\":true,\"submitted\":false,\"effect_verified\":false,\"receipt_id\":0,"
              "\"receipt_released\":true,\"result_unknown\":false,\"background_project_retain\":true,"
              "\"slot_readback_skipped_inactive_project\":true,\"after\":null,\"error\":null}", file);
        return;
    }
    if (request.action == Action::Clear) {
        runClear(file, channels, id, request);
        return;
    }
    if (request.action == Action::EditorOpen || request.action == Action::EditorClose) {
        if (request.action == Action::EditorOpen) runEditorOpen(file, channels, id, request);
        else runEditorClose(file, channels, id, request);
        return;
    }
    const bool loading = request.action == Action::Load;
    auto record = owned();
    const auto receipt = loading ? id : request.scope.receipt;
    if (loading ? record != nullptr : !record || !sameScope(request, record->request) || record->number != receipt) {
        emit(file, request, nullptr, "exact_scoped_SetFx_receipt_required");
        return;
    }
    if (!pendingOnly(loading ? 0 : receipt) || !p0_insert_slots::notRecording()) {
        emit(file, request, nullptr, "resolve_pending_changes_before_SetFx");
        return;
    }

    project_track_tree::TrackRoute route;
    Snapshot before;
    native_phases::next("capture_before");
    if (!capture(channels, request, before, error, route)) { emit(file, request, nullptr, error); return; }
    NativePluginUID wanted{};
    native_phases::next("class_check");
    const auto checked=std::chrono::steady_clock::now();
    if (loading) {
        if(request.requireEmpty && !before.empty){
            emit(file,request,&before,"SetFx_empty_insert_required");return;
        }
        if (!parsePluginCID(request.scope.cid, &wanted) || !categoryAccepts(before, wanted)) {
            emit(file, request, &before, "slot_compatible_registered_CID_required");
            return;
        }
    } else {
        wanted = record->requested;
        if (request.action == Action::Undo && record->replaced) {
            emit(file, request, &before, "replaced_plugin_has_no_proven_bridge_undo_load_the_replaced_class_again_or_restore_by_hand");
            return;
        }
        const bool originalEmpty = before.empty && record->original.sameSlot(before);
        if (!originalEmpty && !matchesLoaded(*record, before)) {
            emit(file, request, &before, "original_effect_instance_no_longer_verified");
            return;
        }
        if (request.action == Action::Retain || originalEmpty) {
            if (!journal(request, id, receipt, "settle", wanted, &before)) {
                emit(file, request, &before, "durable_SetFx_settlement_failed");
                return;
            }
            Snapshot confirmed;
            if (!capture(channels, request, confirmed, error, route) || !before.sameState(confirmed) || pendingSerial() != receipt) {
                emit(file, request, nullptr, "SetFx_target_changed_during_settlement");
                return;
            }
            const bool desired = request.action == Action::Undo ? originalEmpty : !originalEmpty;
            clear();
            emit(file, request, &confirmed, desired ? nullptr : "original_empty_slot_observed_receipt_released",
                 desired, false, desired, true);
            return;
        }
        if (!before.editorKnown || before.editorOpen) {
            emit(file, request, &before, "verified_closed_original_plugin_editor_required_for_background_undo",
                 false, false, false, false, false, "null", "null", before.editorKnown && before.editorOpen);
            return;
        }
    }

    const auto foreground = GetForegroundWindow();
    unsigned char preferencesBefore[2]{};
    native_phases::next("journal_prepare");
    const bool prepared=volume_wal::writer.pluginActive(id);
    if (!read(image + 0x75ee7f0, preferencesBefore, sizeof(preferencesBefore)) ||
        !(prepared ? takePrepared(id,request,receipt,"before_load",wanted,before,foreground,preferencesBefore)
                   : journal(request,id,receipt,loading?"before_load":"before_undo",wanted,&before))) {
        emit(file,request,&before,prepared?"SetFx_context_changed_during_journal":"durable_scoped_SetFx_write_ahead_required");
        return;
    }
    native_phases::next("capture_confirm");
    const auto journaled=std::chrono::steady_clock::now();
    Snapshot confirmed;
    if (!capture(channels, request, confirmed, error, route) || !before.sameState(confirmed) ||
        (request.requireEmpty && !confirmed.empty) || !pendingOnly(loading ? 0 : receipt) || !p0_insert_slots::notRecording() || bridgeStopping || foreground != GetForegroundWindow()) {
        emit(file,request,nullptr,prepared || request.requireEmpty ?
             "SetFx_prepared_target_changed_before_submit":"SetFx_slot_transport_or_foreground_changed_before_submit");
        return;
    }
    if (loading) {
        record = std::make_shared<Record>();
        record->request = request;
        record->replaced = !before.empty;
        record->original = std::move(before);
        record->requested = wanted;
        record->number = receipt;
        owned() = record;
    }
    NativePluginUID empty{};
    empty.vtable = reinterpret_cast<void*>(image + plugin_selector1530::uidVT);
    // A replace skips the host's "replace the plug-in?" question (the same flag the clear uses); the
    // MixConsole history entry, not the question, is what makes it reversible.
    native_phases::next("setfx");
    const auto nativeStart=std::chrono::steady_clock::now();
    const auto returned = submit(confirmed.slotOwner, loading ? wanted : empty, !loading || record->replaced);
    const auto nativeEnd=std::chrono::steady_clock::now();

    native_phases::next("capture_after");
    Snapshot after;
    bool stable = capture(channels, request, after, error, route) && record->original.sameSlot(after);
    const bool ownInstance = stable && loading && returned && returned == after.device && after.instance &&
                             pluginUIDEqual(after.cid, wanted);
    if (ownInstance && record->loadedCode.acquire(after.instance.get())) {
        record->loadedDevice = after.device;
        record->loadedInstance.reset(pluginStandardIdentity(after.instance.get()));
    }
    const bool verified = loading ? ownInstance && record->loadedInstance != nullptr : stable && !returned && after.empty;
    // Switch the freshly loaded slot on exactly as the host's own load handler does (see top of file).
    native_phases::next("power_check");
    const auto afterRead=std::chrono::steady_clock::now();
    long long powerUs=0;
    bool powerSubmitted = false;
    if (p0_background_plugin_load_power::needsSwitchOn(loading, verified, after.power()) && pendingSerial() == receipt) {
        const auto powerStart=std::chrono::steady_clock::now();
        switchSlotOn(slotPowerParameter(after.slotOwner));
        powerUs=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-powerStart).count();
        powerSubmitted = true;
        native_phases::next("capture_power");
    Snapshot powered;
        stable = capture(channels, request, powered, error, route) && record->original.sameSlot(powered) && matchesLoaded(*record, powered);
        if (stable) after = std::move(powered);
    }
    native_phases::next("focus_check");
    const bool powerSettled = p0_background_plugin_load_power::settled(loading, verified, after.power());
    const bool stillOwned = pendingSerial() == receipt;
    const auto afterFocus = GetForegroundWindow();
    const bool focusSame = foreground == afterFocus;
    unsigned char preferencesAfter[2]{};
    const bool prefsKnown = read(image + 0x75ee7f0, preferencesAfter, sizeof(preferencesAfter));
    const bool prefsSame = prefsKnown && ! compat_pins::compare(preferencesAfter, preferencesBefore, sizeof(preferencesAfter));
    const auto finalizing=std::chrono::steady_clock::now();
    const bool canDefer=loading&&stillOwned&&stable&&verified&&!after.empty&&focusSame&&prefsSame&&
                         after.editorKnown&&!after.editorOpen&&powerSettled;
    native_phases::next("journal_complete");
    const bool recorded = journal(request, id, receipt, loading ? "after_load" : "after_undo", wanted, stable ? &after : nullptr,canDefer);
    native_phases::next("settle");
    const bool release = stillOwned && recorded && stable && after.empty;
    if (release) clear();
    const bool open = stable && after.editorKnown && after.editorOpen;
    const bool editorSettled = !loading || (stable && after.editorKnown && !after.editorOpen);
    const bool okay = stillOwned && recorded && verified && stable && focusSame && prefsSame && editorSettled && powerSettled;
    const bool resultUnknown = !stillOwned || !recorded || !stable || (!verified && !after.empty);
    const char* failure = !stillOwned ? "SetFx_owner_lost_after_submit" :
                          !recorded ? "SetFx_after_journal_failed" :
                          !verified ? "SetFx_independent_readback_not_verified" :
                          !stable ? "slot_changed_during_post_load_power_on" :
                          !focusSame ? "foreground_changed_during_SetFx" :
                          !prefsSame ? "preferences_changed_or_unobserved_during_SetFx" :
                          open ? "plugin_editor_observed_open_after_scoped_SetFx" :
                          !editorSettled ? "plugin_editor_state_unverified_after_scoped_SetFx" :
                          !powerSettled ? p0_background_plugin_load_power::failure(loading, after.power()) : nullptr;
    native_phases::next("emit");
    const auto elapsed=[](auto a,auto b)->long long{return std::chrono::duration_cast<std::chrono::microseconds>(b-a).count();};
    fprintf(file,"\"slot_timing_us\":{\"first\":%lld,\"prepare\":%lld,\"readback\":%lld,\"power\":%lld,\"settle\":%lld},",
        elapsed(queryStart,checked),elapsed(checked,nativeStart),elapsed(nativeEnd,afterRead),powerUs,
        elapsed(afterRead,std::chrono::steady_clock::now())-powerUs);
    fprintf(file,"\"slot_prepare_us\":{\"until_journal\":%lld,\"confirmed\":%lld,\"after_journal_and_final\":%lld},",
        elapsed(checked,journaled),elapsed(journaled,nativeStart),elapsed(finalizing,std::chrono::steady_clock::now()));
    fprintf(file,"\"post_journal_at_publication\":%s,",jsonBool(canDefer&&pendingReply.hasAfterJournal()));
    const auto setFxUs=std::chrono::duration_cast<std::chrono::microseconds>(nativeEnd-nativeStart).count();
    fprintf(file,"\"setfx_call_us\":%lld,",static_cast<long long>(setFxUs));
    emit(file, request, stable ? &after : nullptr, failure, okay, true, verified, release, resultUnknown,
         foreground || afterFocus ? jsonBool(focusSame) : "null", prefsKnown ? jsonBool(prefsSame) : "null", open,
         powerSubmitted);
    native_phases::next("release");
}

} // namespace p0_background_plugin_load
