#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_split_core.hpp"
#include "p0_audio_event_split_profiles.hpp"

namespace p0_audio_event_split {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using p0_audio_event::nodeById;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;
using p0_audio_event_duplicate::Request;
using p0_audio_event_duplicate::sameSeconds;
using p0_audio_event_duplicate::VolumeScope;
using p0_audio_event_duplicate::VolumePhase;
using p0_audio_event_properties::Entry;
using p0_audio_event_properties::ProjectFrame;
using p0_audio_event_properties::snapshotTwice;

static bool eventList(uintptr_t list, uintptr_t image, size_t count, uintptr_t* items) {
    uintptr_t node = 0, tail = 0, last = 0;
    int observed = -1;
    if (!pointer(list, image + 0x5ede808) || !read(list + 0x10, observed) ||
        observed != static_cast<int>(count) || !read(list + 0x18, node) || !read(list + 0x20, tail)) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!node || !read(node + 8, items[i]) || !items[i]) return false;
        last = node;
        if (!read(last, node)) return false;
    }
    return !node && last == tail;
}

// Deploy 32: a list of any length (group members of a grouped source ride along in the stock command).
static bool eventListAny(uintptr_t list, uintptr_t image, std::vector<uintptr_t>* items = nullptr) {
    int observed = -1;
    uintptr_t node = 0, tail = 0, last = 0;
    if (!pointer(list, image + 0x5ede808) || !read(list + 0x10, observed) || observed < 0 || observed > 4096 ||
        !read(list + 0x18, node) || !read(list + 0x20, tail)) return false;
    for (int i = 0; i < observed; ++i) {
        uintptr_t item = 0;
        if (!node || !read(node + 8, item) || !item) return false;
        if (items) items->push_back(item);
        last = node;
        if (!read(last, node)) return false;
    }
    return !node && (observed == 0 || last == tail);
}

static bool stagedCommand(uintptr_t image, uintptr_t command, const Audio& source, uintptr_t parent, double cut, bool relaxed = false) {
    uint16_t flags = 0;
    uint8_t auxiliaryMode = 0;
    int cutCount = 0;
    uintptr_t copy = 0, node = 0, original = 0, parentEvent = 0;
    double storedCut = 0, origin = 0;
    TimeRawDescriptor descriptor{}, originDescriptor{};
    return pointer(command, image + 0x61d1a78) && pointer(command + 0x10, image + 0x61d1b88) &&
        read(command + 0x20, flags) && flags == 1 && pointer(command + 0x28, source.context.parentOwner) &&
        (relaxed ? eventListAny(command + 0x30, image) : eventList(command + 0x30, image, 0, nullptr)) &&
        (relaxed ? [&] { std::vector<uintptr_t> items; return eventListAny(command + 0x58, image, &items) && !items.empty() &&
                     std::find(items.begin(), items.end(), source.payload.primary) != items.end(); }()
                 : (eventList(command + 0x58, image, 1, &original) && original == source.payload.primary)) &&
        (relaxed ? eventListAny(command + 0x80, image) && eventListAny(command + 0xa8, image)
                 : eventList(command + 0x80, image, 0, nullptr) && eventList(command + 0xa8, image, 0, nullptr)) &&
        read(command + 0xd0, auxiliaryMode) && (relaxed || !auxiliaryMode) && read(command + 0xd8, copy) && copy != parent &&
        pointer(copy, image + 0x61d4008) &&
        read(parent + 0x28, parentEvent) && parentEvent && pointer(copy + 0x28, parentEvent) &&
        pointer(copy + 0x30, source.context.parentOwner) &&
        read(copy + 0x58, descriptor) && audio_context_probe::dsame(descriptor, source.context.parent.legacy.descriptor58) &&
        read(copy + 0x80, origin) && audio_event_payload::bitsEqual(origin, source.context.parent.origin.coordinate) &&
        read(copy + 0x88, originDescriptor) && audio_context_probe::dsame(originDescriptor, source.context.parent.origin.descriptor88) &&
        pointer(command + 0xe0, image + 0x61d1a00) && read(command + 0xf0, cutCount) && cutCount == 1 &&
        read(command + 0xf8, node) && node && pointer(command + 0x100, node) &&
        pointer(node, 0) && read(node + 8, storedCut) && audio_event_payload::bitsEqual(storedCut, cut);
}

static bool soleCommand(BridgeUnknown* edit, uintptr_t image, uintptr_t command) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0;
    int count = 0;
    return audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) &&
        read(primary + 0x28, macro) && pointer(macro, image + 0x5ee1460) &&
        pointer(macro + 0x10, image + 0x5ee1568) && pointer(macro + 0x30, image + 0x5f36738) &&
        read(macro + 0x40, count) && count == 1 && read(macro + 0x48, node) && node &&
        pointer(macro + 0x50, node) && pointer(node, 0) && pointer(node + 0x10, 0) &&
        pointer(node + 8, command);
}

static Range range(const Audio& audio) {
    return {audio.context.parentStart, audio.formalEnd, audio.payload.rawOffset, audio.payload.rawLength};
}

static bool resultMatches(const Audio& source, const Audio& result, const VolumeScope& volume) {
    auto expected = source.payload;
    expected.rawLength = result.payload.rawLength;
    expected.rawOffset = result.payload.rawOffset;
    return p0_audio_event_duplicate::clonePayloadMatches(expected, result.payload, result.payload.nativeStart,
                                                       volume, VolumePhase::ProjectBoundClone) &&
        !wcscmp(source.name, result.name) && result.context.parentOwner == source.context.parentOwner &&
        result.context.ownOwner == source.payload.sourceClip &&
        audio_context_probe::csame(source.context.parent, result.context.parent) &&
        audio_event_geometry::sourceDomain(result) == audio_source_unit_domain::Kind::Sample;
}

// Deploy 32 (grouped / locked / faded sources): the stock command may split group members too. Find the two halves
// of THIS source among the command's results; other changes are counted and reported, not refused.
static bool relaxedPair(const Graph& before, const Graph& after, uintptr_t image, uintptr_t native,
                        const Audio& source, double cut, const VolumeScope& volume,
                        const Audio*& left, const Audio*& right) {
    std::vector<uintptr_t> raw;
    if (!eventListAny(native + 0x30, image, &raw) || raw.size() < 2 || nodeById(after, source.id)) return false;
    std::vector<const Audio*> mine;
    for (auto r : raw) {
        if (r > UINTPTR_MAX - 0x20) return false;
        const auto a = audio_event_geometry::find(after, r + 0x20);
        if (a && !nodeById(before, a->id) && a->context.parentOwner == source.context.parentOwner &&
            a->context.ownOwner == source.payload.sourceClip) mine.push_back(a);
    }
    for (size_t i = 0; i < mine.size(); ++i) for (size_t k = 0; k < mine.size(); ++k) {
        if (i == k) continue;
        const Audio* l = mine[i];
        const Audio* r = mine[k];
        if (l->context.parentStart > r->context.parentStart) continue;
        if (resultMatches(source, *l, volume) && resultMatches(source, *r, volume) && contiguous(range(source), range(*l), range(*r), cut)) {
            left = l; right = r; return true;
        }
    }
    return false;
}

static bool verifiedPair(const Graph& before, const Graph& after, uintptr_t image, uintptr_t native,
                         const Audio& source, double cut, const VolumeScope& volume,
                         const Audio*& left, const Audio*& right) {
    uintptr_t raw[2]{};
    if (!eventList(native + 0x30, image, 2, raw) || raw[0] > UINTPTR_MAX - 0x20 ||
        raw[1] > UINTPTR_MAX - 0x20 || raw[0] == raw[1] || nodeById(after, source.id)) {
        return false;
    }
    left = audio_event_geometry::find(after, raw[0] + 0x20);
    right = audio_event_geometry::find(after, raw[1] + 0x20);
    if (!left || !right || nodeById(before, left->id) || nodeById(before, right->id)) return false;
    if (source.payload.auxiliaryModel &&
        (left->payload.auxiliaryModel == right->payload.auxiliaryModel ||
         !p0_audio_event_duplicate::freshModel(before, left->payload.auxiliaryModel) ||
         !p0_audio_event_duplicate::freshModel(before, right->payload.auxiliaryModel))) return false;
    if (left->context.parentStart > right->context.parentStart) std::swap(left, right);
    const auto node = nodeById(before, source.id);
    const auto a = nodeById(after, left->id);
    const auto b = nodeById(after, right->id);
    return node && a && b && a->parent == node->parent && b->parent == node->parent &&
        a->vt == node->vt && b->vt == node->vt && resultMatches(source, *left, volume) &&
        resultMatches(source, *right, volume) && contiguous(range(source), range(*left), range(*right), cut) &&
        splitPeers(before, after, source.id, left->id, right->id, [&](const Graph& x, const Graph& y) {
            // build 51 (live build 49): a crossfade partner is re-linked to a crossfade object Cubase re-creates; compare peers by content
            return audio_event_geometry::same(x, y) || (audio_event_payload::crossfadeLinked(source.payload) && audio_event_geometry::sameContent(x, y)); });
}

static void split(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    const auto fail = [&](const char* error) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"left_event_ref\":null,\"right_event_ref\":null,\"automatic_retry\":false,\"error\":", f);
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !p0_audio_event_duplicate::parse(wire, request) || request.positions.size() != 1 ||
        request.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_event_state_and_project_cut_seconds_required");
        return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_audio_split_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioEdits;
    audio_event_geometry::CaptureCacheScope captureReuse(request.event);
    ProjectFrame project;
    project.takeOk = true;   // build 46: written during a take (content read-back, take keys; owner: recording never blocks)
    const auto image = project.runtime.image;
    const auto host = project.host();
    const p0_audio_event_properties::Scope scope{request.pid, request.root, request.event};
    if (!profile(image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, image) || !project.open(scope)) {
        fail(project.error ? project.error : "exact_native_audio_split_profile_required");
        return;
    }
    const auto stable = [&]() { return project.unchangedHistory() && !project.runtime.pending().any(); };
    auto before = std::make_shared<Graph>();
    if (!stable() || !snapshotTwice(project, *before)) {
        fail(before->error ? before->error : "fresh_audio_split_graph_and_no_pending_receipts_required");
        return;
    }
    const auto source = audio_event_geometry::find(*before, request.event);
    audio_context_probe::Target target;
    p0_audio_event::RemoveCommand roles;
    const p0_audio_event::Request ownerScope{request.pid, request.root, {}};
    if (!source || audio_event_geometry::token(*source) != request.stateToken ||
        !p0_audio_event::resolve(project.project.value, *before, *source, ownerScope, host, target, roles)) {
        fail("stale_or_unqualified_audio_split_source");
        return;
    }
    // Deploy 32: faded, locked, grouped and snap-pointed sources are split as Cubase's own Split does; the halves
    // are verified as far as they are this source's, and what they carry (fades, flags, snap) is reported. Group
    // members split by the same stock command are counted (other_events_changed), never refused.
    if (request.positions.size() != 1) { fail("split_takes_exactly_one_cut_seconds"); return; }
    const bool relaxed = (source->payload.flags & p0_audio_event_duplicate::lockOrGroupFlags) != 0;
    if (!p0_audio_event_duplicate::copyablePayload(source->payload) || source->independentRate.owner ||
        audio_event_geometry::sourceDomain(*source) != audio_source_unit_domain::Kind::Sample) {
        fail("source_payload_unreadable_or_time_stretched_or_not_sample_domain");
        return;
    }
    VolumeScope volume;
    if (!p0_audio_event_duplicate::sourceModel(*source, image, project.registry.activeObject, volume)) {
        p0_audio_event_duplicate::emitSourceModelRefusal(f);
        fail("source_audio_split_requires_exact_owned_empty_volume_curve_model");
        return;
    }

    MidiDynamicRef context(normalLeftPrimary(target.parent, host));
    if (!context.value || !audio_context_probe::contextRole(context.value, host)) {
        fail("exact_parent_audio_split_context_required");
        return;
    }
    using Boundary = double (*)(void*, void*);
    const auto original = reinterpret_cast<void*>(roles.event);
    const double start = reinterpret_cast<Boundary>(image + 0x3187670)(context.value, original);
    const double end = reinterpret_cast<Boundary>(image + 0x31882c0)(context.value, original);
    const double cut = request.positionSeconds;
    if (!sameSeconds(start, source->context.parentStart) || !sameSeconds(end, source->formalEnd) ||
        !interior(cut, start, end)) {
        fail("cut_must_be_at_least_point_0001_project_seconds_inside_qualified_audio_event");
        return;
    }

    const auto own = [](BridgeUnknown* p) {
        return std::shared_ptr<BridgeUnknown>(p, [](BridgeUnknown* entry) { if (entry) entry->release(); });
    };
    const auto historyPin = own(nlPinHistory(project.history, host));
    const auto previousPin = own(project.top ? partLengthRetainHistoryEntry(project.top) : nullptr);
    if (!historyPin || (project.top && !previousPin)) {
        fail("exact_audio_split_history_references_required");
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
    using Allocate = void* (*)(size_t);
    using Construct = void* (*)(void*, void*, void*, double);
    auto memory = reinterpret_cast<Allocate>(image + 0x4ccb324)(0x108);
    if (!memory) {
        fail("native_audio_split_command_allocation_failed");
        return;
    }
    MidiDynamicRef command(reinterpret_cast<BridgeUnknown*>(memory));
    const auto address = reinterpret_cast<uintptr_t>(memory);
    if (reinterpret_cast<Construct>(image + 0x3171250)(memory, original, context.value, cut) != memory ||
        !stagedCommand(image, address, *source, reinterpret_cast<uintptr_t>(context.value), cut, relaxed)) {
        fail("native_audio_split_command_payload_did_not_match_explicit_cut");
        return;
    }
    // Keep an independent command reference to verify both produced identities.
    const auto commandPin = audio_event_geometry::pin(command.value);
    using Queue = void (*)(void*, void*);
    auto aggregate = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(edit.value) - 0x10);
    reinterpret_cast<Queue>(image + 0x3183740)(aggregate, command.value);
    command.value = nullptr;

    auto after = std::make_shared<Graph>();
    Graph check;
    if (!soleCommand(edit.value, image, address) ||
        !stagedCommand(image, address, *source, reinterpret_cast<uintptr_t>(context.value), cut, relaxed) ||
        !captureGraph(project.project.value, host, check) ||
        !audio_event_geometry::same(*before, check) ||
        (source->payload.auxiliaryModel &&
         !p0_audio_event_duplicate::emptyModel(source->payload, volume, volume.source)) || !stable()) {
        fail("audio_split_queue_or_project_changed_before_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event split %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Split;
    receipt.root = request.root;
    receipt.target = request.event;
    receipt.history = reinterpret_cast<uintptr_t>(project.history);
    receipt.previous = reinterpret_cast<uintptr_t>(project.top);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = previousPin;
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
    const bool complete = captureGraph(project.project.value, host, *after) &&
        captureGraph(project.project.value, host, check) && audio_event_geometry::same(*after, check) &&
        project.stillActive() && bridge_edit::top<Entry>(project.history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const Audio* left = nullptr;
    const Audio* right = nullptr;
    const Audio* secondLeft = nullptr;
    const Audio* secondRight = nullptr;
    const auto pair = relaxed ? relaxedPair : verifiedPair;
    const bool effect = complete && pair(*before, *after, image, address, *source, cut, volume, left, right) &&
        (!source->payload.auxiliaryModel ||
         pair(*before, check, image, address, *source, cut, volume, secondLeft, secondRight));
    const bool unchanged = complete && audio_event_geometry::same(*before, *after);
    const bool owned = audio_event_geometry::owned(project.project.value, project.history, true);
    receipt.verified = effect && owned;
    const auto settled = audio_event_geometry::settleByContent(effect, owned, complete, before.get(), complete ? after.get() : nullptr);   // build 46a

    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":1,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_and_stable_after\":%s,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"cut_seconds\":%.17g,"
        "\"source_event_ref\":\"%llx\",\"owned_entry\":\"%llx\",\"audio_split_request_id\":%llu,",
        truth(audio_event_geometry::settledOk(settled)), truth(effect), truth(owned), truth(complete), truth(audio_event_geometry::settledKeepsReceipt(settled)), cut,
        static_cast<unsigned long long>(source->id), static_cast<unsigned long long>(receipt.entry), requestId);
    if (effect) {
        fprintf(f, "\"left_event_ref\":\"%llx\",\"right_event_ref\":\"%llx\",\"after\":{\"left\":",
            static_cast<unsigned long long>(left->id), static_cast<unsigned long long>(right->id));
        audio_event_geometry::LayerGraphScope layerScope(after.get());
        audio_event_geometry::emitAudio(f, *left);
        fputs(",\"right\":", f);
        audio_event_geometry::emitAudio(f, *right);
        fputs("},\"carried\":{", f);
        p0_audio_event_duplicate::emitCarried(f, "left", source->payload, left->payload);
        fputc(',', f);
        p0_audio_event_duplicate::emitCarried(f, "right", source->payload, right->payload);
        fputc('}', f);
    } else {
        fputs("\"left_event_ref\":null,\"right_event_ref\":null,\"after\":null", f);
    }
    fprintf(f, ",\"crossfade_linked_source\":%s", truth(audio_event_payload::crossfadeLinked(source->payload)));   // build 51
    fprintf(f, ",\"source_lock_or_group_bits\":\"%x\",\"other_events_changed\":%lld,\"cubase_made_no_change\":%s",
            source->payload.flags & p0_audio_event_duplicate::lockOrGroupFlags,
            complete ? static_cast<long long>(after->audio.size()) - static_cast<long long>(before->audio.size()) - (effect ? 1 : 0) : -1LL,
            truth(unchanged));
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_audio_split_effect_or_history_unverified");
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
        !bridgeThread || GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Split ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_split_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Split);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Split || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_split_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_split
