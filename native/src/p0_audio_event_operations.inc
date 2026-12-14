#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_core.hpp"
#include "p0_audio_event_profiles.hpp"
#include "p0_audio_event_owner_profile.hpp"

namespace p0_audio_event {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::Node;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;

struct RemoveCommand { uintptr_t event = 0; uintptr_t owner = 0; };
static bool deletionInFlight = false;

struct DeleteCall {
    DeleteCall() { deletionInFlight = true; }
    ~DeleteCall() { deletionInFlight = false; }
};

template<class Value>
static bool read(uintptr_t p, Value& value) {
    return p && nativeWindowContextRead(p, &value, sizeof(value));
}

static bool pointer(uintptr_t p, uintptr_t expected) {
    uintptr_t actual = 0;
    return read(p, actual) && actual == expected;
}

static const Node* nodeById(const Graph& graph, uintptr_t id) {
    auto found = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const Node& row) { return row.id == id; });
    return found == graph.nodes.end() ? nullptr : &*found;
}

static bool resolve(BridgeUnknown* project, const Graph& before, const Audio& audio, const Request& request,
                    const unsigned char* host, audio_context_probe::Target& target, RemoveCommand& command) {
    const uintptr_t image = reinterpret_cast<uintptr_t>(host);
    const auto node = nodeById(before, audio.id);
    const auto track = node && node->audio ? nodeById(before, node->parent) : nullptr;
    if (!track || !track->track || track->vt != image + 0x5fa2908) return false;

    const audio_context_probe::Request scope{request.pid, request.root, audio.path};
    if (!audio_context_probe::resolve(project, scope, target) ||
        reinterpret_cast<uintptr_t>(target.event) != audio.id ||
        !audio_context_probe::eventRole(target.event, host)) {
        return false;
    }
    MidiDynamicRef context(normalLeftPrimary(target.parent, host));
    MidiDynamicRef event(normalLeftPrimary(target.event, host));
    if (!context.value || !event.value || !audio_context_probe::contextRole(context.value, host) ||
        reinterpret_cast<uintptr_t>(event.value) != audio.payload.primary ||
        !midiCensusCallable(midiCensusImage(), event.value, 90, nullptr) ||
        slot<bool (*)(void*)>(event.value, 90)(event.value)) {
        return false;
    }
    command.event = audio.payload.primary;
    command.owner = audio.context.parentOwner;
    MidiDynamicRef child(normalLeftPrimary(target.own, host));
    if (!p0_audio_event_owner::profile(image) || !child.value ||
        !audio_context_probe::contextRole(child.value, host) || track->id < 0x20) {
        return false;
    }
    p0_audio_event_owner::Join join;
    join.trackEvent = track->id - 0x20;
    join.audioEvent = command.event;
    join.parentContext = reinterpret_cast<uintptr_t>(context.value);
    join.graphParentContent = command.owner;
    join.audioClip = audio.payload.sourceClip;
    join.graphChildContent = audio.context.ownOwner;
    const auto childContext = reinterpret_cast<uintptr_t>(child.value);

    // MEditContext +28 is its MEvent. +30 is that event's content.
    // The original Remove command expects the parent's content pointer.
    return pointer(join.trackEvent, image + 0x5fa2448) &&
        read(join.trackEvent + 0x58, join.trackContent) &&
        read(join.parentContext + 0x28, join.parentEvent) &&
        read(join.parentContext + 0x30, join.parentContent) &&
        read(childContext + 0x28, join.childEvent) &&
        read(childContext + 0x30, join.childContent) &&
        read(childContext + 0xf0, join.childParentContext) &&
        p0_audio_event_owner::matches(join);
}

static bool queued(BridgeUnknown* edit, uintptr_t image, const std::vector<RemoveCommand>& expected) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, current = 0, tail = 0;
    int count = 0;
    if (!audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) ||
        !read(primary + 0x28, macro) || !pointer(macro, image + 0x5ee1460) ||
        !pointer(macro + 0x10, image + 0x5ee1568) || !pointer(macro + 0x30, image + 0x5f36738) ||
        !read(macro + 0x40, count) || count < 0 || static_cast<size_t>(count) != expected.size() ||
        !read(macro + 0x48, current) || !read(macro + 0x50, tail)) {
        return false;
    }
    uintptr_t previous = 0;
    for (const auto& row : expected) {
        uintptr_t native = 0, next = 0;
        uint16_t flags = 0;
        if (!current || !pointer(current + 0x10, previous) ||
            !read(current + 8, native) || !pointer(native, image + 0x61d1608) ||
            !pointer(native + 0x10, image + 0x61d1710) || !read(native + 0x20, flags) || flags != 1 ||
            !pointer(native + 0x28, row.event) || !pointer(native + 0x30, row.owner) || !read(current, next)) {
            return false;
        }
        previous = current;
        current = next;
    }
    return !current && previous == tail;
}

static const char* truth(bool value) { return value ? "true" : "false"; }

static void emitRefs(FILE* f, const Request& request) {
    fputc('[', f);
    for (size_t i = 0; i < request.targets.size(); ++i) {
        if (i) fputc(',', f);
        fprintf(f, "\"%llx\"", static_cast<unsigned long long>(request.targets[i].id));
    }
    fputc(']', f);
}

static void result(FILE* f, const Request& request, const char* error, bool submitted, size_t queueCount,
                   bool effect, bool owned, const Graph* observed, bool preserve,
                   const audio_event_geometry::Settled* settled = nullptr) {   // build 46a: post-Submit replies settle by content
    if (settled) preserve = audio_event_geometry::settledKeepsReceipt(*settled);
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"submit_count\":%u,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_and_stable_after\":%s,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"targeted_event_refs\":",
        truth(settled ? audio_event_geometry::settledOk(*settled) : effect && owned), truth(submitted), submitted ? 1u : 0u, queueCount, truth(effect), truth(owned),
        truth(observed != nullptr), truth(preserve));
    emitRefs(f, request);
    fputs(",\"deleted_event_refs\":", f);
    if (effect) emitRefs(f, request); else fputs("null", f);
    fputs(",\"after\":", f);
    if (observed) {
        fprintf(f, "{\"audio_event_count\":%zu,\"target_events\":[", observed->audio.size());
        for (size_t i = 0; i < request.targets.size(); ++i) {
            if (i) fputc(',', f);
            const auto id = request.targets[i].id;
            fprintf(f, "{\"event_ref\":\"%llx\",\"present\":%s}",
                static_cast<unsigned long long>(id), truth(audio_event_geometry::find(*observed, id) != nullptr));
        }
        fputs("]}", f);
    } else {
        fputs("null", f);
    }
    const auto& receipt = audio_event_geometry::receipt;
    if (preserve) {
        fprintf(f, ",\"owned_entry\":\"%llx\",\"audio_delete_request_id\":%llu",
            static_cast<unsigned long long>(receipt.entry), audio_event_geometry::receiptRequest);
    }
    fputs(",\"error\":", f);
    if (settled) audio_event_geometry::emitSettledError(f, *settled, error ? error : "submitted_audio_delete_effect_or_history_unverified");
    else if (error) jsonString(f, error); else fputs("null", f);
    if (settled) audio_event_geometry::emitSettled(f, *settled);
    fputc('}', f);
}

static void erase(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    size_t queueCount = 0;
    auto fail = [&](const char* error) { result(f, request, error, false, queueCount, false, false, nullptr, false); };
    if (!wire || !parse(wire, request) || request.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_event_ids_state_tokens_and_project_identity_required");
        return;
    }
    if (!liveBroker || GetCurrentThreadId() != bridgeThread || !bridgeThread || deletionInFlight) {
        fail("native_audio_delete_host_thread_unavailable");
        return;
    }
    const DeleteCall call;
    audio_event_geometry::CaptureCacheScope captureReuse(request.targets.empty() ? 0 : request.targets.front().id);
    NativeProjectActivationRuntime runtime;
    const auto host = reinterpret_cast<const unsigned char*>(runtime.image);
    if (!profile(runtime.image) || !audioGeometryBinary(host) || !existingDeleteBinary(host)
        || !audio_history_write_profile::submitBinary(nativeWindowContextRead, runtime.image)) {
        fail("exact_native_audio_delete_profile_required");
        return;
    }
    const auto scope = runtime.snapshot();
    if (!scope.available || scope.busy || scope.blocked || scope.activeRoot != request.root ||
        runtime.brokerRoot() != request.root || !runtime.brokerAvailable() || runtime.pending().any()) {
        fail("fresh_active_project_and_empty_mutation_receipts_required");
        return;
    }
    auto active = [&]() {
        return nativeActivationSameRegistry(scope, runtime.snapshot()) &&
            runtime.brokerRoot() == request.root && runtime.brokerAvailable();
    };
    MidiDynamicRef project(currentProjectOwned());
    if (!project.value || reinterpret_cast<uintptr_t>(project.value) != request.root) {
        fail("expected_audio_delete_project_changed");
        return;
    }
    using Entry = void* (*)(void*);
    using Flag = bool (*)(void*);
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Submit = void (*)(void*, void*, const wchar_t*);
    const char* historyError = nullptr;
    auto history = checkedProjectHistory(project.value, &historyError);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))) {
        fail("idle_native_project_history_required");
        return;
    }
    const auto oldTop = bridge_edit::top<Entry>(history);
    const auto oldRedo = bridge_edit::redo<Entry>(history);
    auto stable = [&]() {
        return active() && checkedProjectHistory(project.value, &historyError) == history
            && !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) && bridge_edit::top<Entry>(history) == oldTop
            && bridge_edit::redo<Entry>(history) == oldRedo && !runtime.pending().any();
    };
    auto ownHistory = [](BridgeUnknown* p) {
        return std::shared_ptr<BridgeUnknown>(p, [](BridgeUnknown* entry) { if (entry) entry->release(); });
    };
    auto historyPin = ownHistory(nlPinHistory(history, host));
    auto previousPin = ownHistory(oldTop ? partLengthRetainHistoryEntry(oldTop) : nullptr);
    if (!historyPin || (oldTop && !previousPin)) {
        fail("exact_audio_delete_history_references_required");
        return;
    }
    auto before = std::make_shared<Graph>();
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!captureGraph(project.value, host, *before) || !stable()) {
        fail(before->error ? before->error : "complete_audio_delete_graph_required");
        return;
    }
    Graph expected = *before;
    if (!removeExpected(expected, request.targets)) {
        fail("all_audio_delete_targets_must_be_present");
        return;
    }
    std::vector<std::unique_ptr<audio_context_probe::Target>> targets;
    std::vector<RemoveCommand> commands;
    for (const auto& target : request.targets) {
        const auto audio = audio_event_geometry::find(*before, target.id);
        auto resolved = std::make_unique<audio_context_probe::Target>();
        RemoveCommand command;
        if (!audio || audio_event_geometry::token(*audio) != target.stateToken ||
            !resolve(project.value, *before, *audio, request, host, *resolved, command)) {
            fail("stale_or_unqualified_audio_delete_target");
            return;
        }
        commands.push_back(command);
        targets.push_back(std::move(resolved));
    }

    MidiDynamicRef edit(nullptr);
    if (slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer(reinterpret_cast<uintptr_t>(edit.value), runtime.image + 0x61d3c30) ||
        slot<Result (*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host, true)) {
        fail("private_empty_mode_zero_audio_edit_required");
        return;
    }
    for (const auto& target : targets) {
        if (existingDeleteInvokeRemove(edit.value, target->parent, target->event) != OK) {
            fail("native_audio_remove_queue_refused");
            return;
        }
        ++queueCount;
    }
    if (!queued(edit.value, runtime.image, commands) || !captureGraph(project.value, host, check) ||
        !audio_event_geometry::same(*before, check) || !stable()) {
        fail("queued_audio_remove_identity_or_full_graph_changed_no_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event delete %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Delete;
    receipt.root = request.root;
    receipt.target = request.targets.front().id;
    receipt.history = reinterpret_cast<uintptr_t>(history);
    receipt.previous = reinterpret_cast<uintptr_t>(oldTop);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = previousPin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.value, label); }   // build 54.1: cache off during Submit

    auto top = active() && checkedProjectHistory(project.value, &historyError) == history
        ? bridge_edit::top<Entry>(history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != oldTop && supportedHistoryEntry(top) &&
        partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, label)) {
        receipt.entryPin = ownHistory(partLengthRetainHistoryEntry(top));
    }
    const bool observed = captureGraph(project.value, host, *after) && captureGraph(project.value, host, check)
        && audio_event_geometry::same(*after, check) && active()
        && checkedProjectHistory(project.value, &historyError) == history && !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))
        && bridge_edit::top<Entry>(history) == top;
    if (observed) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const bool effect = observed && audio_event_geometry::same(expected, *after);
    const bool ownsCurrentEntry = audio_event_geometry::owned(project.value, history, true);
    receipt.verified = effect && ownsCurrentEntry;
    const auto settled = audio_event_geometry::settleByContent(effect, ownsCurrentEntry, observed, before.get(), observed ? after.get() : nullptr);
    result(f, request, receipt.verified ? nullptr : "submitted_audio_delete_effect_or_history_unverified",
        true, queueCount, effect, ownsCurrentEntry, observed ? after.get() : nullptr, true, &settled);
    audio_event_geometry::finishSettled(settled);
}

static bool inspectUnknown(const char* wire, audio_geometry_owned_retain::Request& request) {
    if (!wire) return false;
    int used = 0;
    if (sscanf(wire, "expected_pid=%u:expected_root=%llx:expected_entry=0:expected_request_id=%llu%n",
            &request.pid, &request.root, &request.request, &used) != 3 || !used || wire[used]) {
        return false;
    }
    char canonical[192]{};
    snprintf(canonical, sizeof(canonical),
        "expected_pid=%u:expected_root=%llx:expected_entry=0:expected_request_id=%llu",
        request.pid, request.root, request.request);
    return request.pid && request.root && request.request && !strcmp(wire, canonical);
}

static void releaseDeleteReceipt() {
    // Keep the original root and history alive while the receipt drops event and entry references.
    const auto project = audio_event_geometry::receipt.projectPin;
    const auto history = audio_event_geometry::receipt.historyPin;
    audio_event_geometry::clear();
}

static void control(FILE* f, const char* wire, const char* operation) {
    audio_geometry_owned_retain::Request request;
    const auto& receipt = audio_event_geometry::receipt;
    const bool parsed = audio_geometry_owned_retain::parse(wire, request)
        || (!strcmp(operation, "inspect") && !receipt.entry && inspectUnknown(wire, request));
    if (!parsed || request.pid != GetCurrentProcessId() || deletionInFlight ||
        GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Delete ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_delete_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        // Retain releases the bridge's strong references after a verified edit.
        releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Delete);
}

static void acknowledge(FILE* f, const char* wire) {
    Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || GetCurrentThreadId() != bridgeThread ||
        deletionInFlight || receipt.kind != ReceiptKind::Delete || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_delete_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    // This recovery is independent of any live project. The receipt owns its native references.
    releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}",
        truth(knownEntry));
}

}  // namespace p0_audio_event
