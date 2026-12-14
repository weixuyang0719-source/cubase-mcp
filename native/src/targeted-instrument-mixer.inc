#pragma once
#include "bridge-edit-ambient.hpp"
// Join the formal Instrument receiver to the current Mixer registry.
// Included after UnifiedTrackFresh; never calls PMidiChannel as a VNode primary.
namespace targeted_instrument_mixer {
// D84. Dispatch and both qualification trees remain independent live reads.
// Leave registration, host commands and writes outside each read window.
static bool captureIdentityTree(BridgeUnknown*project,project_track_tree::Frame&tree){
    auto read=[&]{NativeRegionCacheScope regions;tree=project_track_tree::captureTrackRows(project,true,true);};
    return nativeGuardedWindow(read,"track_mixer_identity_tree") && tree.complete;
}
struct Row {
    vst_instrument_routing::Instrument receiver;
    uintptr_t canonical = 0;
    void* mixer = nullptr;
    unsigned serial = 0;

    bool operator==(const Row& other) const {
        return receiver == other.receiver && canonical == other.canonical &&
               mixer == other.mixer && serial == other.serial;
    }
};

static bool capture(const project_track_tree::Frame& tree, uintptr_t ref,
                    UnifiedTrackFresh& mixer, Row& out, std::string& error) {
    const project_track_tree::Node* node = nullptr;
    for (const auto& item : tree.nodes) {
        if (item.id != ref) continue;
        if (node) {
            error = "duplicate_project_Instrument_track_identity";
            return false;
        }
        node = &item;
    }
    if (!tree.complete) { error = "fresh_unique_formal_Project_InstrumentTrack_required"; return false; }
    if (!node) { error = "track_ref_not_in_project_track_tree"; return false; }
    if (!node->track) { error = "track_ref_is_not_a_track"; return false; }
    if (!node->type.verified || !node->type.type) { error = "track_type_unverified"; return false; }
    if (strcmp(node->type.type->kind, "native_instrument_track_event")) { error = "track_is_not_an_Instrument_track"; return false; }

    const auto image = (uintptr_t)GetModuleHandleW(nullptr);
    auto read = [](uintptr_t address, void* output, size_t size) {
        return nativeWindowContextRead(address, output, size);
    };
    // Receiver identity is available before a plugin is loaded. No state or SDK
    // lookup is required for an empty SynthSlot or for registering its channel.
    if (!vst_instrument_routing::receiver(read, image, ref, node->type.primary, out.receiver, error))
        return false;
    unified_track_channel_config::Release identity{
        pluginStandardIdentity((BridgeUnknown*)out.receiver.channel)};
    void* resolved = identity.p && mixer.mixerCurrent()
        ? pluginResolveChannel(mixer.channelDirectory, 0, identity.p)
        : nullptr;
    if (!instrument_state_return_operation::resolvedChannelCanonicalMatches(resolved, identity.p)) {
        error = "unique_current_Instrument_Mixer_canonical_join_required";
        return false;
    }
    const int handle = handleFor(resolved);
    if (handle < 0 || !channelHandles[handle].serial || channelHandles[handle].identity != identity.p) {
        error = "formal_Instrument_channel_handle_registration_failed";
        return false;
    }
    out.canonical = (uintptr_t)identity.p;
    out.mixer = resolved;
    out.serial = channelHandles[handle].serial;
    if (!mixer.mixerCurrent() || pluginResolveChannel(mixer.channelDirectory, out.serial) != out.mixer) {
        error = "registered_Instrument_Mixer_handle_changed";
        return false;
    }
    return true;
}

static void inspect(FILE* f, unsigned pid, uintptr_t root, uintptr_t ref) {
    NativeProjectActivationRuntime runtime;
    const auto start = runtime.snapshot();
    unified_track_channel_config::Release project{currentProjectOwned()};
    const char* why = nullptr;
    void* history = project.p ? checkedProjectHistory(project.p, &why) : nullptr;
    const auto host = hostMenuOwner();
    NativeTransportState transport;
    if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId() ||
        !project.p || (uintptr_t)project.p != root || !history || !partLengthHistoryTransitionBinary(history) ||
        slot<bool(*)(void*)>(history, 14)(history) || !start.available || start.activeRoot != root ||
        start.busy || start.blocked || !runtime.brokerMatches(root) ||
        !readNativeTransport(transport, &why) ) {
        controlError(f, "fresh_targeted_Instrument_project_history_required");
        return;
    }
    const auto undo = bridge_edit::top<void*(*)(void*)>(history);
    const auto redo = bridge_edit::redo<void*(*)(void*)>(history);
    UnifiedTrackFresh mixer;
    std::vector<uintptr_t> mixerIdentities;
    if (!mixer.acquireMixer() || !instrument_audio_return::mixerDirectory(mixer.channelDirectory, mixerIdentities)) {
        controlError(f, "current_Mixer_directory_unavailable");
        return;
    }
    project_track_tree::Frame firstTree;
    if (!captureIdentityTree(project.p, firstTree)) { controlError(f, "identity_tree_read_fault"); return; }
    Row first, second;
    std::string error;
    if (!capture(firstTree, ref, mixer, first, error)) {
        controlError(f, error.c_str());
        return;
    }
    project_track_tree::Frame secondTree;
    if (!captureIdentityTree(project.p, secondTree)) { controlError(f, "identity_tree_read_fault"); return; }
    if (!capture(secondTree, ref, mixer, second, error)) {
        controlError(f, error.c_str());
        return;
    }

    unified_track_channel_config::Release after{currentProjectOwned()};
    const auto end = runtime.snapshot();
    NativeTransportState transportAfter;
    std::vector<uintptr_t> mixerAfter;
    if (!(first == second) || !project_track_tree::same(firstTree, secondTree) || after.p != project.p ||
        !nativeActivationSameRegistry(start, end) || !runtime.brokerMatches(root) ||
        checkedProjectHistory(project.p, &why) != history || slot<bool(*)(void*)>(history, 14)(history) ||
        bridge_edit::top<void*(*)(void*)>(history) != undo || bridge_edit::redo<void*(*)(void*)>(history) != redo ||
        !readNativeTransport(transportAfter, &why) || !transportHeld(transportAfter,transport) || !mixer.mixerCurrent() ||
        !instrument_audio_return::mixerDirectory(mixer.channelDirectory, mixerAfter) || mixerAfter != mixerIdentities) {
        controlError(f, "targeted_Instrument_project_tree_history_or_Mixer_changed");
        return;
    }
    if (!controlEpoch) controlEpoch = (GetTickCount64() << 16) ^ GetCurrentProcessId();
    const auto& receiver = second.receiver;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\","
               "\"track_ref\":\"%llx\",\"track_primary_ref\":\"%llx\",\"owned_channel_ref\":\"%llx\","
               "\"channel_canonical_ref\":\"%llx\",\"Mixer_channel_ref\":\"%llx\",\"loaded_device_raw_ref\":\"%llx\","
               "\"synth_slot_ref\":\"%llx\",\"synth_slot_empty\":%s,\"channel_track_id\":\"%llx-%u\","
               "\"channel_session_epoch\":\"%llx\",\"channel_serial\":%u,\"registered_channel_identity_ref\":\"%llx\","
               "\"channel_handle_verified\":true,\"canonical_Mixer_match_count\":1,\"two_track_channel_snapshots_stable\":true,"
               "\"formal_track_tree_unchanged\":true,\"same_project_and_history_verified\":true,\"join_is_native_identity\":true,"
               "\"name_join_used\":false,\"source_track_kind\":\"native_instrument_track_event\",\"is_exact_Audio_track\":false,"
               "\"native_edit_calls\":0,\"SDK_catalog_callbacks\":0,\"track_output_override_or_delivery_bus_proven\":false}",
            pid, (unsigned long long)root, (unsigned long long)ref, (unsigned long long)receiver.primary,
            (unsigned long long)receiver.channel, (unsigned long long)second.canonical, (unsigned long long)second.mixer,
            (unsigned long long)receiver.device, (unsigned long long)receiver.slot, receiver.empty ? "true" : "false",
            controlEpoch, second.serial, controlEpoch, second.serial, (unsigned long long)second.canonical);
}
}
