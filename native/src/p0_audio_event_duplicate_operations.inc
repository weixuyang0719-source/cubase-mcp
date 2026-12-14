#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_duplicate_core.hpp"
#include "p0_audio_event_duplicate_profiles.hpp"
#include "p0_audio_event_volume_model.hpp"

namespace p0_audio_event_duplicate {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using p0_audio_event::nodeById;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;

using AudioPayload = audio_event_payload::Snapshot;
using audio_event_payload::bitsEqual;

struct Placement {
    double nativeStart = 0;
    double startSeconds = 0;
    double endSeconds = 0;
};

// Deploy 32: what the copy/split verifier can compare. Fades, attributes, lock/group flags and snap are taken from
// the result and REPORTED, not refused (Cubase's Duplicate keeps fades; build-31 blind round stopped on this refusal).
static constexpr uint32_t lockOrGroupFlags = 0x4400;   // native AudioEvent flag bits for lock / group membership (split, deploy 2x)
static bool copyablePayload(const AudioPayload& payload) {
    return payload.complete && payload.fades[0].complete && payload.fades[1].complete &&
        payload.attributeFrame.enumerated && payload.attributeFrame.valuesComplete;
}

using VolumeScope = p0_audio_volume_model::Scope;
using VolumePhase = p0_audio_volume_model::Phase;

static bool emptyModel(const AudioPayload& payload, const VolumeScope& scope, VolumePhase phase,
                       const char** failure = nullptr) {
    auto reader = nativeWindowContextRead;
    return p0_audio_volume_model::empty(reader, scope, payload.primary, payload.sourceClip,
                                       payload.auxiliaryModel, phase, failure);
}

// Why the last sourceModel() refused, for an actionable reply (bridge thread only).
static const char* sourceModelFailure = nullptr;
static uint32_t sourceModelFlags = 0;

static bool sourceModel(const Audio& source, uintptr_t image, uintptr_t projectObject, VolumeScope& volume) {
    sourceModelFailure = nullptr;
    sourceModelFlags = 0;
    if (!source.payload.auxiliaryModel) return true;
    volume = {image, projectObject, source.durationDescriptor.payload8};
    auto reader = nativeWindowContextRead;
    if (!p0_audio_volume_model::profile(image, reader)) {
        sourceModelFailure = "model_profile";
        return false;
    }
    return p0_audio_volume_model::qualifiedSource(reader, volume, source.payload.primary, source.payload.sourceClip,
                                                  source.payload.auxiliaryModel, &sourceModelFailure, &sourceModelFlags);
}

static void emitSourceModelRefusal(FILE* f) {
    fputs("\"volume_model_check\":", f);
    jsonString(f, sourceModelFailure ? sourceModelFailure : "unknown");
    fprintf(f, ",\"volume_model_flags\":\"%x\",", sourceModelFlags);
}

static bool freshModel(const Graph& baseline, uintptr_t model) {
    if (!model) return true;
    return std::none_of(baseline.audio.begin(), baseline.audio.end(), [&](const Audio& event) {
        return event.payload.auxiliaryModel == model;
    });
}

// A detached, non-empty model identity must be private to its event. Reject aliases before
// queuing any action: a later clone can rebind the observer of an earlier one. Zero denotes no model.
static bool claimVolumeModel(std::unordered_set<uintptr_t>& existingModels, uintptr_t model) {
    return !model || existingModels.insert(model).second;
}

static bool clonePayloadMatches(const AudioPayload& source, const AudioPayload& copy, double nativeStart,
                                const VolumeScope& volume, VolumePhase phase) {
    if (!copyablePayload(source) || !copyablePayload(copy) || source.primary == copy.primary) return false;
    auto expected = source;
    // Carried state is reported (emitCarried), not predicted: fades, attributes and the snap point come from the copy.
    expected.fades[0] = copy.fades[0];
    expected.fades[1] = copy.fades[1];
    expected.attributeFrame = copy.attributeFrame;
    expected.snap = copy.snap;
    if (source.auxiliaryModel) {
        if (source.auxiliaryModel == copy.auxiliaryModel || !emptyModel(copy, volume, phase)) return false;
        expected.auxiliaryModel = copy.auxiliaryModel;
    }
    constexpr uint32_t flagsPreservedByCopy = 0xfffffbfa;
    expected.primary = copy.primary;
    expected.nativeStart = nativeStart;
    expected.flags &= flagsPreservedByCopy;
    expected.flags = (expected.flags & ~lockOrGroupFlags) | (copy.flags & lockOrGroupFlags);   // reported, not predicted
    return audio_event_payload::same(expected, copy);
}

static bool place(BridgeUnknown* clone, BridgeUnknown* generic, BridgeUnknown* context,
                  const Audio& source, double requested, const unsigned char* host,
                  const VolumeScope& volume, AudioPayload& positioned, Placement& placement) {
    MidiDynamicRef parent(normalLeftPrimary(context, host));
    if (!parent.value || !audio_context_probe::contextRole(parent.value, host) ||
        !audio_context_probe::secondsContext(context, host)) {
        return false;
    }
    using Map = double (*)(void*, double);
    const auto toNative = reinterpret_cast<Map>(host + 0x3187110);
    const auto toSeconds = reinterpret_cast<Map>(host + 0x3186fe0);
    placement.nativeStart = toNative(parent.value, requested);
    if (!std::isfinite(placement.nativeStart)) return false;
    const double canonical = toSeconds(parent.value, placement.nativeStart);
    if (!std::isfinite(canonical) || canonical < 0 || canonical > 1000000) return false;

    slot<void (*)(void*, double)>(clone, 26)(clone, placement.nativeStart);
    positioned = audio_event_payload::capture(audio_event_geometry::read, nullptr,
        reinterpret_cast<uintptr_t>(generic), reinterpret_cast<uintptr_t>(host));
    using Formal = double (*)(void*, void*);
    placement.startSeconds = slot<Formal>(generic, 20)(generic, context);
    placement.endSeconds = slot<Formal>(generic, 24)(generic, context);
    return clonePayloadMatches(source.payload, positioned, placement.nativeStart, volume, VolumePhase::DetachedClone) &&
        sameSeconds(placement.startSeconds, canonical) &&
        std::isfinite(placement.endSeconds) && placement.endSeconds > placement.startSeconds &&
        sameSeconds(placement.endSeconds, placement.startSeconds + (source.formalEnd - source.context.parentStart));
}

static bool singleAdd(BridgeUnknown* edit, uintptr_t image, uintptr_t clone, uintptr_t owner) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0, add = 0;
    int count = 0;
    uint16_t flags = 0;
    return audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) &&
        read(primary + 0x28, macro) && pointer(macro, image + 0x5ee1460) &&
        pointer(macro + 0x10, image + 0x5ee1568) && pointer(macro + 0x30, image + 0x5f36738) &&
        read(macro + 0x40, count) && count == 1 && read(macro + 0x48, node) && node &&
        pointer(macro + 0x50, node) && pointer(node, 0) && pointer(node + 0x10, 0) &&
        read(node + 8, add) && pointer(add, image + 0x6002678) &&
        pointer(add + 0x10, image + 0x6002780) && read(add + 0x20, flags) && flags == 1 &&
        pointer(add + 0x28, clone) && pointer(add + 0x30, owner);
}

struct CopyReading {
    const audio_event_geometry::Node* node = nullptr;
    const Audio* frame = nullptr;
};

struct EffectCheck {
    const Audio* candidate = nullptr;
    const char* predicate = nullptr;
    const char* modelField = nullptr;
    const char* peerField = nullptr;
    bool startModeSetByHost = false;     // build 45: same-start copy, host changed payload +0x80 only
    uint32_t expectedStartMode = 0, observedStartMode = 0;
};

static const char* peerDifference(const Graph& before, const Graph& peers) {
    if (!audio_event_geometry::nodesSame(before, peers)) return "node_identity_or_metadata";
    for (const auto& audio : before.audio) {
        const auto matching = audio_event_geometry::find(peers, audio.id);
        if (!matching || !audio_event_geometry::audioSame(audio, *matching)) return "audio_frame";
    }
    for (const auto& midi : before.midi) {
        const auto matching = std::find_if(peers.midi.begin(), peers.midi.end(),
            [&](const auto& row) { return row.id == midi.id; });
        if (matching == peers.midi.end() || !normalLeftFramesEqual(*midi.frame, *matching->frame))
            return "midi_frame";
    }
    return nullptr;
}

static bool duplicateEffect(const Graph& before, const Graph& after, const Audio& source,
                            const AudioPayload& clone, uintptr_t newId, const Placement& expected,
                            const VolumeScope& volume, const std::vector<uintptr_t>& added, EffectCheck& diagnostic,
                            const audio_event_geometry::Node* oldNode, const CopyReading& reading, bool peersAlreadyChecked) {
    const auto newNode = reading.node;
    const auto newAudio = reading.frame;
    diagnostic.candidate = newAudio;
    const auto check = [&](bool matched, const char* predicate) {
        if (!matched) diagnostic.predicate = predicate;
        return matched;
    };
    const auto payloadMatches = [&]() {
        if (audio_event_payload::same(clone, newAudio->payload)) return true;
        bool equalStart = sameSeconds(expected.startSeconds, source.context.parentStart);
        // build 46a: or the start of any OTHER event already on the same parent (Cubase re-stacks equal starts)
        for (const auto& other : before.audio)
            if (!equalStart && other.context.parentOwner == source.context.parentOwner && sameSeconds(expected.startSeconds, other.context.parentStart)) equalStart = true;
        if (!equalStart) return false;   // only an equal-start copy
        auto relaxed = clone;
        relaxed.startMode = newAudio->payload.startMode;
        if (!audio_event_payload::same(relaxed, newAudio->payload)) return false;
        diagnostic.startModeSetByHost = true;
        diagnostic.expectedStartMode = clone.startMode;
        diagnostic.observedStartMode = newAudio->payload.startMode;
        return true;
    };
    const auto comparePeers = [&](const Graph& previous, const Graph& peers) {
        if (audio_event_geometry::same(previous, peers)) return true;
        diagnostic.peerField = peerDifference(previous, peers);
        return false;
    };
    return check(oldNode != nullptr, "source_node_present") &&
        check(before.seen.count(newId) == 0, "detached_identity_absent_before") &&
        check(newNode != nullptr, "detached_identity_present_after") &&
        check(newNode->audio, "new_node_is_audio") &&
        check(newNode->vt == oldNode->vt, "new_node_vtable") &&
        check(newNode->parent == oldNode->parent, "new_node_parent") &&
        check(newAudio != nullptr, "new_audio_frame_present") &&
        check(newAudio->context.parentOwner == source.context.parentOwner, "audio_parent_owner") &&
        check(newAudio->context.ownOwner == clone.sourceClip, "audio_source_owner") &&
        check(!wcscmp(newAudio->name, source.name), "audio_name") &&
        check(payloadMatches(), "detached_payload") &&
        (!source.payload.auxiliaryModel ||
         (check(emptyModel(source.payload, volume, volume.source, &diagnostic.modelField),
                "source_volume_model") &&
          check(emptyModel(newAudio->payload, volume, VolumePhase::ProjectBoundClone, &diagnostic.modelField),
                "duplicate_volume_model"))) &&
        check(audio_event_geometry::sourceDomain(*newAudio) == audio_source_unit_domain::Kind::Sample,
              "sample_domain") &&
        check(bitsEqual(newAudio->sampleRate, source.sampleRate), "sample_rate_bits") &&
        check(newAudio->sourceVtable == source.sourceVtable, "source_vtable") &&
        check(bitsEqual(newAudio->context.parentStart, expected.startSeconds), "start_seconds_bits") &&
        check(bitsEqual(newAudio->formalEnd, expected.endSeconds), "end_seconds_bits") &&
        // build 47 (duplicate slowdown): the peer check (a full Graph copy + projection + whole-project compare) does not
        // depend on the copy; it runs once for copy 0, later copies reuse it (they are only reached if it passed).
        (peersAlreadyChecked || additions(before, after, added, comparePeers, &diagnostic.predicate));
}

static void emitEffectDiagnostic(FILE* f, const char* snapshot, const EffectCheck& diagnostic,
                                 uintptr_t detached, const AudioPayload& payload, const Placement& placement) {
    fputs(",\"effect_diagnostics\":{\"snapshot\":", f);
    if (snapshot) jsonString(f, snapshot); else fputs("null", f);
    fputs(",\"failed_predicate\":", f);
    jsonString(f, diagnostic.predicate);
    fprintf(f, ",\"detached_clone_candidate_ref\":\"%llx\"", static_cast<unsigned long long>(detached));
    if (diagnostic.modelField) {
        fputs(",\"volume_model_check\":", f);
        jsonString(f, diagnostic.modelField);
    }
    if (diagnostic.peerField) {
        fputs(",\"peer_graph_check\":", f);
        jsonString(f, diagnostic.peerField);
    }
    if (const auto candidate = diagnostic.candidate) {
        const auto bits = [](double value) {
            uint64_t raw = 0;
            memcpy(&raw, &value, sizeof(raw));
            return static_cast<unsigned long long>(raw);
        };
        fprintf(f, ",\"start_seconds_bits\":[\"%016llx\",\"%016llx\"],"
                   "\"end_seconds_bits\":[\"%016llx\",\"%016llx\"],\"payload_differences\":[",
                bits(placement.startSeconds), bits(candidate->context.parentStart),
                bits(placement.endSeconds), bits(candidate->formalEnd));
        bool first = true;
        reportPayloadDifferences(payload, candidate->payload, [&](const char* field) {
            if (!first) fputc(',', f);
            first = false;
            jsonString(f, field);
        });
        fputc(']', f);
    }
    fputc('}', f);
}

// Deploy 32: report what the copy actually carries (fades, lock/group flags, snap, attributes) next to the source.
static bool sameFadeContent(const audio_event_payload::Fade& a, const audio_event_payload::Fade& b) {
    if (!a.complete || !b.complete) return false;
    if (!a.id || !b.id) return !a.id && !b.id;
    if (a.vt != b.vt || a.raw != b.raw) return false;
    for (int i = 0; i < 2; ++i) {
        if (!a.curve[i] != !b.curve[i]) return false;
        if (!a.curve[i]) continue;
        if (a.linear[i].available || b.linear[i].available) { if (!p0_audio_event_fades::sameLinear(a.linear[i], b.linear[i])) return false; }
        else if (!audio_event_payload::sameShape(a.shape[i], b.shape[i])) return false;
    }
    return true;
}
static void emitFade(FILE* f, const audio_event_payload::Fade& fade) {
    if (!fade.id) { fputs("{\"present\":false}", f); return; }
    fprintf(f, "{\"present\":true,\"object\":\"%llx\",\"raw\":\"%llx\",\"curves\":[%s,%s]}", static_cast<unsigned long long>(fade.id),
            static_cast<unsigned long long>(fade.raw), fade.curve[0] ? "true" : "false", fade.curve[1] ? "true" : "false");
}
static void emitCarried(FILE* f, const char* name, const AudioPayload& source, const AudioPayload& result) {
    fprintf(f, "\"%s\":{\"fade_in\":", name); emitFade(f, result.fades[0]);
    fputs(",\"fade_out\":", f); emitFade(f, result.fades[1]);
    fprintf(f, ",\"fade_in_same_content_as_source\":%s,\"fade_out_same_content_as_source\":%s,\"fade_objects_shared_with_source\":%s,"
               "\"flags\":\"%x\",\"source_flags\":\"%x\",\"lock_or_group_bits\":\"%x\",\"source_lock_or_group_bits\":\"%x\","
               "\"snap_point\":%.17g,\"source_snap_point\":%.17g,\"attributes\":%u,\"source_attributes\":%u}",
            truth(sameFadeContent(source.fades[0], result.fades[0])), truth(sameFadeContent(source.fades[1], result.fades[1])),
            truth((source.fades[0].id && source.fades[0].id == result.fades[0].id) || (source.fades[1].id && source.fades[1].id == result.fades[1].id)),
            result.flags, source.flags, result.flags & lockOrGroupFlags, source.flags & lockOrGroupFlags, result.snap, source.snap,
            static_cast<unsigned>(result.attributeFrame.count), static_cast<unsigned>(source.attributeFrame.count));
}

static bool multiAdd(BridgeUnknown* edit, uintptr_t image, const std::vector<uintptr_t>& clones, uintptr_t owner) {
    if (clones.size() == 1) return singleAdd(edit, image, clones[0], owner);
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0, last = 0;
    int count = 0;
    if (!audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) ||
        !read(primary + 0x28, macro) || !pointer(macro, image + 0x5ee1460) ||
        !pointer(macro + 0x10, image + 0x5ee1568) || !pointer(macro + 0x30, image + 0x5f36738) ||
        !read(macro + 0x40, count) || count != static_cast<int>(clones.size()) || !read(macro + 0x48, node) || !read(macro + 0x50, last)) return false;
    std::unordered_set<uintptr_t> remaining(clones.begin(), clones.end());
    if (remaining.size() != clones.size()) return false;
    uintptr_t at = node, previous = 0;
    for (size_t i = 0; i < clones.size(); ++i) {
        uintptr_t add = 0, clone = 0; uint16_t flags = 0;
        if (!at || !read(at + 8, add) || !pointer(add, image + 0x6002678) || !pointer(add + 0x10, image + 0x6002780) ||
            !read(add + 0x20, flags) || flags != 1 || !read(add + 0x28, clone) || !pointer(add + 0x30, owner)) return false;
        if (!remaining.erase(clone)) return false;
        previous = at;
        if (!read(at, at)) return false;
    }
    return !at && previous == last;
}

static void duplicate(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    const auto fail = [&](const char* error) {
        fprintf(f, "\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"new_event_ref\":null,\"automatic_retry\":false,\"error\":");
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !parse(wire, request) || request.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_source_state_and_destination_seconds_required");
        return;
    }
    if (!liveBroker || GetCurrentThreadId() != bridgeThread || !bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_audio_duplicate_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioStructuralEdits;
    audio_event_geometry::CaptureCacheScope captureReuse(request.event);
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    // CaptureCacheSubmitPause empties both peer caches across the actual host write.
    // Only unrelated frames may be reused within one side of that boundary.
    audio_event_geometry::captureCache.freshCopies.reserve(request.positions.size());
    NativeProjectActivationRuntime runtime;
    const auto host = reinterpret_cast<const unsigned char*>(runtime.image);
    if (!profile(runtime.image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, runtime.image)) {
        fail("exact_native_audio_duplicate_profile_required");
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
        fail("expected_audio_duplicate_project_changed");
        return;
    }
    using Entry = void* (*)(void*);
    using Flag = bool (*)(void*);
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Add = Result (*)(void*, void*, void*);
    using Submit = void (*)(void*, void*, const wchar_t*);
    const char* historyError = nullptr;
    auto history = checkedProjectHistory(project.value, &historyError);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))) {
        fail("idle_native_project_history_required");
        return;
    }
    const auto oldTop = bridge_edit::top<Entry>(history);
    const auto oldRedo = bridge_edit::redo<Entry>(history);
    const auto stable = [&]() {
        return active() && checkedProjectHistory(project.value, &historyError) == history &&
            !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) && bridge_edit::top<Entry>(history) == oldTop &&
            bridge_edit::redo<Entry>(history) == oldRedo && !runtime.pending().any();
    };
    const auto ownHistory = [](BridgeUnknown* p) {
        return std::shared_ptr<BridgeUnknown>(p, [](BridgeUnknown* entry) { if (entry) entry->release(); });
    };
    auto historyPin = ownHistory(nlPinHistory(history, host));
    auto previousPin = ownHistory(oldTop ? partLengthRetainHistoryEntry(oldTop) : nullptr);
    if (!historyPin || (oldTop && !previousPin)) {
        fail("exact_audio_duplicate_history_references_required");
        return;
    }
    auto before = std::make_shared<Graph>();
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!captureGraph(project.value, host, *before) || !stable()) {
        fail(before->error ? before->error : "complete_audio_duplicate_graph_required");
        return;
    }
    const auto source = audio_event_geometry::find(*before, request.event);
    audio_context_probe::Target target;
    p0_audio_event::RemoveCommand sourceRole;
    const p0_audio_event::Request sourceScope{request.pid, request.root, {}};
    if (!source || audio_event_geometry::token(*source) != request.stateToken ||
        !p0_audio_event::resolve(project.value, *before, *source, sourceScope, host, target, sourceRole)) {
        fail("stale_or_unqualified_audio_duplicate_source");
        return;
    }
    // Deploy 32: fades, lock / group flags, snap points and custom attributes are NOT refused any more -- Cubase's own
    // Duplicate copies them; the reply reports what the copy actually carries ("carried"). What remains is what this
    // verifier cannot read: an incomplete payload, a time-stretched (independent-rate) or non-sample-domain source.
    if (!copyablePayload(source->payload) || source->independentRate.owner ||
        audio_event_geometry::sourceDomain(*source) != audio_source_unit_domain::Kind::Sample) {
        fail("source_payload_unreadable_or_time_stretched_or_not_sample_domain");
        return;
    }

    VolumeScope volume;
    if (!sourceModel(*source, runtime.image, scope.activeObject, volume)) {
        emitSourceModelRefusal(f);
        fail("source_audio_duplicate_requires_exact_owned_empty_volume_curve_model");
        return;
    }

    MidiDynamicRef original(normalLeftPrimary(target.event, host));
    using Clone = BridgeUnknown* (*)(void*, int);
    if (!original.value || !pointer(reinterpret_cast<uintptr_t>(original.value), runtime.image + 0x5f968e8) ||
        reinterpret_cast<uintptr_t>(original.value) != sourceRole.event || !stable()) {
        fail("fresh_exact_audio_clone_source_required");
        return;
    }
    const auto oldNode = nodeById(*before, source->id);
    const auto beforeClones = Clock::now();
    struct Copy {
        std::unique_ptr<MidiDynamicRef> clone, generic;
        uintptr_t identity = 0, primary = 0;
        AudioPayload positioned;
        Placement placement;
        CopyReading observed, confirmed;
    };
    std::vector<Copy> copies(request.positions.size());
    std::unordered_map<uintptr_t, size_t> byIdentity;
    byIdentity.reserve(copies.size());
    std::unordered_set<uintptr_t> existingModels;
    if (source->payload.auxiliaryModel) existingModels.reserve(before->audio.size() + copies.size());
    for (const auto& row : before->audio)
        if (row.payload.auxiliaryModel) existingModels.insert(row.payload.auxiliaryModel);
    for (size_t i = 0; i < copies.size(); ++i) {
        auto& c = copies[i];
        c.clone = std::make_unique<MidiDynamicRef>(slot<Clone>(original.value, 25)(original.value, 0));
        c.generic = std::make_unique<MidiDynamicRef>(nullptr);
        auto* clone = c.clone->value;
        if (!clone || clone == original.value ||
            !pointer(reinterpret_cast<uintptr_t>(clone), runtime.image + 0x5f968e8) ||
            clone->query(genericEventID, reinterpret_cast<void**>(&c.generic->value)) != OK || !c.generic->value ||
            reinterpret_cast<uintptr_t>(c.generic->value) != reinterpret_cast<uintptr_t>(clone) + 0x20) {
            fail("typed_detached_audio_clone_unavailable");
            return;
        }
        c.identity = reinterpret_cast<uintptr_t>(c.generic->value);
        c.primary = reinterpret_cast<uintptr_t>(clone);
        if (i == 0) audio_event_geometry::captureCache.fresh[1] = c.identity;  // the copy is read fresh in every capture too
        audio_event_geometry::captureCache.freshCopies.insert(c.identity);
        const auto detached = audio_event_payload::capture(audio_event_geometry::read, nullptr, c.identity, runtime.image);
        if (before->seen.count(c.identity) || !byIdentity.emplace(c.identity, i).second ||
            !claimVolumeModel(existingModels, detached.auxiliaryModel) ||
            !clonePayloadMatches(source->payload, detached, source->payload.nativeStart, volume, VolumePhase::DetachedClone)) {
            fail("detached_clone_did_not_preserve_known_audio_payload");
            return;
        }
        if (!place(clone, c.generic->value, target.parent, *source, request.positions[i], host,
                   volume, c.positioned, c.placement) || c.positioned.auxiliaryModel != detached.auxiliaryModel) {
            fail("detached_clone_time_or_payload_readback_mismatch");
            return;
        }
    }
    const auto beforeQueue = Clock::now();
    MidiDynamicRef edit(nullptr);
    if (!stable() || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer(reinterpret_cast<uintptr_t>(edit.value), runtime.image + 0x61d3c30) ||
        slot<Result (*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host, true)) {
        fail("private_empty_mode_zero_audio_edit_required");
        return;
    }
    std::vector<uintptr_t> primaries, identities;
    primaries.reserve(copies.size());
    identities.reserve(copies.size());
    for (auto& c : copies) {
        if (slot<Add>(edit.value, 5)(edit.value, target.parent, c.clone->value) != OK) {
            // Nothing was submitted: the private aggregate with its queued adds is dropped with `edit`.
            fail("native_audio_clone_add_queue_refused");
            return;
        }
        // The successful Add consumes the factory reference. Keep the separate generic reference.
        c.clone->value = nullptr;
        primaries.push_back(c.primary);
        identities.push_back(c.identity);
    }
    bool queuedSame = multiAdd(edit.value, runtime.image, primaries, sourceRole.owner) &&
        captureGraph(project.value, host, check) && audio_event_geometry::same(*before, check);
    for (auto& c : copies) {
        queuedSame = queuedSame && audio_event_payload::same(c.positioned,
            audio_event_payload::capture(audio_event_geometry::read, nullptr, c.identity, runtime.image)) &&
            (!source->payload.auxiliaryModel || emptyModel(c.positioned, volume, VolumePhase::DetachedClone));
    }
    if (!queuedSame || (source->payload.auxiliaryModel && !emptyModel(source->payload, volume, volume.source)) || !stable()) {
        fail("queued_audio_add_identity_or_full_graph_changed_no_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event duplicate %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Duplicate;
    receipt.root = request.root;
    receipt.target = copies.front().identity;
    receipt.history = reinterpret_cast<uintptr_t>(history);
    receipt.previous = reinterpret_cast<uintptr_t>(oldTop);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = previousPin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    const auto beforeSubmit = Clock::now();
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.value, label); }   // build 54.1: cache off during Submit
    const auto afterSubmit = Clock::now();

    const auto top = active() && checkedProjectHistory(project.value, &historyError) == history &&
        !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) ? bridge_edit::top<Entry>(history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != oldTop && supportedHistoryEntry(top) &&
        partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, label)) {
        receipt.entryPin = ownHistory(partLengthRetainHistoryEntry(top));
    }
    // build 47: the second after-capture is a confirmation read; it is only needed for the volume-model case (the
    // effect check reads it). Without an auxiliary model one after-capture is taken (captures per request: before,
    // queued-unchanged, after = 3; was 4).
    const bool confirm = source->payload.auxiliaryModel != 0;
    const bool complete = captureGraph(project.value, host, *after) && (!confirm || (captureGraph(project.value, host, check) &&
        audio_event_geometry::same(*after, check))) && active() &&
        checkedProjectHistory(project.value, &historyError) == history && !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) &&
        bridge_edit::top<Entry>(history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const auto beforeVerify = Clock::now();
    if (complete) {
        bindReadback(*after, byIdentity, [&](size_t i) -> CopyReading& { return copies[i].observed; });
        if (confirm) bindReadback(check, byIdentity, [&](size_t i) -> CopyReading& { return copies[i].confirmed; });
    }
    // Require the original clone model identity and the project-bound owner observed after stock Add.
    EffectCheck afterCheck, confirmationCheck;
    bool effect = complete;
    size_t failedCopy = 0;   // build 46a: the diagnostic names the copy that failed (build 45 printed copy 0's placement)
    bool hostStartMode = false; uint32_t hostModeExpected = 0, hostModeObserved = 0;
    for (size_t i = 0; effect && i < copies.size(); ++i) {
        failedCopy = i;
        afterCheck = EffectCheck{};
        effect = duplicateEffect(*before, *after, *source, copies[i].positioned, copies[i].identity, copies[i].placement, volume, identities, afterCheck, oldNode, copies[i].observed, i > 0) &&
            (!source->payload.auxiliaryModel ||
             duplicateEffect(*before, check, *source, copies[i].positioned, copies[i].identity, copies[i].placement, volume, identities, confirmationCheck, oldNode, copies[i].confirmed, i > 0));
        if (effect && afterCheck.startModeSetByHost && !hostStartMode) { hostStartMode = true; hostModeExpected = afterCheck.expectedStartMode; hostModeObserved = afterCheck.observedStartMode; }
    }
    const bool ownsEntry = audio_event_geometry::owned(project.value, history, true);
    receipt.verified = effect && ownsEntry;
    const auto settled = audio_event_geometry::settleByContent(effect, ownsEntry, complete, before.get(), complete ? after.get() : nullptr);   // build 46a

    const auto verified = Clock::now();
    const auto ms = [](Clock::time_point first, Clock::time_point last) {
        return std::chrono::duration<double, std::milli>(last - first).count();
    };
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_after\":%s,\"stability_captures\":%d,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"source_event_ref\":\"%llx\","
        "\"requested_seconds\":%.17g,\"owned_entry\":\"%llx\",\"audio_duplicate_request_id\":%llu,"
        "\"new_event_ref\":",
        truth(audio_event_geometry::settledOk(settled)), copies.size(), truth(effect), truth(ownsEntry), truth(complete), confirm ? 2 : 1, truth(audio_event_geometry::settledKeepsReceipt(settled)),
        static_cast<unsigned long long>(source->id), request.positionSeconds,
        static_cast<unsigned long long>(receipt.entry), requestId);
    if (effect) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(copies.front().identity)); else fputs("null", f);
    fputs(",\"new_event_refs\":[", f);
    for (size_t i = 0; i < copies.size(); ++i) {
        if (i) fputc(',', f);
        if (effect) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(copies[i].identity)); else fputs("null", f);
    }
    // Deploy 38 (queued a): per-copy state tokens, so a later transaction item can address copy k directly:
    // edit_audio_event_fades:...:event_ref=${1.new_event_refs.k}:...:token=${1.new_event_state_tokens.k}
    fputs("],\"new_event_state_tokens\":[", f);
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto* a = effect ? copies[i].observed.frame : nullptr;
        if (i) fputc(',', f);
        if (a) fprintf(f, "\"%s\"", audio_event_geometry::token(*a).c_str()); else fputs("null", f);
    }
    fputs("],\"requested_seconds_all\":[", f);
    for (size_t i = 0; i < copies.size(); ++i) fprintf(f, "%s%.17g", i ? "," : "", request.positions[i]);
    fputs("],\"after\":", f);
    audio_event_geometry::LayerGraphScope layerScope(effect ? after.get() : nullptr);
    if (effect) audio_event_geometry::emitAudio(f, *copies.front().observed.frame); else fputs("null", f);
    fputs(",\"carried\":[", f);
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto* a = effect ? copies[i].observed.frame : nullptr;
        if (i) fputc(',', f);
        fputc('{', f);
        emitCarried(f, "copy", source->payload, a ? a->payload : copies[i].positioned);
        fputc('}', f);
    }
    fputs("]", f);
    if (hostStartMode)
        fprintf(f, ",\"same_start_copy\":true,\"start_mode_set_by_host\":{\"payload_offset\":\"0x80\",\"source\":%u,\"copy\":%u},"
                   "\"start_mode_note\":\"a copy lands on the start of the source or of another event on the same track; Cubase re-stacked it: payload +0x80 is the event priority (its layer, higher is in front); all other fields compared exactly\"",
                hostModeExpected, hostModeObserved);
    if (hostStartMode && effect) {   // build 49: the layer the copy landed on (the host adds a copy at MaxPrio+1 = front)
        if (const auto* c = copies.front().observed.frame) {
            const auto L = audio_event_geometry::layerOf(*after, *c);
            fprintf(f, ",\"layer_set_by_host\":{\"copy_priority\":%d,\"expected\":\"copy_on_front_layer\",\"front_among_overlapping\":%s,\"rank_among_overlapping\":%u,\"overlapping\":%u,\"expectation_met\":%s}",
                    L.priority, L.front ? "true" : "false", L.rank, L.overlapping, L.front ? "true" : "false");
        }
    }
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_audio_duplicate_effect_or_history_unverified");
    if (!receipt.verified) {
        const auto& fc = copies[failedCopy < copies.size() ? failedCopy : 0];
        fprintf(f, ",\"failed_copy_index\":%zu", failedCopy);
        if (afterCheck.predicate) {
            emitEffectDiagnostic(f, "post_submit", afterCheck, fc.identity, fc.positioned, fc.placement);
        } else if (confirmationCheck.predicate) {
            emitEffectDiagnostic(f, "post_submit_confirmation", confirmationCheck, fc.identity, fc.positioned, fc.placement);
        } else {
            EffectCheck gate;
            gate.predicate = complete ? "native_history_ownership" : "complete_after";
            emitEffectDiagnostic(f, nullptr, gate, fc.identity, fc.positioned, fc.placement);
        }
    }
    audio_event_geometry::emitSettled(f, settled);
    audio_event_geometry::emitCaptureSteps(f);
    fprintf(f, ",\"duplicate_timing_ms\":{\"prepare\":%.3f,\"clone\":%.3f,\"queue\":%.3f,"
               "\"submit\":%.3f,\"readback\":%.3f,\"verify\":%.3f}",
            ms(started, beforeClones), ms(beforeClones, beforeQueue), ms(beforeQueue, beforeSubmit),
            ms(beforeSubmit, afterSubmit), ms(afterSubmit, beforeVerify), ms(beforeVerify, verified));
    fputc('}', f);
    audio_event_geometry::finishSettled(settled);
}

static void control(FILE* f, const char* wire, const char* operation) {
    audio_geometry_owned_retain::Request request;
    const auto& receipt = audio_event_geometry::receipt;
    const bool parsed = audio_geometry_owned_retain::parse(wire, request)
        || (!strcmp(operation, "inspect") && !receipt.entry && p0_audio_event::inspectUnknown(wire, request));
    if (!parsed || request.pid != GetCurrentProcessId() || p0_audio_event::deletionInFlight ||
        GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Duplicate ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_duplicate_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Duplicate);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Duplicate || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_duplicate_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_duplicate
