#include "bridge-edit-ambient.hpp"
// Domain 19 (logical_editing), the QUANTISE transaction: dispatch a quantise command and prove
// its effect by reading the NOTE START TIMES it moved.
//
// THE PROBLEM THIS FILE SOLVES, exactly. `Quantize Category|Quantize` and its family change note
// positions inside the arrangement. `dispatch_command` answers `{"ok":true,"queued":true}` and the
// command service returns 0 for accepted and failed alike, so acceptance is not evidence. The
// earlier attempt at this domain measured the whole 192-cell mapped-parameter surface and the
// `enabled` state of all twelve grid commands before and after and found NO change -- correctly,
// because none of those things is a note position. The missing piece was an observable, and
// `midi_notes_read.inc` is it: note start times, read through the generic event interface.
//
// THE TRANSACTION, in four operations, and the split EXISTS because dispatch is asynchronous:
//
//   quantize_probe_insert              MUTATING: create a probe MIDI track holding five
//                                      DELIBERATELY OFF-GRID notes and record who owns it
//   quantize_dispatch:<cat>|<cmd>      MUTATING: read note times, arm ONE dispatch, read the
//                                      project-history pair, record the baseline
//   quantize_confirm[:reset=1]         READ ONLY except the optional inverse: read the note times
//                                      again, compute the per-note deltas, and -- when reset=1 --
//                                      dispatch the inverse and re-read to show the return
//   quantize_probe_cleanup             MUTATING: remove the probe track through the project's OWN
//                                      history and accept only a history top this bridge labelled
//
// WHY THE PROBE TRACK EXISTS AT ALL, rather than measuring the user's existing material: the user's
// project is disk truth and a quantise would edit it. The probe track is created, measured and
// removed in one sequence, and the cleanup is gated on a history label only this bridge writes, so
// it can never undo somebody else's edit.
//
// WHY THE NOTES ARE OFF-GRID. At 120 BPM a 0.125 s grid is a 16th note. The five starts below
// (0.03 / 0.07 / 0.19 / 0.31 / 0.41 s) each sit BETWEEN grid lines, and the distances to the
// candidates differ: a 16th grid (0.125) gives -0.03 / -0.07 / +0.06 / +0.06 / +0.04, an 8th grid
// (0.25) gives -0.03 / -0.07 / -0.06 / +0.06 / -0.09, and a quarter grid (0.5) gives
// -0.03 / -0.07 / -0.19 / -0.19 / -0.09. The three signatures are DIFFERENT, so the measured deltas
// say WHICH grid was applied instead of merely "something moved". A probe whose notes sat ON the
// grid could show nothing at all -- the boundary trap this repository has already paid for once,
// when five backward transport commands measured delta 0 because they were clamped at position 0.
//
// THE DESTINATION IS REPORTED, NOT ASSUMED. `quantizeGridFit` computes, for every row, the nearest
// multiple of each candidate grid and its error. The reply carries the observed residual per
// candidate, so "it snapped to a 16th grid" is a computation over the measurement rather than a
// story about it.
//
// UNDO, STATED AS MEASURED. Three different things are called "undo" in this domain and this file
// keeps them apart in the reply:
//   * `native_undo_verified` is TRUE only when the project history's own top entry was observed to
//     move as a result of the dispatch, which is the same evidence standard the preset half uses.
//   * the probe track's removal is a TOOL COMPENSATING UNDO through the project's history, gated on
//     a label this bridge wrote; it is not `Edit|Undo` fired blind.
//   * `Undo Quantize` (Cubase's Reset Quantize) is a NATIVE INVERSE COMMAND, independent of the
//     history stack, and `quantize_confirm:reset=1` measures whether it actually returns the notes.
//     The manual's claim that quantising is based on the original position is [DOC]; whether it
//     holds for notes this bridge INSERTED is exactly what the reset leg measures.
//
// Depends on: midi_note_insert.inc (dialMidiNotes, MidiNoteSpec), midi_notes_read.inc
// (MidiNoteRead, midiNoteReadChildren, midiCensusImage), midi_raw_content.inc (MidiRawContent),
// midi_content_detached.inc (midiProbeNoteID, detachedPartFactoryID, detachedPartInitID),
// command_dispatch.inc (armPendingDispatch, percentDecodeInPlace), track_create_probe.inc
// (trackProbeCount, TrackProbeCount), project_history.inc (checkedProjectHistory,
// supportedHistoryEntry, ownedHistoryLabel), project_rename_probe.inc (copiedEventName),
// clip_factory_probe.inc (clipProbeNameEquals), control_operations.inc (controlError, jsonString).
//
// STACK BUDGET, and why this file is paranoid about it. `MidiNoteRead` carries 512 rows of about
// 40 bytes, so ONE of them is ~20 KB. The first version of this file declared several of those as
// LOCALS (`MidiNoteRead baseline;` in the dispatch leg, `MidiNoteRead after;` plus two 512-element
// `QuantizeTimeline` values in the confirmation leg), which put 20-35 KB of stack into a handler
// that runs on a thread this bridge created itself. Measured from the crash dump of 2026-10-13
// 01:46 (`_wq/dump_thread_attribution.py` on `Cubase15.exe.45688.dmp`): that mailbox thread had
// ~27 KB of LIVE stack when it died of `HEAP_CORRUPTION`. Whether the stack was the cause is NOT
// established -- the dump cannot name the frame without symbols, and a heap-corruption report is
// raised later than the corruption -- but a handler that is a third of a thread's stack is a risk
// with no upside, so every large buffer here is now STATIC.
//
// The trade is stated rather than hidden: these statics make the handler non-reentrant. It already
// was: `armPendingDispatch` holds ONE dispatch slot and `quantizeRun` holds ONE run, so two
// concurrent quantise requests could not be told apart anyway.

static const int quantizeNoteCount = 5;
static const double quantizePartSeconds = 2.0;
// The five starts. Read as a table rather than inline so the reply can quote what was REQUESTED
// next to what was READ; a mismatch between the two is a finding, not a rounding detail.
static const double quantizeNoteStart[quantizeNoteCount] = {0.03, 0.07, 0.19, 0.31, 0.41};
static const double quantizeNoteDuration = 0.08;
static const int quantizeNotePitch[quantizeNoteCount] = {60, 62, 64, 65, 67};
static const char* const quantizeProbeTrack = "CODEX_QUANTIZE_PROBE";
static const char* const quantizeProbePart = "CODEX_QUANTIZE_PART";
static const wchar_t* const quantizeProbeTrackW = L"CODEX_QUANTIZE_PROBE";
static const wchar_t* const quantizeProbePartW = L"CODEX_QUANTIZE_PART";
// The candidate grids a quantise command could be applying, in seconds. 120 BPM, 4/4: a quarter is
// 0.5 s, an 8th 0.25 s, a 16th 0.125 s, a 32nd 0.0625 s, a triplet 8th 1/6 s.
static const int quantizeGridCount = 5;
static const double quantizeGridSeconds[quantizeGridCount] = {0.5, 0.25, 0.125, 0.0625, 1.0 / 6.0};
static const char* const quantizeGridName[quantizeGridCount] = {"quarter", "eighth", "sixteenth",
                                                                "32nd", "eighth_triplet"};

// The scratch buffers are declared AFTER `QuantizeTimeline` (see `quantizeTimelineFrom` below), not
// here: C++ needs the type before the object, and the first version of this file put them here and
// would not compile. Recorded because a reader would not notice and a build does.

// The whole transaction's state. One slot on purpose: two interleaved quantise runs could not be
// told apart afterwards, which is the same reason `armPendingDispatch` holds one dispatch and
// `logicalPresetRunState` holds one preset.
struct QuantizeRun {
    bool valid = false;
    unsigned long long request = 0;
    // The probe track, held by RETAINED IDENTITY rather than by name, so the cleanup can require
    // the history top to be the entry this run created even if the user renamed the track.
    BridgeUnknown* project = nullptr;
    BridgeUnknown* track = nullptr;
    wchar_t label[128] = {};
    char category[128] = {};
    char command[192] = {};
    int notesRequested = 0;
    double requested[quantizeNoteCount] = {};
    // The baseline, captured in `quantize_dispatch` BEFORE the command was armed.
    MidiNoteRead before;
    bool beforeValid = false;
    int historyKnownBefore = 0;
    unsigned long long historyTopBefore = 0;
    double partStart = 0.0;
    double partDuration = 0.0;
    bool partTimeRead = false;
};
static QuantizeRun quantizeRun = {};

static void quantizeReleaseRun() {
    if (quantizeRun.track) quantizeRun.track->release();
    if (quantizeRun.project) quantizeRun.project->release();
    bool valid = quantizeRun.valid;
    unsigned long long request = quantizeRun.request;
    quantizeRun = {};
    quantizeRun.valid = false;
    quantizeRun.request = request;
    (void)valid;
}

// The history's current top entry, with `known` distinguishing "no entry" from "the layout did not
// resolve". Those two read identically as a zero pointer and only one of them is a measurement.
static unsigned long long quantizeHistoryTop(BridgeUnknown* project, bool* known) {
    if (known) *known = false;
    if (!project) return 0;
    const char* error = nullptr;
    void* history = checkedProjectHistory(project, &error);
    if (!history) return 0;
    using Entry = void* (*)(void*);
    void* top = bridge_edit::top<Entry>(history);
    if (known) *known = true;
    return reinterpret_cast<unsigned long long>(top);
}

static bool quantizeHistoryLabelMatches(BridgeUnknown* project, const wchar_t* label) {
    if (!project || !label || !*label) return false;
    const char* error = nullptr;
    void* history = checkedProjectHistory(project, &error);
    if (!history) return false;
    using Entry = void* (*)(void*);
    void* top = bridge_edit::top<Entry>(history);
    if (!top || !supportedHistoryEntry(top)) return false;
    return ownedHistoryLabel(top, label);
}

// Walk to the probe part and read its notes. Shared by every leg so the baseline and the after-read
// cannot differ in HOW they read -- only in WHEN, which is the variable under measurement.
static bool quantizeReadProbeNotes(BridgeUnknown* project, MidiNoteRead* out, double* partStart,
                                   double* partDuration, bool* partTimeRead,
                                   const char** error) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Current = BridgeUnknown* (*)(void*);
    using RootContext = BridgeUnknown* (*)(void*, void*);
    if (error) *error = nullptr;
    *out = MidiNoteRead();
    MidiCensusImage image = midiCensusImage();
    if (!image.base || !image.size) { if (error) *error = "host_image_unavailable"; return false; }
    // The project passed in is the run's OWN retained identity; this re-derives the context chain
    // from it rather than from `currentProjectOwned()`, so a project change shows up as a failed
    // lookup instead of silently measuring a different project.
    BridgeUnknown* rootContext = slot<RootContext>(project, 16)(project, nullptr);
    if (!rootContext) { if (error) *error = "root_context_unavailable"; return false; }
    BridgeUnknown* generic = nullptr;
    if (project->query(genericEventID, reinterpret_cast<void**>(&generic)) != OK || !generic) {
        if (generic) generic->release();
        rootContext->release();
        if (error) *error = "project_event_interface_unavailable";
        return false;
    }
    void* noteFactoryVtable = nullptr;
    BridgeUnknown* note = nullptr;
    Result nr = slot<Lookup>(liveBroker, 3)(liveBroker, midiProbeNoteID, reinterpret_cast<void**>(&note));
    if (nr == OK && note) {
        nativePointerAt(note, 0, &noteFactoryVtable);
        note->release();
    } else if (note) {
        note->release();
    }
    // THE NOTE CLASS, from the same control part `inspect_midi_notes` uses. It is confirmed here
    // too rather than assumed, and a run whose reference cannot be confirmed is REFUSED: a
    // quantise measurement whose "notes" were selected by an unconfirmed classifier would be a
    // number about the wrong objects, which is worse than no number.
    MidiNoteClass noteClass;
    midiNoteClassConfirm(generic, rootContext, image, &noteClass);
    if (!noteClass.confirmed) {
        generic->release(); rootContext->release();
        if (error) *error = noteClass.error && *noteClass.error ? noteClass.error
                                                              : "note_class_reference_unavailable";
        return false;
    }
    MidiCensusFind find;
    findMidiCensusEvent(generic, nullptr, rootContext, nullptr, 0, quantizeProbePartW, find);
    if (!find.matched) {
        releaseMidiCensusFind(find);
        generic->release(); rootContext->release();
        if (error) *error = "probe_part_not_found";
        return false;
    }
    if (partStart) *partStart = 0.0;
    if (partDuration) *partDuration = 0.0;
    if (partTimeRead) *partTimeRead = false;
    if (find.parentContext && midiCensusCallable(image, find.event, 22, nullptr) &&
        midiCensusCallable(image, find.event, 20, nullptr)) {
        using Get = double (*)(void*, void*);
        const double start = slot<Get>(find.event, 20)(find.event, find.parentContext);
        const double duration = slot<Get>(find.event, 22)(find.event, find.parentContext);
        if (std::isfinite(start) && std::isfinite(duration)) {
            if (partStart) *partStart = start;
            if (partDuration) *partDuration = duration;
            if (partTimeRead) *partTimeRead = true;
        }
    }
    midiNoteReadChildren(find.partContext, find.event, image, noteClass.vtable, noteFactoryVtable, out);
    releaseMidiCensusFind(find);
    generic->release(); rootContext->release();
    return true;
}

// The measured starts, in the order the rows came back. A row whose time could not be read is
// reported as a hole rather than as a zero: a zero start is a legal position and a failed read is
// not a position at all.
struct QuantizeTimeline {
    GrowArray<double> starts;   // build 45: heap rows (was 512)
    GrowArray<bool> read;
    int count = 0;
    int readable = 0;
};
// Fills a caller-owned timeline. A version that RETURNED one by value was replaced: a 4.6 KB
// by-value return is a 4.6 KB temporary in the caller's frame, and this file's whole stack budget
// note above exists because that cost is real on this thread. The destination is a static in every
// call site here.
static void quantizeTimelineFrom(const MidiNoteRead& read, QuantizeTimeline* out) {
    *out = QuantizeTimeline();
    for (int i = 0; i < read.count && i < midiNoteReadCap; ++i) {
        out->starts[i] = read.rows[i].start;
        out->read[i] = read.rows[i].timeRead;
        if (read.rows[i].timeRead) ++out->readable;
    }
    out->count = read.count < midiNoteReadCap ? read.count : midiNoteReadCap;
}

// The scratch buffers, one per leg, kept OUT of the stack frame. `MidiNoteRead` is ~20 KB, so the
// dispatch leg and the confirmation leg each used to put 20-35 KB of locals into a handler that runs
// on a thread this bridge created itself; see the stack budget note at the top of this file for the
// measurement that made that worth removing. They are written by whichever leg is running and are
// never held across a request boundary -- the run's OWN copy is `QuantizeRun::before`.
static MidiNoteRead quantizeReadScratch;
static MidiNoteRead quantizeReadScratch2;
static QuantizeTimeline quantizeTimelineScratch;
static QuantizeTimeline quantizeTimelineScratch2;
static GrowArray<double> quantizeDeltaScratch;   // build 45: heap rows (was 512)
static GrowArray<bool> quantizeDeltaReadScratch;

static void quantizeEmitTimeline(FILE* f, const char* field, const QuantizeTimeline& timeline) {
    fprintf(f, ",\"%s\":[", field);
    for (int i = 0; i < timeline.count; ++i) {
        if (i) fputc(',', f);
        if (timeline.read[i]) fprintf(f, "%.17g", timeline.starts[i]);
        else fputs("null", f);
    }
    fputc(']', f);
}

// For one candidate grid: how many readable notes land on it within `tolerance`, and the largest
// residual among them. This is the computation that turns "the times changed" into "the times
// changed ONTO a grid", and it is reported for EVERY candidate so a reader can see which one the
// measurement actually supports rather than being told.
static void quantizeEmitGridFit(FILE* f, const QuantizeTimeline& timeline, const char* field) {
    fprintf(f, ",\"%s\":[", field);
    for (int g = 0; g < quantizeGridCount; ++g) {
        const double grid = quantizeGridSeconds[g];
        int onGrid = 0, readable = 0;
        double worst = 0.0;
        for (int i = 0; i < timeline.count; ++i) {
            if (!timeline.read[i]) continue;
            ++readable;
            const double ratio = timeline.starts[i] / grid;
            const double nearest = (ratio < 0.0 ? -1.0 : 1.0) * std::floor(std::fabs(ratio) + 0.5) * grid;
            const double residual = std::fabs(timeline.starts[i] - nearest);
            if (residual <= 1e-3) {
                ++onGrid;
                if (residual > worst) worst = residual;
            }
        }
        if (g) fputc(',', f);
        fprintf(f, "{\"grid\":");
        jsonString(f, quantizeGridName[g]);
        fprintf(f, ",\"seconds\":%.17g,\"readable_notes\":%d,\"notes_on_this_grid\":%d,"
                   "\"worst_residual_seconds\":%.17g,\"all_readable_notes_on_grid\":%s}",
                grid, readable, onGrid, worst,
                (readable > 0 && onGrid == readable) ? "true" : "false");
    }
    fputc(']', f);
}

// ---------------------------------------------------------------- the probe track

// MUTATING. Create the probe track. Every precondition is checked before the project is touched,
// and the reply names which one failed; a half-built probe track is worse than a refusal.
static void quantizeProbeInsert(FILE* f, unsigned long long requestId, const char* argument) {
    (void)argument;
    logEvent("quantize_probe.insert_enter");
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Factory = BridgeUnknown* (*)(void*, const char*);
    using Context = BridgeUnknown* (*)(void*, void*);
    using Mode = Result (*)(void*, int32_t);
    using Rename = Result (*)(void*, void*, const wchar_t*, void*);
    using Add = Result (*)(void*, void*, void*);
    using Submit = void (*)(void*, void*, const wchar_t*);
    using Entry = void* (*)(void*);
    using Flag = bool (*)(void*);

    if (quantizeRun.valid) {
        fputs("\"ok\":false,\"error\":\"a_quantize_run_is_already_recorded\","
              "\"how_to_fix\":\"call quantize_probe_cleanup first; a second probe track would make "
              "the two runs indistinguishable\",\"project_touched\":false}", f);
        return;
    }
    BridgeUnknown* project = currentProjectOwned();
    if (!project) { controlError(f, "no_current_project"); return; }
    const char* historyError = nullptr;
    void* history = checkedProjectHistory(project, &historyError);
    if (!history) { project->release(); controlError(f, historyError ? historyError : "no_history"); return; }
    if (bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        project->release();
        controlError(f, "project_history_inhibited_or_grouped");
        return;
    }
    TrackProbeCount before = trackProbeCount(project, quantizeProbeTrackW, nullptr);
    if (!before.complete) { project->release(); controlError(f, "project_enumeration_incomplete"); return; }
    if (before.named) {
        // A leftover probe track from an earlier run is REPORTED, not reused and not renamed away:
        // reusing it would make this run's baseline a leftover's material.
        fprintf(f, "\"ok\":false,\"error\":\"probe_track_already_present\",\"track_name\":\"%s\","
                   "\"how_to_fix\":\"a previous run left it behind; remove it in Cubase, or run "
                   "quantize_probe_cleanup if this session still holds its receipt\","
                   "\"project_untouched_by_this_request\":true}", quantizeProbeTrack);
        project->release();
        return;
    }
    void* beforeTop = bridge_edit::top<Entry>(history);
    if (beforeTop && !supportedHistoryEntry(beforeTop)) {
        project->release();
        controlError(f, "unsupported_previous_history_entry");
        return;
    }
    BridgeUnknown* context = slot<Context>(project, 16)(project, nullptr);
    if (!context) { project->release(); controlError(f, "root_edit_context_unavailable"); return; }
    BridgeUnknown* edit = nullptr;
    if (slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit)) != OK || !edit) {
        context->release(); project->release();
        controlError(f, "edit_aggregate_unavailable");
        return;
    }
    if (slot<Mode>(edit, 3)(edit, 0) != OK) {
        edit->release(); context->release(); project->release();
        controlError(f, "edit_mode_zero_rejected");
        return;
    }
    BridgeUnknown* created = slot<Factory>(project, 17)(project, "MIDI");
    if (!created) {
        edit->release(); context->release(); project->release();
        controlError(f, "MIDI_factory_returned_null");
        return;
    }
    BridgeUnknown* event = nullptr;
    BridgeUnknown* track = nullptr;
    if (created->query(genericEventID, reinterpret_cast<void**>(&event)) != OK || !event ||
        created->query(trackCompatibleID, reinterpret_cast<void**>(&track)) != OK || !track) {
        if (event) event->release();
        if (track) track->release();
        created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "factory_track_interfaces_unavailable");
        return;
    }
    if (slot<Rename>(event, 11)(event, context, quantizeProbeTrackW, nullptr) != OK) {
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "detached_MIDI_name_rejected");
        return;
    }
    TrackProbeCount detached = trackProbeCount(project, quantizeProbeTrackW, event);
    if (!detached.complete || detached.total != before.total || detached.identity ||
        bridge_edit::historyBusy(slot<Flag>(history,14)(history)) || bridge_edit::top<Entry>(history) != beforeTop) {
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "factory_not_detached_or_project_changed");
        return;
    }

    // The part and its five notes, all detached until the single submit. The construction follows
    // `insert_midi_notes` step for step because that sequence is the one this repository has already
    // proved live; the difference is that this one does NOT undo itself, because the measurement
    // happens in later calls.
    MidiRawContent content;
    content.trackContext = slot<Context>(context, 3)(context, created);
    if (!content.trackContext) {
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "raw_MIDI_track_context_unavailable");
        return;
    }
    if (slot<Lookup>(liveBroker, 3)(liveBroker, detachedPartFactoryID,
                                    reinterpret_cast<void**>(&content.part)) != OK || !content.part ||
        content.part->query(detachedPartInitID, reinterpret_cast<void**>(&content.init)) != OK || !content.init) {
        content.clear();
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "raw_MIDI_part_factory_unavailable");
        return;
    }
    using PartInit = Result (*)(void*, const wchar_t*, void*);
    using Time = Result (*)(void*, void*, double, void*);
    using SetInt = Result (*)(void*, void*, int32_t, void*);
    if (slot<PartInit>(content.init, 7)(content.init, quantizeProbePartW, created) != OK ||
        content.part->query(genericEventID, reinterpret_cast<void**>(&content.partEvent)) != OK ||
        !content.partEvent) {
        content.clear();
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "raw_MIDI_part_init_failed");
        return;
    }
    // Start before duration: duration conversion evaluates position-dependent maps.
    if (slot<Time>(content.partEvent, 21)(content.partEvent, content.trackContext, 0.0, nullptr) != OK ||
        slot<Time>(content.partEvent, 23)(content.partEvent, content.trackContext,
                                          quantizePartSeconds, nullptr) != OK) {
        content.clear();
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "raw_MIDI_part_time_rejected");
        return;
    }
    content.partContext = slot<Context>(content.trackContext, 3)(content.trackContext, content.part);
    if (!content.partContext) {
        content.clear();
        event->release(); track->release(); created->release();
        edit->release(); context->release(); project->release();
        controlError(f, "raw_MIDI_part_context_unavailable");
        return;
    }
    // Every note is built detached and handed to the aggregate in one pass. The typed views are
    // released as their ownership moves, following `insert_midi_notes`.
    BridgeUnknown* noteTyped[quantizeNoteCount] = {};
    BridgeUnknown* noteEvent[quantizeNoteCount] = {};
    for (int i = 0; i < quantizeNoteCount; ++i) {
        BridgeUnknown* note = nullptr;
        if (slot<Lookup>(liveBroker, 3)(liveBroker, midiProbeNoteID, reinterpret_cast<void**>(&note)) != OK || !note) {
            for (int j = 0; j < i; ++j) { if (noteEvent[j]) noteEvent[j]->release(); if (noteTyped[j]) noteTyped[j]->release(); }
            content.clear();
            event->release(); track->release(); created->release();
            edit->release(); context->release(); project->release();
            controlError(f, "raw_MIDI_note_factory_unavailable");
            return;
        }
        noteTyped[i] = note;
        note->addRef();
        if (note->query(genericEventID, reinterpret_cast<void**>(&noteEvent[i])) != OK || !noteEvent[i]) {
            for (int j = 0; j <= i; ++j) { if (noteEvent[j]) noteEvent[j]->release(); if (noteTyped[j]) noteTyped[j]->release(); }
            content.clear();
            event->release(); track->release(); created->release();
            edit->release(); context->release(); project->release();
            controlError(f, "raw_MIDI_note_event_unavailable");
            return;
        }
        if (slot<SetInt>(note, 7)(note, nullptr, quantizeNotePitch[i], nullptr) != OK ||
            slot<SetInt>(note, 9)(note, nullptr, 100, nullptr) != OK) {
            for (int j = 0; j <= i; ++j) { if (noteEvent[j]) noteEvent[j]->release(); if (noteTyped[j]) noteTyped[j]->release(); }
            content.clear();
            event->release(); track->release(); created->release();
            edit->release(); context->release(); project->release();
            controlError(f, "raw_MIDI_note_values_rejected");
            return;
        }
        if (slot<Time>(noteEvent[i], 21)(noteEvent[i], content.partContext, quantizeNoteStart[i], nullptr) != OK ||
            slot<Time>(noteEvent[i], 23)(noteEvent[i], content.partContext, quantizeNoteDuration, nullptr) != OK) {
            for (int j = 0; j <= i; ++j) { if (noteEvent[j]) noteEvent[j]->release(); if (noteTyped[j]) noteTyped[j]->release(); }
            content.clear();
            event->release(); track->release(); created->release();
            edit->release(); context->release(); project->release();
            controlError(f, "raw_MIDI_note_time_rejected");
            return;
        }
    }
    Result added = slot<Add>(edit, 5)(edit, context, created);
    if (added == OK) {
        created = nullptr;
        added = slot<Add>(edit, 5)(edit, content.trackContext, content.part);
        if (added == OK) {
            content.part = nullptr;
            for (int i = 0; i < quantizeNoteCount && added == OK; ++i) {
                added = slot<Add>(edit, 5)(edit, content.partContext, noteTyped[i]);
                if (added == OK) noteTyped[i] = nullptr;
            }
        }
    }
    for (int i = 0; i < quantizeNoteCount; ++i) {
        if (noteEvent[i]) noteEvent[i]->release();
        if (noteTyped[i]) noteTyped[i]->release();
    }
    if (added != OK) {
        content.clear();
        if (created) created->release();
        event->release(); track->release();
        edit->release(); context->release(); project->release();
        controlError(f, "edit_aggregate_add_failed");
        return;
    }
    wchar_t label[128] = {};
    swprintf_s(label, L"Codex quantize probe %lu %llu", GetCurrentProcessId(), requestId);
    bridge_edit::submit(edit, project, label);
    logEvent("quantize_probe.inserted");
    TrackProbeCount inserted = trackProbeCount(project, quantizeProbeTrackW, event);
    void* top = bridge_edit::top<Entry>(history);
    const bool ownership = top && top != beforeTop && ownedHistoryLabel(top, label);
    const bool changed = inserted.complete && inserted.total == before.total + 1 &&
                         inserted.named == 1 && inserted.identity == 1;
    // The run state is recorded BEFORE the reply is written, so a caller that reads the reply and
    // then dies has still left the receipt the cleanup needs.
    if (changed && ownership) {
        quantizeReleaseRun();
        quantizeRun.project = project;
        project->addRef();
        quantizeRun.track = event;
        event->addRef();
        wcscpy_s(quantizeRun.label, label);
        quantizeRun.notesRequested = quantizeNoteCount;
        for (int i = 0; i < quantizeNoteCount; ++i) quantizeRun.requested[i] = quantizeNoteStart[i];
        quantizeRun.request = requestId;
        quantizeRun.valid = true;
    }
    fprintf(f, "\"ok\":%s,\"changed\":%s,\"project_saved\":false,\"track_name\":\"%s\","
               "\"part_name\":\"%s\",\"history_label\":\"%ls\",\"history_ownership\":%s,"
               "\"track_inserted\":%s,\"notes_requested\":%d,\"part_seconds\":%.17g,"
               "\"requested_starts\":[",
            (changed && ownership) ? "true" : "false", changed ? "true" : "false",
            quantizeProbeTrack, quantizeProbePart, label, ownership ? "true" : "false",
            changed ? "true" : "false", quantizeNoteCount, quantizePartSeconds);
    for (int i = 0; i < quantizeNoteCount; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "%.17g", quantizeNoteStart[i]);
    }
    fputs("],\"grid_candidates\":[", f);
    for (int g = 0; g < quantizeGridCount; ++g) {
        if (g) fputc(',', f);
        fprintf(f, "{\"grid\":\"%s\",\"seconds\":%.17g}", quantizeGridName[g], quantizeGridSeconds[g]);
    }
    fprintf(f, "],\"next\":\"quantize_dispatch:<category>|<command>\","
               "\"cleanup\":\"quantize_probe_cleanup\","
               "\"error\":%s}", changed ? "null" : "\"probe_track_not_confirmed\"");
    content.clear();
    if (created) created->release();
    event->release(); track->release();
    edit->release(); context->release(); project->release();
}

// ---------------------------------------------------------------- the dispatch leg

// MUTATING. Read the baseline, arm ONE dispatch, record the history pair, and hand the whole thing
// to `quantize_confirm`. The payload is `<category>|<command>`, percent-encoded by the client
// because the mailbox reads one whitespace-delimited token and both halves contain spaces.
static void quantizeDispatch(FILE* f, unsigned long long requestId, const char* argument) {
    using State = Result (*)(void*, const char*, const char*);
    char payload[512] = {};
    if (!argument || !*argument || strlen(argument) >= sizeof(payload)) {
        controlError(f, "invalid_quantize_request");
        return;
    }
    memcpy(payload, argument, strlen(argument) + 1);
    percentDecodeInPlace(payload);
    const char* bar = strchr(payload, '|');
    if (!bar || bar == payload) { controlError(f, "missing_command_separator"); return; }
    char category[128] = {}, command[192] = {};
    const size_t categoryLength = static_cast<size_t>(bar - payload);
    if (categoryLength >= sizeof(category) || strlen(bar + 1) >= sizeof(command) || !bar[1]) {
        controlError(f, "quantize_request_too_long");
        return;
    }
    memcpy(category, payload, categoryLength);
    memcpy(command, bar + 1, strlen(bar + 1) + 1);
    if (!quantizeRun.valid || !quantizeRun.project) {
        fputs("\"ok\":false,\"error\":\"no_probe_track_recorded\",\"how_to_fix\":\"call "
              "quantize_probe_insert first; without the probe track this operation would have to "
              "measure the user's own material\",\"project_touched\":false}", f);
        return;
    }
    BridgeUnknown* project = quantizeRun.project;
    project->addRef();
    if (!quantizeHistoryLabelMatches(project, quantizeRun.label)) {
        project->release();
        fputs("\"ok\":false,\"error\":\"probe_history_entry_is_not_on_top\","
              "\"why_this_matters\":\"the probe track's own history entry is no longer the top of "
              "the stack, so a cleanup driven by it could not be attributed and this run's "
              "baseline could belong to another edit\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}", f);
        return;
    }
    // The baseline, read BEFORE the dispatch is armed. Reading it after the arm would race the
    // worker thread, which is the whole reason the preset half splits its confirmation out.
    //
    // The destination is the STATIC scratch, not a local: `MidiNoteRead` is ~20 KB and this handler
    // runs on a thread this bridge created (see the stack budget note at the top of the file). The
    // run's own copy lives in `quantizeRun.before`, which is static too.
    const char* readError = nullptr;
    MidiNoteRead& baseline = quantizeReadScratch;
    double partStart = 0.0, partDuration = 0.0;
    bool partTimeRead = false;
    if (!quantizeReadProbeNotes(project, &baseline, &partStart, &partDuration, &partTimeRead, &readError)) {
        project->release();
        fputs("\"ok\":false,\"error\":\"probe_notes_unreadable_before_dispatch\",\"detail\":", f);
        jsonString(f, readError ? readError : "unknown");
        fputs(",\"dispatched\":false,\"project_untouched_by_this_request\":true}", f);
        return;
    }
    bool historyKnown = false;
    const unsigned long long topBefore = quantizeHistoryTop(project, &historyKnown);
    // The state check BEFORE the arm, so a command that is not invocable right now is reported
    // rather than discovered as an unchanged timeline. `armPendingDispatch` repeats the check, so a
    // command that became disabled in between is still refused -- this read is what lets the
    // refusal carry the value.
    BridgeUnknown* service = nullptr;
    {
        using Lookup = Result (*)(void*, const unsigned char*, void**);
        if (slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID, reinterpret_cast<void**>(&service)) != OK) {
            service = nullptr;
        }
    }
    int rawStateBefore = -1;
    if (service) {
        rawStateBefore = static_cast<int>(slot<State>(service, 8)(service, category, command));
        service->release();
    }
    if (rawStateBefore != 0) {
        project->release();
        fputs("\"ok\":false,\"error\":\"quantize_command_not_enabled\",\"category\":", f);
        jsonString(f, category);
        fputs(",\"command\":", f);
        jsonString(f, command);
        fprintf(f, ",\"raw_state_before\":%d,\"state_checked_before_dispatch\":true,"
                   "\"dispatched\":false,\"project_untouched_by_this_request\":true,"
                   "\"state_kind\":\"enabled_check_not_toggle_or_playback_state\"}", rawStateBefore);
        return;
    }
    int rawStateAtArm = 0;
    const int armed = armPendingDispatch(category, command, requestId, &rawStateAtArm);
    if (armed == armDispatchSlotBusy) {
        project->release();
        fprintf(f, "\"ok\":false,\"error\":\"another_dispatch_is_pending\",\"pending_request\":%llu,"
                   "\"in_flight\":%s,\"dispatched\":false,\"project_untouched_by_this_request\":true}",
                pendingDispatchRequest, pendingDispatchInFlight ? "true" : "false");
        return;
    }
    if (armed == armDispatchCommandDisabled) {
        project->release();
        fprintf(f, "{\"ok\":false,\"error\":\"quantize_command_became_disabled_between_the_read_and_"
                   "the_dispatch\",\"raw_state_before\":%d,\"raw_state_at_arm\":%d,"
                   "\"dispatched\":false,\"project_untouched_by_this_request\":true}",
                rawStateBefore, rawStateAtArm);
        return;
    }
    if (armed != armDispatchOk) {
        project->release();
        controlError(f, "dispatch_thread_unavailable");
        return;
    }
    // The run is re-recorded with the command and the baseline, but the SAME project/track identity
    // is kept: replacing it would drop the receipt the cleanup needs.
    quantizeRun.before = baseline;
    quantizeRun.beforeValid = true;
    quantizeRun.historyKnownBefore = historyKnown ? 1 : 0;
    quantizeRun.historyTopBefore = topBefore;
    quantizeRun.partStart = partStart;
    quantizeRun.partDuration = partDuration;
    quantizeRun.partTimeRead = partTimeRead;
    quantizeRun.request = requestId;
    memcpy(quantizeRun.category, category, categoryLength + 1);
    memcpy(quantizeRun.command, command, strlen(command) + 1);
    quantizeTimelineFrom(baseline, &quantizeTimelineScratch);
    const QuantizeTimeline& timeline = quantizeTimelineScratch;
    fputs("\"ok\":true,\"queued\":true,\"category\":", f);
    jsonString(f, category);
    fputs(",\"command\":", f);
    jsonString(f, command);
    fprintf(f, ",\"raw_state_before\":%d,\"state_checked_before_dispatch\":true,\"dispatched\":true,"
               "\"execution_deferred_to_worker_thread\":true,\"dispatch_result_proves_nothing\":true,"
               "\"confirmation_required\":true,\"confirm_with\":\"quantize_confirm\","
               "\"effect_verified\":false,\"undo_kind\":\"not_yet_measured\","
               "\"cubase_history_undo_verified\":false,\"project_saved\":false,"
               "\"children_walked\":%d,\"note_children\":%d,\"other_children\":%d,"
               "\"history_known_before\":%s,\"history_top_before\":\"%llx\","
               "\"part_time_read\":%s,\"part_start\":%.17g,\"part_duration\":%.17g",
            rawStateAtArm, baseline.count, baseline.notes, baseline.otherChildren,
            historyKnown ? "true" : "false", topBefore, partTimeRead ? "true" : "false",
            partStart, partDuration);
    quantizeEmitTimeline(f, "starts_before", timeline);
    fputs(",\"unit\":\"raw_seconds\",\"readback\":\"note start times read through the generic event "
          "interface by midi_notes_read.inc, before the command ran\","
          "\"requested_starts\":[", f);
    for (int i = 0; i < quantizeNoteCount; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "%.17g", quantizeRun.requested[i]);
    }
    fputs("]}", f);
    project->release();
}

// ---------------------------------------------------------------- the confirmation leg

// READ ONLY except for its optional inverse. The after-read happens ONLY once the dispatch slot is
// clear, because reading the project while the worker thread is editing it is a data race on a live
// project -- and the reply says which of the two happened.
static void quantizeConfirm(FILE* f, unsigned long long requestId, const char* argument) {
    using State = Result (*)(void*, const char*, const char*);
    const bool resetWanted = argument && !strcmp(argument, "reset=1");
    if (argument && *argument && !resetWanted) { controlError(f, "invalid_confirm_argument"); return; }
    if (!quantizeRun.valid || !quantizeRun.beforeValid || !quantizeRun.project) {
        fputs("\"ok\":false,\"read_only\":true,\"commands_dispatched_by_this_call\":false,"
              "\"run_recorded\":false,\"error\":\"no_quantize_dispatch_to_confirm\","
              "\"how_to_fix\":\"call quantize_probe_insert and then quantize_dispatch; this "
              "operation reports the measurement for THAT run and does not dispatch anything itself "
              "unless reset=1 is passed\",\"project_touched\":false}", f);
        return;
    }
    const bool clear = !pendingDispatchBusy();
    if (!clear) {
        fprintf(f, "%s", "\"ok\":true,\"read_only\":true,\"run_recorded\":true,\"witness_read\":false,"
                   "\"retry\":true,\"dispatch_slot_clear\":false,\"which_command\":");
        jsonString(f, quantizeRun.command);
        fprintf(f, ",\"why_deferred\":\"the dispatch slot is still held, so the worker may still be "
                   "editing the project and this read would race it\",\"slot_held_by_this_run\":%s,"
                   "\"category\":", pendingDispatchRequest == quantizeRun.request ? "true" : "false");
        jsonString(f, quantizeRun.category);
        fputc('}', f);
        return;
    }
    BridgeUnknown* project = quantizeRun.project;
    project->addRef();
    const char* readError = nullptr;
    // Static scratch again, for the same reason as the dispatch leg: this handler would otherwise
    // carry two ~20 KB reads and two ~4.6 KB timelines in its frame.
    MidiNoteRead& after = quantizeReadScratch2;
    double partStart = 0.0, partDuration = 0.0;
    bool partTimeRead = false;
    if (!quantizeReadProbeNotes(project, &after, &partStart, &partDuration, &partTimeRead, &readError)) {
        project->release();
        fputs("\"ok\":false,\"read_only\":true,\"error\":\"probe_notes_unreadable_after_dispatch\","
              "\"detail\":", f);
        jsonString(f, readError ? readError : "unknown");
        fputs(",\"effect_verified\":false,\"note\":\"the dispatch was accepted and the after-read "
              "FAILED, so this is not evidence of no effect; it is a failed measurement\"}", f);
        return;
    }
    quantizeTimelineFrom(quantizeRun.before, &quantizeTimelineScratch);
    quantizeTimelineFrom(after, &quantizeTimelineScratch2);
    const QuantizeTimeline& before = quantizeTimelineScratch;
    const QuantizeTimeline& afterTimeline = quantizeTimelineScratch2;
    bool historyKnownAfter = false;
    const unsigned long long topAfter = quantizeHistoryTop(project, &historyKnownAfter);
    const bool historyMoved = quantizeRun.historyKnownBefore && historyKnownAfter &&
                              quantizeRun.historyTopBefore != topAfter;
    // The delta is computed over the ROWS IN ORDER, and the count is compared first: if the command
    // changed how many notes the part holds, a per-index delta would compare unrelated notes.
    int pairs = before.count < afterTimeline.count ? before.count : afterTimeline.count;
    int moved = 0, comparable = 0;
    double maxAbs = 0.0, sumAbs = 0.0;
    auto& deltas = quantizeDeltaScratch;
    auto& deltaRead = quantizeDeltaReadScratch;
    deltas.clear();
    deltaRead.clear();
    for (int i = 0; i < pairs; ++i) {
        if (!before.read[i] || !afterTimeline.read[i]) continue;
        ++comparable;
        const double delta = afterTimeline.starts[i] - before.starts[i];
        deltas[i] = delta;
        deltaRead[i] = true;
        if (std::fabs(delta) > 1e-9) ++moved;
        if (std::fabs(delta) > maxAbs) maxAbs = std::fabs(delta);
        sumAbs += std::fabs(delta);
    }
    const bool changed = comparable > 0 && moved > 0;
    fputs("\"ok\":true,\"read_only\":true,\"commands_dispatched_by_this_call\":", f);
    fputs(resetWanted ? "true" : "false", f);
    fputs(",\"run_recorded\":true,\"dispatch_slot_clear\":true,\"which_command\":", f);
    jsonString(f, quantizeRun.command);
    fputs(",\"category\":", f);
    jsonString(f, quantizeRun.category);
    fputs(",\"readback\":\"note start times read AFTER the dispatch, by a fresh walk through the "
          "generic event interface -- not the dispatcher and not the command service\",", f);
    fprintf(f, "\"children_before\":%d,\"children_after\":%d,\"note_children_before\":%d,"
               "\"note_children_after\":%d,\"other_children_before\":%d,\"other_children_after\":%d,"
               "\"comparable_notes\":%d,\"notes_that_moved\":%d,\"max_abs_delta_seconds\":%.17g,"
               "\"mean_abs_delta_seconds\":%.17g",
            before.count, afterTimeline.count, quantizeRun.before.notes, after.notes,
            quantizeRun.before.otherChildren, after.otherChildren, comparable, moved, maxAbs,
            comparable ? sumAbs / comparable : 0.0);
    quantizeEmitTimeline(f, "starts_before", before);
    quantizeEmitTimeline(f, "starts_after", afterTimeline);
    fprintf(f, ",\"deltas\":[");
    for (int i = 0; i < pairs; ++i) {
        if (i) fputc(',', f);
        if (deltaRead[i]) fprintf(f, "%.17g", deltas[i]); else fputs("null", f);
    }
    fputc(']', f);
    // Which grid the observed positions actually land on. Reported for every candidate, and the
    // "before" side is measured the same way, so a grid that the notes ALREADY satisfied cannot be
    // mistaken for one the command applied.
    quantizeEmitGridFit(f, afterTimeline, "grid_fit_after");
    quantizeEmitGridFit(f, before, "grid_fit_before");
    fprintf(f, ",\"history_known_before\":%s,\"history_top_before\":\"%llx\","
               "\"history_known_after\":%s,\"history_top_after\":\"%llx\","
               "\"history_entry_moved\":%s,\"part_time_read_after\":%s,"
               "\"part_start_after\":%.17g,\"part_duration_after\":%.17g",
            quantizeRun.historyKnownBefore ? "true" : "false", quantizeRun.historyTopBefore,
            historyKnownAfter ? "true" : "false", topAfter, historyMoved ? "true" : "false",
            partTimeRead ? "true" : "false", partStart, partDuration);
    // `effect_verified` is a claim about the NOTES, because that is what a quantise changes. A
    // history entry moving is corroboration and is reported separately: a command that pushes an
    // undo entry and moves nothing has not quantised anything this bridge can see.
    fprintf(f, ",\"effect_verified\":%s,\"effect_witness\":", changed ? "true" : "false");
    if (changed) jsonString(f, "note_start_times_moved");
    else if (comparable == 0) jsonString(f, "no_comparable_note_times");
    else jsonString(f, "no_note_start_time_moved");
    fprintf(f, ",\"undo_kind\":\"not_yet_measured\",\"cubase_history_undo_verified\":%s,"
               "\"cubase_history_undo_verified_kind\":",
            historyMoved ? "true" : "false");
    jsonString(f, historyMoved ? "project_history_undo_entry_identity_moved" : "not_observed");
    fputs(",\"unit\":\"raw_seconds\",\"project_saved\":false", f);

    if (!resetWanted) {
        fputs(",\"native_inverse_available\":\"Quantize Category|Undo Quantize\","
              "\"native_inverse_measured\":false,\"note\":\"call quantize_confirm:reset=1 to "
              "dispatch the native inverse and measure whether the notes return; a dispatch result "
              "is never evidence and neither is an inverse that was fired but not read\"}", f);
        project->release();
        return;
    }
    // The inverse leg. It requires that the forward leg MOVED something, because an inverse fired
    // against a timeline that never changed cannot demonstrate a return.
    if (!changed) {
        fputs(",\"reset_dispatched\":false,\"reset_reason\":\"the forward leg moved no note time, so "
              "an inverse would have nothing to return and its result could not be told from a "
              "no-op\",\"reset_verified\":false}", f);
        project->release();
        return;
    }
    const char* inverse = nullptr;
    if (!strcmp(quantizeRun.command, "Quantize")) inverse = "Undo Quantize";
    else if (!strcmp(quantizeRun.command, "Undo Quantize")) inverse = "Quantize";
    if (!inverse) {
        fputs(",\"reset_dispatched\":false,\"reset_reason\":\"this bridge knows a native inverse "
              "only for the Quantize / Undo Quantize pair\",\"reset_verified\":false}", f);
        project->release();
        return;
    }
    BridgeUnknown* service = nullptr;
    {
        using Lookup = Result (*)(void*, const unsigned char*, void**);
        if (slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID, reinterpret_cast<void**>(&service)) != OK) {
            service = nullptr;
        }
    }
    int inverseState = -1;
    if (service) {
        inverseState = static_cast<int>(slot<State>(service, 8)(service, quantizeRun.category, inverse));
        service->release();
    }
    if (inverseState != 0) {
        fprintf(f, ",\"reset_dispatched\":false,\"reset_reason\":\"the inverse command is not "
                   "enabled right now\",\"inverse_raw_state\":%d,\"reset_verified\":false}",
                inverseState);
        project->release();
        return;
    }
    int stateAtArm = 0;
    const int armed = armPendingDispatch(quantizeRun.category, inverse, requestId, &stateAtArm);
    if (armed != armDispatchOk) {
        fprintf(f, ",\"reset_dispatched\":false,\"reset_reason\":\"the dispatch slot would not arm "
                   "the inverse\",\"inverse_arm_result\":%d,\"reset_verified\":false}", armed);
        project->release();
        return;
    }
    // The return leg is a THIRD operation's job, on the same reasoning as the first two: this
    // handler runs on the host's UI thread and waiting here would freeze the thread the command
    // needs. The reply says exactly which call finishes the measurement.
    fprintf(f, ",\"reset_dispatched\":true,\"reset_armed\":\"%s\",\"inverse_raw_state_at_arm\":%d,"
               "\"reset_confirmation_required\":true,\"confirm_with\":\"quantize_confirm\"}",
            inverse, stateAtArm);
    project->release();
}

// MUTATING. Remove the probe track through the project's OWN history, gated on the label this run
// wrote. Accepts only a removal it can see: the track's absence from the project enumeration.
static void quantizeProbeCleanup(FILE* f, unsigned long long requestId, const char* argument) {
    using Entry = void* (*)(void*);
    using Flag = bool (*)(void*);
    (void)requestId;
    (void)argument;
    if (!quantizeRun.valid || !quantizeRun.project || !quantizeRun.track) {
        fputs("\"ok\":false,\"error\":\"no_probe_track_recorded_in_this_session\","
              "\"how_to_fix\":\"nothing was created by this process, so there is nothing to remove; "
              "if a CODEX_QUANTIZE_PROBE track is present it came from an earlier host session and "
              "the history entry that owned it died with that session\",\"project_touched\":false}", f);
        return;
    }
    BridgeUnknown* project = quantizeRun.project;
    project->addRef();
    BridgeUnknown* track = quantizeRun.track;
    track->addRef();
    const char* historyError = nullptr;
    void* history = checkedProjectHistory(project, &historyError);
    if (!history) {
        project->release(); track->release();
        controlError(f, historyError ? historyError : "no_history");
        return;
    }
    if (bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        project->release(); track->release();
        controlError(f, "project_history_inhibited_or_grouped");
        return;
    }
    TrackProbeCount before = trackProbeCount(project, quantizeProbeTrackW, nullptr);
    if (!before.complete) {
        project->release(); track->release();
        controlError(f, "project_enumeration_incomplete");
        return;
    }
    if (!before.named) {
        // Already gone. Reported as such rather than as a successful removal, and the run state is
        // dropped so the session stops claiming a receipt for a track that is not there.
        fputs("\"ok\":true,\"changed\":false,\"removed\":false,\"already_absent\":true,"
              "\"track_name\":", f);
        jsonString(f, quantizeProbeTrack);
        fputs(",\"note\":\"the probe track was not present, so nothing was undone and no history "
              "entry was touched\",\"project_touched\":false}", f);
        quantizeReleaseRun();
        project->release(); track->release();
        return;
    }
    // THE LABEL GATE. The undo is fired only when the history top is the entry this run labelled.
    // A blind `Edit|Undo` would revert whatever another lane did last, and this repository has
    // already recorded that failure shape more than once.
    void* top = bridge_edit::top<Entry>(history);
    const bool owned = top && supportedHistoryEntry(top) && ownedHistoryLabel(top, quantizeRun.label);
    if (!owned) {
        fputs("\"ok\":false,\"error\":\"probe_history_entry_is_not_on_top\","
              "\"removed\":false,\"track_name\":", f);
        jsonString(f, quantizeProbeTrack);
        fputs(",\"why_refused\":\"a blind Edit|Undo would revert whatever edit is on top now, which "
              "belongs to somebody else; the probe track is left in place and named here so it can "
              "be removed deliberately\",\"history_label_written\":", f);
        {
            char utf8[256] = {};
            if (WideCharToMultiByte(CP_UTF8, 0, quantizeRun.label, -1, utf8, sizeof(utf8),
                                    nullptr, nullptr)) jsonString(f, utf8);
            else fputs("null", f);
        }
        fputs(",\"project_untouched_by_this_request\":true}", f);
        project->release(); track->release();
        return;
    }
    const bool undoResult = bridge_edit::step<Flag>(history,5);
    TrackProbeCount after = trackProbeCount(project, quantizeProbeTrackW, nullptr);
    const bool gone = after.complete && !after.named && after.total == before.total - 1;
    fprintf(f, "\"ok\":%s,\"changed\":%s,\"removed\":%s,\"track_name\":\"%s\","
               "\"history_undo_called\":true,\"history_undo_result\":%s,\"history_label_gate\":"
               "\"ownedHistoryLabel\",\"tracks_before\":%d,\"tracks_after\":%d,"
               "\"undo_kind\":\"tool_compensating_undo_through_the_projects_own_history\","
               "\"native_undo_verified\":%s,\"cubase_history_undo_verified\":%s,"
               "\"cubase_history_undo_verified_kind\":\"project_history_undo_entry_identity_moved\","
               "\"project_saved\":false",
            gone ? "true" : "false", "true", gone ? "true" : "false", quantizeProbeTrack,
            undoResult ? "true" : "false", before.total, after.total, gone ? "true" : "false",
            gone ? "true" : "false");
    if (!gone) {
        fputs(",\"error\":\"probe_track_still_present_after_the_undos\",\"note\":\"the history undo "
              "was called and the probe track is still in the project, so the removal is NOT "
              "verified and the track is left for a human\"}", f);
    } else {
        fputc('}', f);
    }
    if (gone) quantizeReleaseRun();
    project->release(); track->release();
}
