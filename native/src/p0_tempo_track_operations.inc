#include "bridge-edit-ambient.hpp"
#include "p0_tempo_track_profiles.hpp"

namespace p0_tempo {
using p0_time_signature::Ref;

static bool sortedMemberAnchors(const TempoNativeFrame& map) {
    if (!map.complete || map.count <= 0 || map.count > TEMPO_MAP_NODE_CAP) return false;
    for (int i = 0; i < map.count; ++i) {
        const auto& node = map.nodes[i];
        if (!node.validPayload || !std::isfinite(node.positionNative)
                || (i && !(map.nodes[i - 1].positionNative < node.positionNative))) return false;
    }
    return true;
}

static const char* planInsert(const Snapshot& before, double tick, const Request& request, EditPlan& plan) {
    if (!sortedMemberAnchors(before.nodes)) return "strictly_ordered_complete_native_tempo_map_required";
    if (!std::isfinite(tick) || tick <= before.nodes.nodes[0].positionNative) return "insert_tempo_node_after_initial_anchor";
    if (before.nodes.count == TEMPO_MAP_NODE_CAP) return "complete_tempo_reader_capacity_reached";

    // MTempoTrackNode's typed setter at 0x31dd086 treats smaller distances
    // as editing an existing event. Avoid silently taking that branch.
    constexpr double existingEventDistance = 0.0001;
    int index = before.nodes.count;
    for (int i = 0; i < before.nodes.count; ++i) {
        const double oldTick = before.nodes.nodes[i].positionNative;
        if (std::fabs(oldTick - tick) < existingEventDistance) return "tempo_node_already_exists_at_requested_position";
        if (index == before.nodes.count && oldTick > tick) index = i;
    }
    plan.membership = MembershipDelta::Add;
    plan.node = index;
    plan.tick = tick;
    plan.bpm = (float)request.bpm;
    plan.curveType = request.curveType;
    return nullptr;
}

static const char* planErase(const Snapshot& before, int node, EditPlan& plan) {
    if (!sortedMemberAnchors(before.nodes)) return "strictly_ordered_complete_native_tempo_map_required";
    if (node < 0 || node >= before.nodes.count) return "unique_existing_tempo_node_required";
    if (node == 0) return "initial_tempo_node_must_be_preserved";
    plan.membership = MembershipDelta::Delete;
    plan.node = node;
    plan.tick = before.nodes.nodes[node].positionNative;
    return nullptr;
}

static bool resolveInsertionTick(const Snapshot& before, const Request& request, const unsigned char* host, double& tick) {
    tick = request.coordinate;
    if (!request.seconds) return std::isfinite(tick);
    if (!nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)host)) return false;
    auto mapper = nativeTimeVerifiedCalls((uintptr_t)host);
    tick = mapper.fromScalar((void*)before.map, request.coordinate);
    if (!std::isfinite(tick)) return false;
    const double seconds = mapper.toScalar((void*)before.map, tick);
    return std::isfinite(seconds)
        && std::fabs(seconds - request.coordinate) <= 1e-10 * (std::max)(1.0, std::fabs(request.coordinate));
}

struct BoundTempoOwner {
    TempoOwnerContextBinding binding;
    ~BoundTempoOwner() { releaseTempoOwnerBinding(binding); }
};

static Ref makeMembershipCommand(const Snapshot& before, EditPlan& plan, const unsigned char* host) {
    const bool add = plan.membership == MembershipDelta::Add;
    auto collection = (void*)before.collection;
    auto event = (BridgeUnknown*)before.nodes.nodes[add ? 0 : plan.node].primary;
    Ref detached;
    if (add) {
        using MakeEvent = BridgeUnknown*(*)(void*, double, float, int);
        auto memory = allocateCommand(host, 0x68);
        if (!memory) return {};
        detached.reset(((MakeEvent)(host + 0x31db940))(memory, plan.tick, plan.bpm, plan.curveType));
        void* genericTable = nullptr;
        void* tempoTable = nullptr;
        TempoNativeNode payload;
        if (!detached || detached.get() != memory || !p0_time_signature::vtableMatches(detached.get(), host + tempoMapNodePrimaryVtableRva)
                || !nativePointerAt(detached.get(), 0x20, &genericTable) || genericTable != host + tempoMapNodeGenericVtableRva
                || !nativePointerAt(detached.get(), 0x40, &tempoTable) || tempoTable != host + tempoMapNodeIfaceVtableRva
                || !decodeTempoNativeNodePayload((unsigned char*)detached.get() + 0x48, 28, payload)
                || payload.positionNative != plan.tick || payload.spbRaw != spb(plan.bpm)
                || payload.curveType != plan.curveType) return {};
        event = detached.get();
    }

    using MakeCommand = BridgeUnknown*(*)(void*, void*, void*, bool);
    auto memory = allocateCommand(host, 0x38);
    if (!memory) return {};
    const uintptr_t ctor = add ? 0x316e980 : 0x316ebc0;
    Ref command(((MakeCommand)(host + ctor))(memory, event, collection, true));
    if (!command) return {};
    if (add) plan.inserted = (uintptr_t)detached.release();
    return command;
}

static bool membershipCommandMatches(BridgeUnknown* command, const Snapshot& before, const EditPlan& plan,
                                     const unsigned char* host) {
    const bool add = plan.membership == MembershipDelta::Add;
    const uintptr_t target = add ? plan.inserted : before.nodes.nodes[plan.node].primary;
    uintptr_t actual = 0, collection = 0;
    uint16_t flags = 0;
    return p0_time_signature::vtableMatches(command, host + (add ? 0x6002678 : 0x61d1608))
        && p0_time_signature::read(command, 0x28, actual) && actual == target
        && p0_time_signature::read(command, 0x30, collection) && collection == before.collection
        && p0_time_signature::read(command, 0x20, flags) && flags == 1;
}

static void emitMembershipResult(FILE* f, Action action, const Request& request, bool independent) {
    const auto& receipt = tempoCurveReceipt;
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_aggregate_submitted\":true,"
               "\"history_ownership\":%s,\"effect_verified\":%s,\"independent_readback\":%s,"
               "\"result_unknown\":%s,\"undo_available\":%s,\"retain_available\":%s,"
               "\"requires_foreground_ui\":false,\"semantic_action\":\"%s\",\"expected_root\":\"%llx\","
               "\"mutation_request_id\":\"%llu\",\"resolved_project_tick\":%.17g,\"input_position_basis\":\"%s\",\"before\":",
            receipt.verified ? "true" : "false", receipt.owned ? "true" : "false", receipt.verified ? "true" : "false",
            independent ? "true" : "false", receipt.verified ? "false" : "true", receipt.owned && independent ? "true" : "false",
            receipt.verified ? "true" : "false", action == Action::AddNode ? "add" : "delete",
            (unsigned long long)request.identity.root, receipt.request, receipt.plan.tick,
            request.seconds ? "seconds_on_pre_edit_tempo_map" : "project_tick");
    emitSnapshot(f, *receipt.before);
    fputs(",\"after\":", f);
    if (independent) emitSnapshot(f, *receipt.after); else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, receipt.verified ? nullptr : "tempo_membership_submit_effect_or_history_unverified");
    fputc('}', f);
}

static void editMembership(FILE* f, unsigned long long requestId, const char* wire, Action action) {
    Request request;
    if (!requestId || !parse(wire, action, request) || request.identity.pid != GetCurrentProcessId()) {
        refuse(f, "current_PID_root_and_valid_tempo_membership_arguments_required"); return;
    }
    if (!liveBroker) { refuse(f, "native_tempo_project_broker_unavailable"); return; }
    if (collectNativeOrdinaryEditPending().any()) { refuse(f, "finish_pending_receipts_before_tempo_edit"); return; }
    const bool add = action == Action::AddNode;
    const auto host = (const unsigned char*)GetModuleHandleW(nullptr);
    if (!host || !p0_time_signature::codePins(host, p0_time_signature::commonCode)
            || !p0_time_signature::slotPins(host, p0_time_signature::commonSlots)
            || !(add ? addTempoMemberBinary(host) : deleteTempoMemberBinary(host))) {
        refuse(f, "native_tempo_membership_profile_mismatch"); return;
    }
    Origin origin{tempoMapFindOwner(host)};
    if (!origin.map.ok || origin.map.project != request.identity.root) {
        refuse(f, "fresh_project_tempo_owner_required"); return;
    }
    auto project = (BridgeUnknown*)origin.map.project;
    const char* error = nullptr;
    auto history = checkedProjectHistory(project, &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        refuse(f, "idle_supported_native_history_required"); return;
    }
    auto canonical = p0_time_signature::qualifiedSubmitProject(project, history, host);
    if (!canonical) { refuse(f, "scoped_native_MRoot_submit_history_required"); return; }
    void* prior = bridge_edit::top<Entry>(history);
    void* redo = bridge_edit::redo<Entry>(history);
    ReceiptRef previous(prior ? partLengthRetainHistoryEntry(prior) : nullptr);
    if (prior && !previous) { refuse(f, "previous_native_history_entry_unavailable"); return; }

    auto before = std::make_unique<Snapshot>();
    auto observed = std::make_unique<Snapshot>();
    if (!capture(origin.map, host, *before) || !sortedMemberAnchors(before->nodes)) {
        refuse(f, "strictly_ordered_complete_native_tempo_map_required"); return;
    }
    EditPlan plan;
    if (add) {
        double tick = 0;
        if (!resolveInsertionTick(*before, request, host, tick)) {
            refuse(f, "tempo_insertion_coordinate_does_not_roundtrip_on_current_map"); return;
        }
        error = planInsert(*before, tick, request, plan);
    } else {
        error = planErase(*before, findNode(*before, request, host), plan);
    }
    if (error) { refuse(f, error); return; }

    Ref target;
    if (!add) {
        const auto& event = before->nodes.nodes[plan.node];
        target.reset(normalLeftPrimary((BridgeUnknown*)event.generic, host));
        uint32_t flags = 0;
        if ((uintptr_t)target.get() != event.primary || !p0_time_signature::read(target.get(), 0x30, flags) || (flags & 8)) {
            refuse(f, "ordinary_noninitial_native_tempo_node_required"); return;
        }
    }
    TempoContextProviderInfo info;
    BoundTempoOwner owner{acquireFreshTempoOwnerContextProvider(project, origin.map.owner, host, info)};
    if (owner.binding.error || !owner.binding.context || (uintptr_t)owner.binding.generic != origin.map.generic
            || info.roles.actualCollection != origin.map.collection) {
        refuse(f, "typed_tempo_owner_and_collection_context_required"); return;
    }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* raw = nullptr;
    const auto status = slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&raw);
    Ref editView(raw);
    if (status != OK || !p0_time_signature::vtableMatches(editView.get(), host + 0x61d3c30)
            || slot<Mode>(editView.get(), 3)(editView.get(), 0) != OK) {
        refuse(f, "supported_mode_zero_edit_aggregate_required"); return;
    }
    Ref editPrimary(normalLeftPrimary(editView.get(), host));
    if (!p0_time_signature::privateAggregate(editPrimary.get(), editView.get(), host, 0)
            || !fresh(request.identity.root, host, *observed) || !effect(*before, *observed)
            || !sameHistory(request.identity.root, history, prior, redo, true)) {
        refuse(f, "tempo_membership_aggregate_or_before_frame_unqualified"); return;
    }

    auto command = makeMembershipCommand(*before, plan, host);
    if (!membershipCommandMatches(command.get(), *before, plan, host)) {
        refuse(f, "native_tempo_membership_command_construction_failed"); return;
    }
    auto group = p0_time_signature::commandGroup(std::move(command), host);
    if (!group || !fresh(request.identity.root, host, *observed) || !effect(*before, *observed)
            || !sameHistory(request.identity.root, history, prior, redo, true)
            || !p0_time_signature::privateAggregate(editPrimary.get(), editView.get(), host, 0)) {
        refuse(f, "tempo_membership_command_queue_or_precommit_guard_failed"); return;
    }

    auto& receipt = tempoCurveReceipt;
    receipt.valid = true;
    receipt.identity = request.identity;
    receipt.plan = plan;
    receipt.request = requestId;
    receipt.history = history;
    receipt.previous = prior;
    project->addRef();
    receipt.retainedProject.reset(project);
    receipt.retainedPrevious = std::move(previous);
    receipt.before = std::move(before);
    swprintf_s(receipt.label, L"Codex tempo edit %u %llu", request.identity.pid, requestId);

    auto privateState = (unsigned char*)editPrimary.get();
    auto groupPointer = group.release();
    const int modeMirror = 0;
    memcpy(privateState + 0x24, &modeMirror, sizeof(modeMirror));
    memcpy(privateState + 0x28, &groupPointer, sizeof(groupPointer));
    bridge_edit::submit(editView.get(), project, receipt.label);

    const bool readback = fresh(request.identity.root, host, *observed);
    if (tnSame(project, history) && partLengthHistoryTransitionBinary(history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        auto top = bridge_edit::top<Entry>(history);
        if (top && top != prior && partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, receipt.label)) {
            receipt.retainedEntry.reset(partLengthRetainHistoryEntry(top));
        }
    }
    receipt.entry = receipt.retainedEntry.get();
    receipt.owned = bool(receipt.retainedEntry);
    receipt.verified = receipt.owned && readback && effect(*receipt.before, *observed, plan);
    if (readback) receipt.after = std::move(observed);
    emitMembershipResult(f, action, request, readback);
}
}

