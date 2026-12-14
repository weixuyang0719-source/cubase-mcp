#include "bridge-edit-ambient.hpp"
#include "p0_headless_wav_import_core.hpp"
#include "p0_headless_wav_import_file.hpp"
#include "p0_headless_wav_import_pins.hpp"
#include "p0_headless_wav_import_pool.hpp"
#include "ticket3_audio_event.hpp"

namespace p0_headless_wav_import {
using Frame = project_track_tree::Frame;
using Node = project_track_tree::Node;
using Ref = std::shared_ptr<BridgeUnknown>;
using Entry = void*(*)(void*);
using Flag = bool(*)(void*);
using NativeView = project_activation_candidate::Snapshot;

struct Receipt {
    Scope scope;
    uint64_t id = 0;
    uintptr_t track = 0, event = 0, clip = 0;
    Ref project, historyLease, previousLease, entryLease, clipLease;
    void* history = nullptr;
    void* previous = nullptr;
    void* previousRedo = nullptr;
    pool_native::State pool;
    Frame before, after;
    std::wstring destination;
    BY_HANDLE_FILE_INFORMATION identity{};
    neon_riff::Wave wave{};
    wchar_t label[256]{};
    double expectedStart = 0, expectedDuration = 0, expectedRawStart = 0, expectedRawLength = 0;
    double observedStart = 0, observedEnd = 0;
    bool copyCreated = false, poolAttempted = false, poolCreated = false;
    bool poolConfirmed = false, submit = false, verified = false, undoAttempt = false;
};
static Receipt receipt;
static bool busy = false;
static unsigned long long pendingSerial() { return receipt.id; }
static BridgeUnknown* ownerIdentity() { return receipt.project.get(); }
static void cleanup() { if (!busy) receipt = {}; }

static Ref adopt(BridgeUnknown* p) {
    return p ? Ref(p, [](BridgeUnknown* v) { v->release(); }) : Ref{};
}
static const char* tf(bool x) { return x ? "true" : "false"; }

struct Host {
    NativeProjectActivationRuntime runtime;
    NativeView view{};
    const unsigned char* h = reinterpret_cast<const unsigned char*>(runtime.image);
    MidiDynamicRef project{nullptr};
    void* history = nullptr;

    bool active(uintptr_t root) {
        const auto now = runtime.snapshot();
        const auto brokerRoot = runtime.brokerRoot(); // populates brokerAvailable()
        return brokerRoot == root && runtime.brokerAvailable() &&
            nativeActivationSameRegistry(view, now) && now.activeRoot == root && !now.busy && !now.blocked;
    }
    bool otherPending(uint64_t own = 0) {
        const auto pending = runtime.pending();
        if (pending.overflow) return true;
        for (unsigned i = 0; i < pending.count; ++i) {
            if (!own || strcmp(pending.names[i], "headless_wav_import_owned_or_unknown") ||
                pending.receiptIds[i] != own) return true;
        }
        return false;
    }
    bool idle() {
        const char* error = nullptr;
        return history && checkedProjectHistory(project.value, &error) == history && !bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    }
    auto undoTop() const { return bridge_edit::top<Entry>(history); }
    auto redoTop() const { return bridge_edit::redo<Entry>(history); }

    bool init(const Scope& scope) {
        if (!h || !runtime.profile() || !profile_native::qualified(runtime.image) || !audioGeometryBinary(h) ||
            !ticket3_audio_event::profile(h) || !project_path_native::profile(runtime.image) ||
            !p0_audio_event_duplicate::profile(runtime.image) || !audio_history_write_profile::submitBinary(nativeWindowContextRead, runtime.image))
            return false;
        view = runtime.snapshot();
        if (!view.available || view.busy || view.blocked || view.activeRoot != scope.root || !active(scope.root))
            return false;
        project.value = currentProjectOwned();
        if (!project.value || uintptr_t(project.value) != scope.root) return false;
        const char* why = nullptr;
        history = checkedProjectHistory(project.value, &why);
        return history && partLengthHistoryTransitionBinary(history) && idle() && active(scope.root);
    }
    bool poolMatches(const Receipt& r) {
        pool_native::State current;
        return active(r.scope.root) && pool_native::state(runtime.image, view.activeObject, project.value, history, current) &&
            current == r.pool;
    }
};

static const Node* find(const Frame& tree, uintptr_t id) {
    const auto it = std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const Node& n) { return n.id == id; });
    return it == tree.nodes.end() ? nullptr : &*it;
}

static bool editableTrack(uintptr_t host, const ticket3_audio_owner::Target& target) {
    // Honor the original track rejection predicate used by stock Insert
    // at 0x38b0bd3. We refuse this target instead of following its fallback.
    return target.trackPrimary && pointer(target.trackPrimary, host + 0x5fa2448) &&
        !((Flag)(host + 0x1e83d90))((void*)target.trackPrimary);
}

static bool capture(Host& host, Frame& tree) {
    const auto start=std::chrono::steady_clock::now();
    tree = project_track_tree::captureTracksIteratively(host.project.value);
    ++pool_native::currentCost.trees;
    pool_native::currentCost.treeMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    return tree.complete && tree.nodes.size() <= 8192;
}

static bool samePeers(const Frame& source, const Frame& after, uintptr_t addition = 0) {
    if (!source.complete || !after.complete || after.nodes.size() != source.nodes.size() + size_t(addition != 0)) return false;
    std::vector<const Node*> ordered;
    ordered.reserve(after.nodes.size());
    for (const auto& n : after.nodes) if (n.id != addition) ordered.push_back(&n);
    if (ordered.size() != source.nodes.size()) return false;
    // Relative order of all old rows is invariant; only this new
    // Audio row may be inserted into the single bounded observation.
    for (size_t i = 0; i < ordered.size(); ++i) {
        const auto& old = source.nodes[i];
        const auto& n = *ordered[i];
        if (old.id != n.id || old.parent != n.parent || old.vt != n.vt ||
            old.nameKnown != n.nameKnown || old.name != n.name || old.track != n.track ||
            old.iteratorKnown != n.iteratorKnown || !project_track_type::same(old.type, n.type)) return false;
    }
    return true;
}

static bool owned(Host& host, const Receipt& r, bool applied = true) {
    if (!host.active(r.scope.root) || !host.idle() || host.history != r.history || !r.entryLease ||
        !supportedHistoryEntry(r.entryLease.get())) return false;
    auto* e = r.entryLease.get();
    return (applied ? host.undoTop() == e : host.undoTop() == r.previous && host.redoTop() == e) &&
        partLengthHistoryEntryState(e, applied ? 1 : 2) && ownedHistoryLabel(e, r.label, applied ? 1 : 2);
}

static bool originalHistory(Host& host, const Receipt& r) {
    return host.active(r.scope.root) && host.idle() && host.history == r.history &&
        host.undoTop() == r.previous && host.redoTop() == r.previousRedo;
}

static bool observedEvent(Host& host, Receipt& r, const Frame& tree) {
    const auto n = find(tree, r.event);
    if (!n || n->parent != r.track || n->track || !n->type.verified ||
        n->vt != host.runtime.image + 0x5f96c88 || n->path.size() > 512 ||
        !samePeers(r.before, tree, r.event)) return false;
    std::vector<int> path;
    path.reserve(n->path.size());
    for (auto k : n->path) { if (k > INT_MAX) return false; path.push_back((int)k); }
    audio_context_probe::Target item;
    if (!audio_context_probe::resolve(host.project.value, {r.scope.pid, r.scope.root, std::move(path)}, item) ||
        (uintptr_t)item.event != r.event || !audio_context_probe::eventRole(item.event, host.h)) return false;
    ticket3_audio_owner::Target parent;
    if (!ticket3_audio_owner::captureFromFrame(host.project.value, r.scope.root, r.track, host.h, tree, parent)) return false;
    const auto po = probeMidiTimeContext(item.parent, host.h);
    if (po.error || po.owner_id != parent.owner || !audio_context_probe::secondsContext(item.parent, host.h))
        return false;
    const auto payload = audio_event_payload::capture(audio_event_geometry::read, nullptr, r.event, host.runtime.image);
    if (!payload.complete || payload.sourceClip != r.clip || payload.rawOffset != 0 ||
        !audio_event_payload::bitsEqual(payload.nativeStart, r.expectedRawStart) ||
        !audio_event_payload::bitsEqual(payload.rawLength, r.expectedRawLength)) return false;
    using Formal = double(*)(void*,void*);
    const auto actualStart = slot<Formal>(item.event, 20)(item.event, item.parent);
    const auto actualEnd = slot<Formal>(item.event, 24)(item.event, item.parent);
    if (!matchesSeconds(actualStart, r.expectedStart, r.wave.sample_rate) ||
        !matchesSeconds(actualEnd, r.expectedStart + r.expectedDuration, r.wave.sample_rate) ||
        !(actualEnd > actualStart)) return false;
    r.observedStart = actualStart;
    r.observedEnd = actualEnd;
    return true;
}

static void emit(FILE* f, const Receipt* r, const char* error, bool ok, bool undone = false,
        bool released = false, bool unchanged = false, bool includeTiming = true) {
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"effect_verified\":%s,\"pool_attachment_attempted\":%s,"
        "\"timeline_event_undone\":%s,\"receipt_released\":%s,\"file_deleted\":false,"
        "\"headless\":true,\"native_dialog_invoked\":false,\"automatic_retry\":false,\"prior_redo_present\":%s,",
        tf(ok), tf(r && r->submit), tf(ok && r && r->verified), tf(r && r->poolAttempted),
        tf(undone), tf(released), tf(r && r->previousRedo));
    if(includeTiming){
        const auto& cost=pool_native::currentCost;
        LARGE_INTEGER hz{}; QueryPerformanceFrequency(&hz);
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-cost.start).count();
        fprintf(f,"\"import_timing\":{\"until_reply_ms\":%.3f,\"tree_scans\":%u,\"tree_ms\":%.3f,"
            "\"pool_scans\":%u,\"pool_ms\":%.3f,\"virtual_queries\":%llu,\"virtual_query_hits\":%llu,\"virtual_query_ms\":%.3f},",
            elapsed,cost.trees,cost.treeMs,cost.pools,cost.poolMs,
            nativeVirtualQueryCount-cost.queries,nativeVirtualQueryHits-cost.hits,
            hz.QuadPart ? double(nativeVirtualQueryTicks-cost.ticks)*1000.0/double(hz.QuadPart) : 0.);
    }
    fputs("\"pool_clip_state\":", f);
    jsonString(f, r && r->poolConfirmed ? (r->poolCreated ? "created" : "reused") : nullptr);
    fputs(",\"dest_audio_path\":", f);
    emitRenameWideJson(f, r && !r->destination.empty() ? r->destination.c_str() : nullptr);
    fputs(",\"sample_rate\":", f);
    if (r && r->poolConfirmed) fprintf(f, "%u,\"bit_depth\":%u,\"source_channels\":%u",
        r->wave.sample_rate, unsigned(r->wave.bits), unsigned(r->wave.channels));
    else fputs("null,\"bit_depth\":null,\"source_channels\":null", f);
    fputs(",\"event_ref\":", f);
    if (r && r->verified && r->event) {
        fprintf(f, "\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g",
            (unsigned long long)r->event, r->observedStart, r->observedEnd);
    } else fputs("null,\"start_seconds\":null,\"end_seconds\":null", f);
    fputs(",\"receipt_id\":", f);
    if (r && r->id) fprintf(f, "%llu", (unsigned long long)r->id); else fputs("null", f);
    fprintf(f, ",\"project_audio_copy_created\":%s,\"native_history_owned\":%s,\"pool_clip_retained\":%s,"
        "\"recovery_kind\":", tf(r && r->copyCreated), tf(r && r->entryLease),
        tf(ok && r && r->poolConfirmed));
    jsonString(f, r && r->verified ? "native_event_undo_pool_clip_retained" :
        unchanged ? "no_timeline_event_preserved_observed_pool_state" : r ? "effect_unknown_no_automatic_undo" : nullptr);
    fputs(",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void import(FILE* f, uint64_t id, const char* wire) {
    Request op;
    auto fail = [&](const char* why) { emit(f, receipt.id == id && id ? &receipt : nullptr, why, false); };
    if (!id || !wire || !parse(wire, op) || op.pid != GetCurrentProcessId() ||
        op.position > 1000000.0) {
        emit(f, nullptr, "explicit_native_WAV_PID_root_Audio_track_seconds_and_three_boolean_policies_required", false);
        return;
    }
    if (receipt.id) { emit(f, nullptr, "settle_existing_WAV_import_receipt_first", false); return; }
    if (op.rate || op.depth) { fail("headless_WAV_sample_conversion_not_supported"); return; }
    std::wstring sourcePath;
    const auto pathWire = "source_path_utf8_hex=" + op.sourceHex;
    if (!p0_ticket0_wav::sourcePath(pathWire.c_str(), sourcePath)) {
        fail("literal_local_absolute_WAV_source_required"); return;
    }
    Input source;
    if (!source.open(sourcePath)) { fail("complete_nonreparse_local_RIFF_PCM16_or_PCM24_WAV_required"); return; }
    if (source.wave.channels > 2) { fail("mono_or_stereo_PCM_source_required_for_this_profile"); return; }
    Host host;
    if (!host.init(op) || host.otherPending()) { fail("qualified_idle_active_project_history_required"); return; }
    Receipt plan;
    plan.scope = op;
    plan.id = id;
    plan.track = op.track;
    plan.history = host.history;
    plan.previous = host.undoTop();
    plan.previousRedo = host.redoTop();
    // Deploy 32: an import is an edit; like any hand edit it prunes Cubase's redo. No refusal --
    // the reply reports prior_redo_present so the caller can say the redo was replaced.
    plan.project = audio_event_geometry::pin(host.project.value);
    plan.historyLease = adopt(nlPinHistory(host.history, host.h));
    plan.previousLease = adopt(plan.previous ? partLengthRetainHistoryEntry(plan.previous) : nullptr);
    if (!plan.historyLease || (plan.previous && !plan.previousLease) ||
        !pool_native::state(host.runtime.image, host.view.activeObject, host.project.value, host.history, plan.pool)) {
        fail("qualified_project_Pool_and_unity_pull_project_setup_required"); return;
    }
    if (source.wave.sample_rate != plan.pool.rate) {
        fail("WAV_sample_rate_differs_from_active_project_and_conversion_not_supported"); return;
    }
    ticket3_audio_owner::Target target;
    if (!capture(host, plan.before) ||
        !ticket3_audio_owner::captureFromFrame(host.project.value, op.root, op.track, host.h, plan.before, target)) {
        fail("literal_existing_Audio_track_reference_required_no_fallback"); return;
    }
    if (!editableTrack(host.runtime.image, target)) {
        fail("native_Audio_track_currently_not_editable_no_fallback"); return;
    }
    const auto fresh = [&]() {
        ticket3_audio_owner::Target freshTarget;
        Frame check;
        return capture(host, check) && samePeers(plan.before, check) &&
            ticket3_audio_owner::captureFromFrame(host.project.value, op.root, op.track, host.h, check, freshTarget) &&
            target.sameIdentity(freshTarget) && editableTrack(host.runtime.image, freshTarget) &&
            host.poolMatches(plan) && originalHistory(host, plan) && source.stable();
    };
    if (!fresh() || host.otherPending()) { fail("active_Audio_target_or_project_changed_before_import"); return; }
    std::unique_ptr<Input> copied;
    const Input* media = &source;
    const char* error = nullptr;
    if (op.copy) {
        std::wstring folder;
        if (!pool_native::audioFolder(host.runtime.image, plan.pool, folder)) {
            fail("native_project_Audio_destination_unavailable"); return;
        }
        receipt = plan;
        copied = copyAudio(source, folder, id, receipt.copyCreated, receipt.destination, error);
        if (!copied) {
            if (!receipt.copyCreated) receipt = {};
            fail(error ? error : "qualified_project_Audio_copy_failed"); return;
        }
        plan.copyCreated = receipt.copyCreated;
        if (!plan.copyCreated) receipt = {};
        media = copied.get();
    }
    plan.destination = media->path;
    plan.identity = media->identity;
    plan.wave = media->wave;
    plan.expectedStart = op.position;
    plan.expectedDuration = double(media->wave.frames) / double(media->wave.sample_rate);
    swprintf_s(plan.label, L"Codex WAV import %lu %llu", GetCurrentProcessId(), (unsigned long long)id);
    auto failBeforePool = [&](const char* why) {
        if (plan.copyCreated) receipt = plan;
        fail(why);
    };
    if (!fresh() || !media->stable() || host.otherPending(receipt.id)) {
        failBeforePool("target_or_source_changed_before_Pool_preflight"); return;
    }
    pool_native::Match match;
    if (!pool_native::find(host.runtime.image, plan.pool, *media, match)) {
        failBeforePool("complete_unambiguous_project_Pool_Audio_census_required"); return;
    }
    p0_wav_import_detached::PreparedClip detached;
    if (match.clip) {
        plan.clip = match.clip;
        plan.clipLease = audio_event_geometry::pin(reinterpret_cast<BridgeUnknown*>(match.clip));
    } else {
        detached = p0_wav_import_detached::prepare(host.h, plan.destination, error);
        if (!detached.clip || detached.header.frames != media->wave.frames ||
            detached.header.sampleRate != media->wave.sample_rate) {
            failBeforePool(error ? error : "exact_detached_PCM_clip_readback_required"); return;
        }
        plan.clip = reinterpret_cast<uintptr_t>(detached.clip.get());
        plan.clipLease = audio_event_geometry::pin(detached.clip.get());
    }
    auto unchangedPoolChoice = [&] {
        pool_native::Match rechecked;
        return pool_native::find(host.runtime.image, plan.pool, *media, rechecked) &&
            rechecked.clip == match.clip && rechecked.entry == match.entry;
    };
    if (!fresh() || host.otherPending(receipt.id) || !media->stable() || !unchangedPoolChoice()) {
        failBeforePool("target_or_Pool_changed_after_detached_clip_preflight"); return;
    }
    // Set a pending receipt before the first native mutation. A failed
    // independent readback never permits implicit retry of that mutation.
    receipt = plan;
    if (match.clip) {
        if (!pool_native::joined(host.runtime.image, plan.pool, *media, plan.clip)) {
            fail("existing_Pool_clip_path_or_identity_not_joined"); return;
        }
    } else {
        receipt.poolAttempted = true;
        if (!pool_native::attach(host.runtime.image, plan.pool, *media, plan.clip)) {
            fail("native_Pool_attachment_or_independent_readback_unverified_no_timeline_submit"); return;
        }
        receipt.poolCreated = true;
    }
    receipt.poolConfirmed = true;

    ticket3_audio_event::Event staged;
    if (!fresh() || host.otherPending(id) ||
        !ticket3_audio_event::make(host.h, target, plan.clipLease.get(), op.position,
            (long long)media->wave.frames, media->wave.sample_rate, staged)) {
        fail("native_audio_event_or_absolute_seconds_unverified_no_timeline_submit"); return;
    }
    receipt.event = reinterpret_cast<uintptr_t>(staged.generic.get());
    receipt.expectedRawStart = staged.rawStart;
    receipt.expectedRawLength = staged.rawLength;
    MidiDynamicRef eventPrimary(normalLeftPrimary(staged.generic.get(), host.h));
    MidiDynamicRef edit(nullptr);
    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Add = Result(*)(void*, void*, void*);
    using Submit = void(*)(void*, void*, const wchar_t*);
    if (reinterpret_cast<uintptr_t>(eventPrimary.value) != staged.primary || !fresh() ||
        slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer((uintptr_t)edit.value, host.runtime.image + 0x61d3c30) ||
        slot<Result(*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host.h, true)) {
        fail("private_empty_mode_zero_native_audio_edit_required"); return;
    }
    if (slot<Add>(edit.value, 5)(edit.value, target.context.get(), eventPrimary.value) != OK) {
        fail("native_explicit_Audio_track_Add_queue_refused"); return;
    }
    eventPrimary.value = nullptr; // stock Add owns the caller's factory reference on success.
    if (!p0_audio_event_duplicate::singleAdd(edit.value, host.runtime.image, staged.primary, target.owner) ||
        !fresh() || host.otherPending(id) || !pool_native::joined(host.runtime.image, plan.pool, *media, plan.clip) ||
        !host.poolMatches(plan) || !originalHistory(host, plan)) {
        fail("queued_event_project_Pool_or_owner_changed_no_timeline_submit"); return;
    }
    receipt.submit = true;
    bridge_edit::submit(edit.value, host.project.value, receipt.label);
    if (host.active(op.root) && host.idle()) {
        const auto top = host.undoTop();
        if (top && top != plan.previous && supportedHistoryEntry(top) &&
            partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, receipt.label)) {
            receipt.entryLease = adopt(partLengthRetainHistoryEntry(top));
        }
    }
    Frame after, independent;
    if (owned(host, receipt) && capture(host, after) && observedEvent(host, receipt, after) &&
        capture(host, independent) && samePeers(after, independent) &&
        observedEvent(host, receipt, independent) && pool_native::joined(host.runtime.image, plan.pool, *media, plan.clip) &&
        host.poolMatches(receipt) && owned(host, receipt)) {
        receipt.after = std::move(after);
        receipt.verified = true;
    }
    emit(f, &receipt, receipt.verified ? nullptr : "submitted_WAV_import_event_or_native_history_unverified", receipt.verified);
}

static void control(FILE* f, const char* wire, Action action) {
    Control op;
    if (!wire || !parse(wire, op) || op.pid != GetCurrentProcessId() ||
        op.root != receipt.scope.root || op.receipt != receipt.id) {
        emit(f, nullptr, "exact_WAV_receipt_PID_root_and_receipt_id_required", false); return;
    }
    Host host;
    if (!host.init(op) || host.history != receipt.history || host.project.value != receipt.project.get() ||
        host.otherPending(op.receipt) || !host.poolMatches(receipt)) {
        emit(f, &receipt, "WAV_receipt_not_in_its_original_project_or_history_changed", false); return;
    }
    Input source;
    const bool sourceAvailable = !receipt.destination.empty() && source.open(receipt.destination) &&
        sameFile(source.identity, receipt.identity);
    const bool poolVerified = sourceAvailable && receipt.clip &&
        pool_native::joined(host.runtime.image, receipt.pool, source, receipt.clip) && host.poolMatches(receipt);
    auto observed = [&] (Frame& now) {
        return poolVerified && owned(host, receipt) && capture(host, now) && observedEvent(host, receipt, now) &&
            host.poolMatches(receipt) && owned(host, receipt);
    };
    Frame current;
    if (action == Action::Reconcile) {
        if (receipt.undoAttempt && poolVerified && owned(host, receipt, false) &&
            capture(host, current) && samePeers(receipt.before, current) && !find(current, receipt.event) &&
            host.poolMatches(receipt) && owned(host, receipt, false)) {
            emit(f, &receipt, nullptr, true, true, true);
            receipt = {};
            return;
        }
        if (receipt.submit && !receipt.entryLease && host.active(op.root) && host.idle()) {
            auto top = host.undoTop();
            if (top && top != receipt.previous && supportedHistoryEntry(top) &&
                partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, receipt.label))
                receipt.entryLease = adopt(partLengthRetainHistoryEntry(top));
        }
        if (!receipt.undoAttempt && observed(current)) {
            receipt.poolConfirmed = true;
            if (receipt.poolAttempted) receipt.poolCreated = true;
            receipt.verified = true;
            receipt.after = std::move(current);
            emit(f, &receipt, nullptr, true);
            return;
        }
        if (!receipt.undoAttempt && originalHistory(host, receipt) && capture(host, current) &&
            samePeers(receipt.before, current) && originalHistory(host, receipt)) {
            pool_native::Match leftover;
            const bool knownPool = !receipt.poolAttempted ||
                (sourceAvailable && pool_native::find(host.runtime.image, receipt.pool, source, leftover) &&
                    (!leftover.clip || leftover.clip == receipt.clip));
            if (knownPool && host.poolMatches(receipt)) {
                receipt.poolConfirmed = receipt.poolConfirmed || bool(leftover.clip);
                receipt.poolCreated = receipt.poolCreated || (receipt.poolAttempted && bool(leftover.clip));
                emit(f, &receipt, nullptr, true, false, true, true);
                receipt = {};
                return;
            }
        }
        emit(f, &receipt, "WAV_import_effect_not_reconciled_no_native_retry", false);
        return;
    }
    if (!receipt.verified || receipt.undoAttempt || !observed(current) || !samePeers(receipt.after, current)) {
        emit(f, &receipt, "owned_WAV_history_current_event_and_exact_Pool_readback_required", false);
        return;
    }
    if (action == Action::Retain) {
        emit(f, &receipt, nullptr, true, false, true);
        receipt = {};
        return;
    }
    receipt.undoAttempt = true;
    const bool native = bridge_edit::step<Flag>(host.history,5);
    Frame after;
    const bool restored = native && owned(host, receipt, false) &&
        capture(host, after) && samePeers(receipt.before, after) &&
        !find(after, receipt.event) && pool_native::joined(host.runtime.image, receipt.pool, source, receipt.clip) &&
        host.poolMatches(receipt) && owned(host, receipt, false);
    emit(f, &receipt, restored ? nullptr : "native_WAV_undo_event_or_retained_Pool_clip_unverified", restored, restored, restored);
    if (restored) receipt = {};
}

static void run(FILE* f, uint64_t id, const char* wire, Action action) try {
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || busy) {
        emit(f, nullptr, "owning_native_project_thread_required", false, false, false, false, false); return;
    }
    struct Execution { Execution() { busy = true; } ~Execution() { busy = false; } } execution;
    auto& cost=pool_native::currentCost;
    cost={};
    cost.queries=nativeVirtualQueryCount; cost.hits=nativeVirtualQueryHits; cost.ticks=nativeVirtualQueryTicks;
    cost.start=std::chrono::steady_clock::now();
    if (action == Action::Import) import(f, id, wire);
    else control(f, wire, action);
} catch (const std::bad_alloc&) {
    emit(f, action == Action::Import && receipt.id == id && id ? &receipt : nullptr,
        "WAV_import_or_readback_allocation_failed", false);
} catch (const std::length_error&) {
    emit(f, action == Action::Import && receipt.id == id && id ? &receipt : nullptr,
        "WAV_import_or_readback_size_not_representable", false);
}
}

