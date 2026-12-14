#include "bridge-edit-ambient.hpp"
#include "p0_split_policy_stage.inc"

namespace p0_split {
enum class Control { Inspect, Undo, Redo, Retain, Reconcile };

static void emit(FILE* f, const Request& request, const char* error, bool submitted, bool owned,
                 size_t count, bool verified = false, double cut = 0, size_t crossings = 0,
                 const Part* left = nullptr, const Part* right = nullptr, bool controllersAtCut = false) {
    const auto& receipt = part_split::receipt;
    const bool preserve = receipt.policyScoped && receipt.requestId == request.request;
    auto truth = [](bool value) { return value ? "true" : "false"; };
    auto ofKind = [](const Notes& rows, int kind) { size_t n = 0; for (const auto& r : rows) n += r.kind == kind; return n; };
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"submit_count\":%u,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"undo_available\":%s,"
        "\"receipt_preserved\":%s,\"unowned_submission\":%s,\"automatic_retry\":false,"
        "\"save_called\":false,\"crossing_note_policy\":\"%s\",\"mutation_request_id\":%llu,"
        "\"requested_position_seconds\":%.17g,\"after\":",
        truth(verified && owned), truth(submitted), submitted ? 1u : 0u, count,
        truth(verified), truth(owned), truth(owned), truth(preserve), truth(preserve && !owned && submitted),
        request.policy == CrossingNotePolicy::Split ? "split" : "keep_left",
        (unsigned long long)request.request, request.seconds);
    if (left && right && left->policyNotes && right->policyNotes) {
        fprintf(f, "{\"source_removed\":true,\"crossing_note_count\":%zu,"
            "\"left\":{\"part_id\":\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"stored_note_count\":%zu,\"stored_controller_count\":%zu},"
            "\"right\":{\"part_id\":\"%llx\",\"start_seconds\":%.17g,\"end_seconds\":%.17g,\"stored_note_count\":%zu,\"stored_controller_count\":%zu}},"
            "\"left_Part_id\":\"%llx\",\"right_Part_id\":\"%llx\",\"accepted_position_seconds\":%.17g,"
            "\"controllers_split_at_cut\":%s,\"controller_mute_verified\":false",
            crossings, (unsigned long long)left->id, left->target->first.start.endpoint.scalar,
            left->target->first.end.endpoint.scalar, ofKind(*left->policyNotes, 0), ofKind(*left->policyNotes, 1),
            (unsigned long long)right->id, right->target->first.start.endpoint.scalar,
            right->target->first.end.endpoint.scalar, ofKind(*right->policyNotes, 0), ofKind(*right->policyNotes, 1),
            (unsigned long long)left->id, (unsigned long long)right->id, cut, truth(controllersAtCut));
    } else {
        fputs("null", f);
    }
    fputs(",\"error\":", f);
    if (error) jsonString(f, error); else fputs("null", f);
    fputc('}', f);
}

static void control(FILE* f, const char* wire, Control action) {
    Scope scope;
    auto& receipt = part_split::receipt;
    if (!wire || !parseControl(wire, scope) || !receipt.policyScoped
        || !matchesScope(scope, GetCurrentProcessId(), receipt.project, receipt.requestId)
        || !partSplitPending()) {
        controlError(f, "current_PID_exact_split_root_and_original_request_required");
        return;
    }
    const bool isActive = active(receipt.projectRef);
    if (action == Control::Reconcile) {
        // This is explicit acknowledgement of a result outside the verified
        // shared controls. It never invokes a history command.
        if (!receipt.unowned && receipt.verified && isActive) {
            const char* error = nullptr;
            auto history = checkedProjectHistory(receipt.projectRef, &error);
            if ((receipt.applied || receipt.redo) &&
                part_split::pgHistoryOwned(receipt.projectRef, history, receipt.applied)) {
                controlError(f, "verified_split_receipt_use_scoped_undo_or_retain");
                return;
            }
        }
        const bool submitted = receipt.policySubmitted;
        part_split::clearReceipt();
        part_split::releaseScratch();
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"original_submit_called\":%s,"
            "\"history_command_called\":false,\"project_content_changed\":false,"
            "\"replay_authorized\":false,\"saved\":false}", submitted ? "true" : "false");
        return;
    }
    if (!isActive) {
        controlError(f, "expected_active_split_root_mismatch_no_receipt_control");
        return;
    }
    switch (action) {
        case Control::Inspect: inspectPartSplitReceipt(f); break;
        case Control::Undo: part_split::pgUndo(f); break;
        case Control::Redo: part_split::pgRedo(f); break;
        case Control::Retain: part_split::pgRetain(f); break;
        case Control::Reconcile: break;
    }
    part_split::releaseScratch();
}

static bool crossingEditInFlight = false;

static void edit(FILE* f, unsigned long long id, const char* wire) {
    Request request;
    request.request = id;
    if (!wire || !parse(wire, request) || request.pid != GetCurrentProcessId() || !id) {
        emit(f, request, "explicit_current_PID_root_Part_position_and_crossing_note_policy_required", false, false, 0);
        return;
    }
    if (crossingEditInFlight || !liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        collectNativeOrdinaryEditPending().any()) {
        emit(f, request, "native_mailbox_thread_and_resolved_pending_mutations_required", false, false, 0);
        return;
    }
    struct InFlight {
        InFlight() { crossingEditInFlight = true; }
        ~InFlight() { crossingEditInFlight = false; }
    } inFlight;

    size_t count = 0;
    bool stagingStarted = false;
    try {
        const auto host = (const unsigned char*)GetModuleHandleW(nullptr);
        p0_midi_split_policy::NotePolicySelector strategy;
        const MidiDynamicRef project(currentProjectOwned());
        auto reject = [&](const char* error) { emit(f, request, error, false, false, count); };
        if (!project.value || (uintptr_t)project.value != request.root) {
            reject("expected_active_split_root_mismatch"); return;
        }
        if (!stageProfile(host) || !p0_midi_split_policy::bindCrossingNoteSelector(host, request.policy, strategy)) {
            reject("exact_native_crossing_note_split_profile_required"); return;
        }

        const char* error = nullptr;
        auto history = checkedProjectHistory(project.value, &error);
        if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))
            || !rootIsSubmitOwner(project.value, history, host)) {
            reject(error ? error : "native_root_owned_ungrouped_history_required"); return;
        }
        auto oldTop = bridge_edit::top<Entry>(history);
        auto oldRedo = bridge_edit::redo<Entry>(history);
        MidiDynamicRef projectPin(nlPinProject(project.value)), historyPin(nlPinHistory(history, host));
        MidiDynamicRef previousPin(oldTop ? partLengthRetainHistoryEntry(oldTop) : nullptr);
        if (!projectPin.value || !historyPin.value || (oldTop && !previousPin.value)) {
            reject("exact_retained_split_history_boundary_required"); return;
        }
        NativeTransportState transport;
        auto preferences = readPartSplitPreferences(host);
        if (!preferences.known || !readNativeTransport(transport, &error) ) {
            reject("stable_split_preferences_and_readable_transport_required"); return;
        }

        std::array<uintptr_t,3> guarded{request.part, 0, 0};
        Frame before;
        if (!part_split::capture(project.value, request.part, host, before, guarded)) {
            reject(before.error ? before.error : "complete_before_split_frame_required"); return;
        }
        const auto* source = part_split::find(before, request.part);
        if (!source || source->target->path != request.path || !source->policyNotes) {
            reject("fresh_explicit_Part_path_and_identity_required"); return;
        }
        for (const auto& other : before.parts) {
            if (other.id != source->id && other.data == source->data) {
                reject("shared_source_Part_data_requires_separate_policy"); return;
            }
        }
        auto treeBefore = project_track_tree::capture(project.value);
        const auto* partNode = treeNode(treeBefore, source->id);
        const auto* trackNode = partNode ? treeNode(treeBefore, partNode->parent) : nullptr;
        if (!treeBefore.complete) { reject("fresh_concrete_MIDI_or_instrument_track_owner_required"); return; }
        if (!partNode || !trackNode) { reject("MIDI_part_or_its_track_not_in_project_track_tree"); return; }
        if (!partNode->nameKnown) { reject("MIDI_part_name_not_readable"); return; }
        if (!trackNode->track || !trackNode->type.verified || !trackNode->type.type) { reject("part_owner_track_type_unverified"); return; }
        if (strcmp(trackNode->type.type->kind, "native_midi_track_event")
             && strcmp(trackNode->type.type->kind, "native_instrument_track_event")) {
            reject("part_owner_is_not_a_MIDI_or_Instrument_track"); return;
        }
        const uintptr_t owner = trackNode->type.primary;
        const auto& target = *source->target;
        const auto sourcePrimary = source->id - 0x20;
        MidiDynamicRef partPin(nlPinPart(target.find.event, host));
        const auto lock = part_native_lock_state::capture((uintptr_t)host, source->id, nativeWindowContextRead);
        uintptr_t attributes = 0;
        if (!partPin.value || !lock.complete || lock.anyLocked ||
            !read(nativeWindowContextRead, sourcePrimary, 0x28, attributes) ||
            !note_expression_census::confirmedEmptyAttributes(
                note_native_attributes::capture(note_expression_census::read, nullptr, attributes, (uintptr_t)host)) ||
            !nativeContextOwner(target.find.parentContext, target.pc, owner, host)) {
            reject("concrete_unlocked_Part_without_opaque_attributes_and_exact_parent_required"); return;
        }

        project_part_repeat::Context window;
        struct WindowLifetime {
            project_part_repeat::Context& window;
            ~WindowLifetime() { window.clear(); }
        } windowLifetime{window};
        if (request.hwnd) {
            if (!nativeWindowContextBinary((uintptr_t)host) ||
                !project_part_selection::profile((uintptr_t)host, nativeWindowContextRead)
                || !repeat_recipient::profile((uintptr_t)host, nativeWindowContextRead)) {
                reject("exact_legacy_window_profile_required_for_supplied_window"); return;
            }
            window.b = (uintptr_t)host;
            window.hwnd = request.hwnd;
            window.project = project.value;
            window.project->addRef();
            window.primary = normalLeftPrimary(target.find.event, host);
            if ((uintptr_t)window.primary != sourcePrimary || !window.bindWindow()) {
                reject("supplied_legacy_window_does_not_bind_project_Part"); return;
            }
        }

        auto mapper = [&](double seconds) {
            return queryVerifiedNativeTimeRoundtrip(nullptr, timeSnapshotCandidateRead, (uintptr_t)target.pc,
                (uintptr_t)host, timeSnapshotCandidateImageSize(host), seconds, nativeTimeVerifiedCalls((uintptr_t)host));
        };
        const auto cut = mapper(request.seconds);
        const auto repeated = cut.available ? mapper(cut.seconds) : NativeTimeRoundtrip{};
        const double start = target.first.start.endpoint.scalar;
        const double end = target.first.end.endpoint.scalar;
        Partition expected;
        if (!cut.available || !repeated.available || repeated.seconds != cut.seconds ||
            cut.native != repeated.native || repeated.secondNative != repeated.native ||
            !(start < cut.seconds && cut.seconds < end) ||
            !plan(*source->policyNotes, cut.seconds, request.policy, expected)) {
            reject("strictly_interior_canonical_Part_cut_and_complete_note_projection_required"); return;
        }

        auto stableEnvironment = [&] {
            NativeTransportState now;
            return historyBoundary(project.value, history, oldTop, oldRedo) &&
                !collectNativeOrdinaryEditPending().any() &&
                samePartSplitPreferences(preferences, readPartSplitPreferences(host)) &&
                readNativeTransport(now, &error) && transportHeld(now,transport);
        };
        auto stableBefore = [&] {
            Frame after;
            return stableEnvironment() && part_split::capture(project.value, request.part, host, after, guarded)
                && part_split::same(before, after) && project_track_tree::same(treeBefore, project_track_tree::capture(project.value))
                && stableEnvironment();
        };

        if (!stableBefore()) {
            reject("split_target_project_history_or_transport_changed_before_staging"); return;
        }
        const uintptr_t commandOwner = trackCommandOwner(nativeWindowContextRead, (uintptr_t)target.pc, owner);
        if (!commandOwner) { reject("native_Split_track_container_and_context_owner_disagree"); return; }
        if (part_split::nlSerial == ~0ULL) { reject("split_native_receipt_serial_exhausted"); return; }
        wchar_t label[256]{};
        swprintf_s(label, L"Codex crossing Note Split %lu %llu %llu", GetCurrentProcessId(), id, ++part_split::nlSerial);
        auto& receipt = part_split::receipt;
        const auto armReceipt = [&](bool submitted) {
            part_split::clearReceipt();
            receipt.policyScoped = true;
            receipt.policySubmitted = submitted;
            receipt.requestId = id;
            receipt.guarded = guarded;
            receipt.project = request.root;
            receipt.history = (uintptr_t)history;
            receipt.part = request.part;
            receipt.previous = (uintptr_t)oldTop;
            receipt.projectRef = std::exchange(projectPin.value, nullptr);
            receipt.historyRef = std::exchange(historyPin.value, nullptr);
            receipt.partRef = std::exchange(partPin.value, nullptr);
            receipt.previousRef = std::exchange(previousPin.value, nullptr);
            receipt.before = std::move(before);
            receipt.unowned = true;
            wcscpy_s(receipt.label, label);
        };
        MidiDynamicRef aggregate(nullptr);
        DetachedPart left, right;
        auto stageFailed = [&](const char* why) {
            if (aggregate.value) std::exchange(aggregate.value, nullptr)->release();
            if (!stableBefore()) armReceipt(false);
            reject(why);
        };
        stagingStarted = true;
        void* leftRaw = nullptr;
        void* rightRaw = nullptr;
        const auto builder = (p0_midi_split_policy::DetachedPartBuilder)(host + p0_midi_split_policy::detachedPartBuilderRva);
        bool built = builder((void*)sourcePrimary, target.pc, cut.seconds, &strategy, &leftRaw, &rightRaw);
        bool leftOwned = ownDetached(leftRaw, sourcePrimary, host, left);
        bool rightOwned = rightRaw != leftRaw && ownDetached(rightRaw, sourcePrimary, host, right);
        // R22: "Split MIDI Controllers" on -> Cubase adds controller values at the cut; accept them (Notes exact,
        // planned controllers preserved, extras only at the cut) and report it.
        bool leftCutControllers = false, rightCutControllers = false;
        Notes sourceContent = expected.left;   // R33 (build 44): the source part content (both planned sides)
        sourceContent.insert(sourceContent.end(), expected.right.begin(), expected.right.end());
        if (!built || !leftOwned || !rightOwned || !observeDetached(left, *source, host, owner)
            || !observeDetached(right, *source, host, owner) || left.part.data == right.part.data ||
            !endpointsAndPayload(left.part, start, cut.seconds, expected.left, cut.seconds, preferences.controllers, leftCutControllers, &sourceContent)
            || !endpointsAndPayload(right.part, cut.seconds, end, expected.right, cut.seconds, preferences.controllers, rightCutControllers, &sourceContent)
            || !namesAndLock(left.part, host, partNode->name.c_str(), lock.rawFlags)
            || !namesAndLock(right.part, host, partNode->name.c_str(), lock.rawFlags)) {
            stageFailed("detached_Split_results_did_not_verify_requested_Note_policy"); return;
        }
        for (const auto& peer : before.parts) {
            if (peer.id == left.part.id || peer.id == right.part.id ||
                peer.data == left.part.data || peer.data == right.part.data) {
                stageFailed("detached_Split_result_identity_or_data_alias"); return;
            }
        }
        guarded[1] = left.part.id;
        guarded[2] = right.part.id;
        const std::array<StageCommand,3> expectedCommands{{
            {(uintptr_t)leftRaw, commandOwner, true},
            {(uintptr_t)rightRaw, commandOwner, true},
            {sourcePrimary, commandOwner, false},
        }};
        if (!stableBefore() || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&aggregate.value) != OK ||
            !aggregate.value || !pointer(nativeWindowContextRead, (uintptr_t)aggregate.value, 0, (uintptr_t)host + 0x61d3c30)
            || slot<Result(*)(void*, int)>(aggregate.value, 3)(aggregate.value, 0) != OK
            || !commands(aggregate.value, host, expectedCommands, 0)) {
            stageFailed("empty_native_mode_zero_aggregate_required"); return;
        }
        using Add = Result(*)(void*, void*, void*);
        auto verifyNextCommand = [&] {
            if (!commands(aggregate.value, host, expectedCommands, count + 1)) return false;
            ++count;
            return true;
        };
        auto add = [&](DetachedPart& part) -> const char* {
            if (slot<Add>(aggregate.value, 5)(aggregate.value, target.find.parentContext, part.original.value) != OK)
                return "native_Split_detached_Add_refused";
            // Add's qualified call consumes the original detached reference.
            // The separately queried generic reference protects readback.
            part.original.value = nullptr;
            return verifyNextCommand() ? nullptr : "native_Split_deferred_Add_queue_mismatch";
        };
        if (const char* why = add(left)) { stageFailed(why); return; }
        if (const char* why = add(right)) { stageFailed(why); return; }
        if (!stageExistingDelete(aggregate.value, target.find.parentContext, partPin.value, host)) {
            stageFailed("native_Split_source_Remove_refused"); return;
        }
        if (!verifyNextCommand()) { stageFailed("native_Split_deferred_Remove_queue_mismatch"); return; }
        if (!stableBefore() || !rootIsSubmitOwner(project.value, history, host)) {
            stageFailed("native_Split_project_or_history_changed_before_Submit"); return;
        }

        armReceipt(true);
        bridge_edit::submit(aggregate.value, project.value, label);
        const auto top = active(project.value) && checkedProjectHistory(project.value, &error) == history
            ? bridge_edit::top<Entry>(history) : nullptr;
        if (top && top != oldTop && partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, label)) {
            receipt.entryRef = partLengthRetainHistoryEntry(top);
            receipt.entry = (uintptr_t)top;
            receipt.applied = receipt.entryRef && active(project.value) &&
                checkedProjectHistory(project.value, &error) == history && bridge_edit::top<Entry>(history) == top
                && !bridge_edit::historyBusy(slot<Flag>(history,14)(history));
            receipt.unowned = !receipt.applied;
        }

        Frame after, afterAgain;
        const bool stableAfter = active(project.value) &&
            part_split::capture(project.value, request.part, host, after, guarded) &&
            part_split::capture(project.value, request.part, host, afterAgain, guarded) &&
            part_split::same(after, afterAgain) && active(project.value);
        const auto* l = stableAfter ? part_split::find(after, left.part.id) : nullptr;
        const auto* r = stableAfter ? part_split::find(after, right.part.id) : nullptr;
        const bool matches = l && r && changedOnlySource(receipt.before, after, request.part)
            && part_split::samePart(left.part, *l) && part_split::samePart(right.part, *r)
            && sameUntargetedTree(treeBefore, project_track_tree::capture(project.value), request.part, l->id, r->id)
            && namesAndLock(*l, host, partNode->name.c_str(), lock.rawFlags)
            && namesAndLock(*r, host, partNode->name.c_str(), lock.rawFlags);
        NativeTransportState now;
        const bool unchanged = readNativeTransport(now, &error) && transportHeld(now,transport) && samePartSplitPreferences(preferences, readPartSplitPreferences(host));
        receipt.applied = receipt.applied && part_split::pgHistoryOwned(project.value, history, true);
        receipt.unowned = !receipt.applied;
        receipt.verified = receipt.applied && matches && unchanged;
        receipt.afterComplete = stableAfter;
        if (stableAfter) receipt.after = std::move(after);

        emit(f, request, receipt.verified ? nullptr : "submitted_Split_history_or_independent_effect_unverified",
             true, receipt.applied, count, receipt.verified, cut.seconds, expected.crossings,
             matches ? part_split::find(receipt.after, left.part.id) : nullptr,
             matches ? part_split::find(receipt.after, right.part.id) : nullptr,
             leftCutControllers || rightCutControllers);
    } catch (const std::bad_alloc&) {
        const auto& receipt = part_split::receipt;
        const bool owned = receipt.policyScoped && receipt.requestId == id && receipt.applied;
        emit(f, request, stagingStarted ? "native_Split_snapshot_allocation_failed_recheck_original_request"
                                        : "native_Split_planning_allocation_failed",
             receipt.policyScoped && receipt.requestId == id && receipt.policySubmitted, owned, count);
    } catch (const std::length_error&) {
        const auto& receipt = part_split::receipt;
        const bool owned = receipt.policyScoped && receipt.requestId == id && receipt.applied;
        emit(f, request, "native_Split_snapshot_size_unrepresentable_recheck_original_request",
             receipt.policyScoped && receipt.requestId == id && receipt.policySubmitted, owned, count);
    }
}
}
