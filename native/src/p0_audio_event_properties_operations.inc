#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_properties_core.hpp"
#include "p0_audio_event_properties_profiles.hpp"

namespace p0_audio_event_properties {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;

using Entry = void* (*)(void*);
using Flag = bool (*)(void*);

struct ProjectFrame {
    NativeProjectActivationRuntime runtime;
    project_activation_candidate::Snapshot registry;
    MidiDynamicRef project{nullptr};
    void* history = nullptr;
    void* top = nullptr;
    void* redo = nullptr;
    uintptr_t root = 0;
    const char* error = nullptr;
    bool takeOk = false;   // build 43: opt-in -- a History grouped only because a take records does not block
    bool take = false;     // build 43: opened during a recording take (no own History entry possible)

    const unsigned char* host() const { return reinterpret_cast<const unsigned char*>(runtime.image); }

    bool open(const Scope& scope) {
        root = scope.root;
        registry = runtime.snapshot();
        if (!registry.available || registry.busy || registry.blocked || registry.activeRoot != root ||
            runtime.brokerRoot() != root || !runtime.brokerAvailable()) {
            error = "fresh_audio_properties_project_identity_required";
            return false;
        }
        project.value = currentProjectOwned();
        if (!project.value || reinterpret_cast<uintptr_t>(project.value) != root) {
            error = "expected_audio_properties_project_changed";
            return false;
        }
        history = checkedProjectHistory(project.value, &error);
        if (!history || !partLengthHistoryTransitionBinary(history) || grouped()) {
            error = "idle_native_project_history_required";
            return false;
        }
        take = takeOk && bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));
        top = bridge_edit::top<Entry>(history);
        redo = bridge_edit::redo<Entry>(history);
        return true;
    }

    bool stillActive() {
        return nativeActivationSameRegistry(registry, runtime.snapshot()) && runtime.brokerRoot() == root &&
            runtime.brokerAvailable() && checkedProjectHistory(project.value, &error) == history && !grouped();
    }
    bool grouped() { return takeOk ? bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) : bridge_edit::historyBusy(slot<Flag>(history,14)(history)); }

    bool unchangedHistory() {
        return stillActive() && bridge_edit::top<Entry>(history) == top && bridge_edit::redo<Entry>(history) == redo;
    }
};

static bool snapshotTwice(ProjectFrame& project, Graph& first) {
    Graph second;
    return captureGraph(project.project.value, project.host(), first) &&
        captureGraph(project.project.value, project.host(), second) &&
        audio_event_geometry::same(first, second) && project.unchangedHistory();
}

// Deploy 22: read-only inspects capture lite graphs (target Audio event in full, other Audio events and MIDI Parts
// by identity only). Same two-capture agreement and history checks; writes keep snapshotTwice.
static bool snapshotTwiceLite(ProjectFrame& project, Graph& first, Graph& second, uintptr_t target) {
    return audio_event_geometry::captureGraphLite(project.project.value, project.host(), first, target) &&
        audio_event_geometry::captureGraphLite(project.project.value, project.host(), second, target, &first) &&
        audio_event_geometry::same(first, second) && project.unchangedHistory();
}

static void emitProperties(FILE* f, const Audio& audio) {
    const auto& payload = audio.payload;
    const float gain = linearGain(payload.gainBits);
    fprintf(f, "{\"event_ref\":\"%llx\",\"state_token\":\"%s\",\"gain_db\":",
        static_cast<unsigned long long>(audio.id), audio_event_geometry::token(audio).c_str());
    if (gain > 0) fprintf(f, "%.9g", toDb(gain)); else fputs("null", f);
    fprintf(f, ",\"gain_native_linear\":%.9g,\"gain_silent\":%s,\"muted\":%s,"
        "\"editable_gain_min_db\":%.0f,\"editable_gain_max_db\":%.0f}",
        gain, truth(gain == 0), truth(isMuted(payload.flags)), minimumGainDb, maximumGainDb);
}

static void inspect(FILE* f, const char* wire) {
    Scope scope;
    if (!wire || !parseScope(wire, scope) || scope.pid != GetCurrentProcessId() ||
        !liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        controlError(f, "explicit_current_audio_properties_pid_root_and_event_required");
        return;
    }
    ProjectFrame project;
    if (!profile(project.runtime.image) || !audioGeometryBinary(project.host()) || !project.open(scope)) {
        controlError(f, project.error ? project.error : "exact_native_audio_properties_profile_required");
        return;
    }
    Graph frame, second;
    if (!snapshotTwiceLite(project, frame, second, scope.event)) {
        controlError(f, frame.error ? frame.error : "stable_typed_audio_properties_snapshots_required");
        return;
    }
    const auto audio = audio_event_geometry::find(frame, scope.event);
    if (!audio || linearGain(audio->payload.gainBits) < 0) {
        controlError(f, "audio_properties_event_or_native_gain_invalid");
        return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"supported_properties\":[\"gain_db\",\"muted\"],\"properties\":", f);
    emitProperties(f, *audio);
    fputc(',', f);
    audio_event_geometry::emitCaptureDiagnostics(f, frame, second);
    fputc('}', f);
}

enum class Kind { Gain, Mute };
struct Command {
    Kind kind;
    uintptr_t event;
    uintptr_t owner;
    uint32_t value;
};

static bool commandMatches(uintptr_t image, uintptr_t native, const Command& expected) {
    const bool gain = expected.kind == Kind::Gain;
    const uintptr_t vtable = gain ? 0x5f9afa0 : 0x61d2b90;
    uint16_t flags = 0;
    if (!pointer(native, image + vtable) || !pointer(native + 0x10, image + vtable + 0x108) ||
        !read(native + 0x20, flags) || flags != 1 || !pointer(native + 0x28, expected.event) ||
        !pointer(native + 0x30, expected.owner)) {
        return false;
    }
    if (gain) {
        uint32_t value = 0;
        return read(native + 0x38, value) && value == expected.value;
    }
    uint8_t value = 0;
    return read(native + 0x38, value) && value == expected.value;
}

static bool queue(BridgeUnknown* edit, uintptr_t image, const Command& expected) {
    using Allocate = void* (*)(size_t);
    using Queue = void (*)(void*, void*);
    using Gain = void* (*)(void*, void*, void*, float);
    using Mute = void* (*)(void*, void*, void*, bool);
    const auto native = reinterpret_cast<Allocate>(image + 0x4ccb324)(0x40);
    if (!native) return false;
    const auto event = reinterpret_cast<void*>(expected.event);
    const auto owner = reinterpret_cast<void*>(expected.owner);
    auto command = expected.kind == Kind::Gain
        ? reinterpret_cast<Gain>(image + 0x1e42710)(native, event, owner, linearGain(expected.value))
        : reinterpret_cast<Mute>(image + 0x31737a0)(native, event, owner, expected.value != 0);
    if (command != native || !commandMatches(image, reinterpret_cast<uintptr_t>(native), expected)) {
        reinterpret_cast<BridgeUnknown*>(native)->release();
        return false;
    }
    auto aggregate = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(edit) - 0x10);
    reinterpret_cast<Queue>(image + 0x3183740)(aggregate, command);
    return true;
}

static bool queued(BridgeUnknown* edit, uintptr_t image, const std::vector<Command>& expected) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0, tail = 0;
    int count = 0;
    if (!audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) ||
        !read(primary + 0x28, macro) || !pointer(macro, image + 0x5ee1460) ||
        !pointer(macro + 0x10, image + 0x5ee1568) || !pointer(macro + 0x30, image + 0x5f36738) ||
        !read(macro + 0x40, count) || count != static_cast<int>(expected.size()) ||
        !read(macro + 0x48, node) || !read(macro + 0x50, tail)) {
        return false;
    }
    uintptr_t previous = 0;
    for (const auto& item : expected) {
        uintptr_t native = 0, next = 0;
        if (!node || !pointer(node + 0x10, previous) || !read(node + 8, native) ||
            !commandMatches(image, native, item) || !read(node, next)) {
            return false;
        }
        previous = node;
        node = next;
    }
    return !node && previous == tail;
}

static void editProperties(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    const auto fail = [&](const char* error) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"receipt_preserved\":false,\"automatic_retry\":false,\"error\":", f);
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !parse(wire, request) || request.scope.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_properties_target_state_token_and_gain_or_mute_required");
        return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_audio_properties_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioEdits;
    audio_event_geometry::CaptureCacheScope captureReuse(request.scope.event);
    ProjectFrame project;
    project.takeOk = true;   // build 46: written during a take (content read-back, take keys; owner: recording never blocks)
    const auto image = project.runtime.image;
    const auto host = project.host();
    if (!profile(image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, image) || !project.open(request.scope)) {
        fail(project.error ? project.error : "exact_native_audio_properties_profile_required");
        return;
    }
    const auto stable = [&]() { return project.unchangedHistory() && !project.runtime.pending().any(); };
    auto before = std::make_shared<Graph>();
    // D149. Keep the independently captured second graph as the expected
    // snapshot, instead of destroying it and cloning the full first graph.
    // The before receipt remains untouched, with all native pins retained.
    Graph expected;
    audio_event_geometry::captureCache.propertySource = before;
    if (!stable() || !captureGraph(project.project.value, host, *before) ||
        !captureGraph(project.project.value, host, expected, {}, false, before.get()) ||
        !audio_event_geometry::same(*before, expected) || !project.unchangedHistory()) {
        fail(before->error ? before->error : "fresh_audio_properties_graph_and_no_pending_receipts_required");
        return;
    }
    const auto audio = audio_event_geometry::find(*before, request.scope.event);
    if (!audio || audio_event_geometry::token(*audio) != request.stateToken || linearGain(audio->payload.gainBits) < 0) {
        fail("stale_or_unqualified_audio_properties_target");
        return;
    }
    const auto goal = desired(request, audio->payload.gainBits, audio->payload.flags);
    if (!goal.gainChange && !goal.muteChange && stable()) {
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"effect_verified\":true,\"changed\":false,"
            "\"receipt_preserved\":false,\"automatic_retry\":false,\"after\":", f);
        emitProperties(f, *audio);
        fputc('}', f);
        return;
    }

    constexpr uint32_t stockMuteLockMask = 1u << 14;
    audio_context_probe::Target target;
    p0_audio_event::RemoveCommand roles;
    const p0_audio_event::Request scope{request.scope.pid, request.scope.root, {}};
    if ((audio->payload.flags & stockMuteLockMask) ||
        !p0_audio_event::resolve(project.project.value, *before, *audio, scope, host, target, roles)) {
        fail("editable_exact_audio_event_parent_content_and_clip_required");
        return;
    }
    auto found = std::find_if(expected.audio.begin(), expected.audio.end(),
        [&](const Audio& row) { return row.id == audio->id; });
    if (found == expected.audio.end()) {
        fail("expected_audio_properties_readback_frame_unavailable");
        return;
    }
    found->payload.gainBits = goal.gain;
    found->payload.flags = goal.flags;
    std::vector<Command> commands;
    if (goal.gainChange) commands.push_back({Kind::Gain, roles.event, audio->payload.sourceClip, goal.gain});
    if (goal.muteChange) commands.push_back({Kind::Mute, roles.event, roles.owner, goal.flags & mutedFlag ? 1u : 0u});
    if (commands.empty()) {
        fail("audio_properties_project_or_history_changed_before_noop_readback");
        return;
    }

    const auto own = [](BridgeUnknown* p) {
        return std::shared_ptr<BridgeUnknown>(p, [](BridgeUnknown* entry) { if (entry) entry->release(); });
    };
    const auto historyPin = own(nlPinHistory(project.history, host));
    const auto entryBeforePin = own(project.top ? partLengthRetainHistoryEntry(project.top) : nullptr);
    if (!historyPin || (project.top && !entryBeforePin)) {
        fail("exact_audio_properties_history_references_required");
        return;
    }
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    MidiDynamicRef edit(nullptr);
    if (!stable() || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer(reinterpret_cast<uintptr_t>(edit.value), image + 0x61d3c30) ||
        slot<Result (*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host, true)) {
        fail("private_empty_mode_zero_audio_edit_required");
        return;
    }
    for (const auto& command : commands) {
        if (!queue(edit.value, image, command)) {
            fail("original_native_audio_property_command_queue_failed");
            return;
        }
    }
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!queued(edit.value, image, commands) || !captureGraph(project.project.value, host, check, {}, false, before.get()) ||
        !audio_event_geometry::same(*before, check) || !stable()) {
        fail("audio_properties_queue_or_project_changed_before_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event properties %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Properties;
    receipt.root = request.scope.root;
    receipt.target = request.scope.event;
    receipt.history = reinterpret_cast<uintptr_t>(project.history);
    receipt.previous = reinterpret_cast<uintptr_t>(project.top);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = entryBeforePin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.project.value, label); }   // build 54.1: cache off during Submit

    const auto top = project.stillActive() ? bridge_edit::top<Entry>(project.history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != project.top && supportedHistoryEntry(top) && partLengthHistoryEntryState(top, 1) &&
        ownedHistoryLabel(top, label)) {
        receipt.entryPin = own(partLengthRetainHistoryEntry(top));
    }
    audio_event_geometry::captureCache.propertySource = after;
    const bool complete = captureGraph(project.project.value, host, *after, {}, false, before.get()) &&
        captureGraph(project.project.value, host, check, {}, false, after.get()) &&
        audio_event_geometry::same(*after, check) &&
        project.stillActive() && bridge_edit::top<Entry>(project.history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const bool effect = complete && audio_event_geometry::same(expected, *after);
    const bool owned = audio_event_geometry::owned(project.project.value, project.history, true);
    receipt.verified = effect && owned;
    const auto settled = audio_event_geometry::settleByContent(effect, owned, complete, before.get(), complete ? after.get() : nullptr);   // build 46a

    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_and_stable_after\":%s,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"owned_entry\":\"%llx\","
        "\"audio_properties_request_id\":%llu,\"after\":", truth(audio_event_geometry::settledOk(settled)), commands.size(),
        truth(effect), truth(owned), truth(complete), truth(audio_event_geometry::settledKeepsReceipt(settled)), static_cast<unsigned long long>(receipt.entry), requestId);
    if (effect) emitProperties(f, *audio_event_geometry::find(*after, audio->id)); else fputs("null", f);
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_audio_properties_effect_or_history_unverified");
    audio_event_geometry::emitSettled(f, settled);
    audio_event_geometry::emitCaptureSteps(f);
    fputc('}', f);
    audio_event_geometry::finishSettled(settled);
}

static void control(FILE* f, const char* wire, const char* operation) {
    audio_geometry_owned_retain::Request request;
    const auto& receipt = audio_event_geometry::receipt;
    const bool parsed = audio_geometry_owned_retain::parse(wire, request)
        || (!strcmp(operation, "inspect") && !receipt.entry && p0_audio_event::inspectUnknown(wire, request));
    if (!parsed || request.pid != GetCurrentProcessId() || p0_audio_event::deletionInFlight ||
        !bridgeThread || GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Properties ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_properties_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Properties);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Properties || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_properties_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_properties
