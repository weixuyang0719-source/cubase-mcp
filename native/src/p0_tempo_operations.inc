#include "bridge-edit-ambient.hpp"
#include "native-project-activation-core.hpp"
#include "tempo-scope-provider-candidate.inc"
#include "tempo-type-formal-stage-provider-candidate.inc"
#include "p0_tempo_profiles.hpp"

static NativeActivationPending collectNativeOrdinaryEditPending();

namespace p0_tempo {
enum class Action { Set, Fixed, Node, Curve, AddNode, DeleteNode };
struct Identity { unsigned pid = 0; uintptr_t root = 0; };
struct Request {
    Identity identity;
    bool hasBpm = false;
    bool hasCoordinate = false;
    bool seconds = false;
    double bpm = 0;
    double coordinate = 0;
    int curveType = -1;
    int index = -1;
    std::string part;
};

static bool parseScope(const char*& wire, Identity& identity) {
    if (!wire || strlen(wire) >= 4096 || strpbrk(wire, " \t\r\n")) return false;
    unsigned long long root = 0;
    int consumed = 0;
    if (sscanf(wire, "expected_pid=%u:expected_root=%llx%n", &identity.pid, &root, &consumed) != 2
            || !consumed || wire[consumed] != ':' || !identity.pid || !root) return false;
    char canonical[64];
    if (snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx", identity.pid, root) != consumed
            ||  compat_pins::compare(wire, canonical, consumed)) return false;
    identity.root = (uintptr_t)root;
    wire += consumed + 1;
    return *wire != 0;
}

static bool parseNumber(const std::string& field, double& out) {
    if (field.empty() || field.size() >= 64 || field.find_first_not_of("0123456789.+-Ee") != field.npos) return false;
    char* end = nullptr;
    out = strtod(field.c_str(), &end);
    return end == field.c_str() + field.size() && std::isfinite(out);
}

static bool parse(const char* wire, Action action, Request& request) {
    if (!parseScope(wire, request.identity)) return false;
    bool partPath = false, partId = false;
    for (const char* start = wire; *start;) {
        auto end = strchr(start, ':');
        if (!end) end = start + strlen(start);
        auto separator = (const char*)memchr(start, '=', end - start);
        if (!separator || separator == start || separator + 1 == end) return false;
        const std::string key(start, separator), value(separator + 1, end);
        if (key == "bpm" && action != Action::Curve && action != Action::DeleteNode) {
            if (request.hasBpm || !parseNumber(value, request.bpm) || request.bpm < 6 || request.bpm > 60000) return false;
            request.hasBpm = true;
        } else if ((key == "project_tick" || key == "seconds")
                   && (action == Action::Node || action == Action::AddNode || action == Action::DeleteNode)) {
            if (request.hasCoordinate || !parseNumber(value, request.coordinate)) return false;
            request.hasCoordinate = true;
            request.seconds = key == "seconds";
        } else if (key == "curve_type" && (action == Action::Node || action == Action::Curve || action == Action::AddNode)) {
            if (request.curveType >= 0) return false;
            if (value == (action == Action::Curve ? "0" : "jump")) request.curveType = 0;
            else if (value == (action == Action::Curve ? "1" : "ramp")) request.curveType = 1;
            else return false;
        } else if (key == "tempo_index" && action == Action::Curve) {
            double index = 0;
            if (request.index >= 0 || value.find_first_not_of("0123456789") != value.npos
                    || !parseNumber(value, index) || index < 0 || index >= 1024 || floor(index) != index) return false;
            request.index = (int)index;
        } else if ((key == "part_path" || key == "part_id") && action == Action::Curve) {
            bool& seen = (key == "part_path" ? partPath : partId);
            if (seen) return false;
            seen = true;
            if (!request.part.empty()) request.part += ':';
            request.part.append(start, end - start);
        } else return false;
        if (!*end) break;
        start = end + 1;
        if (!*start) return false;
    }
    if (action == Action::Node) return request.hasCoordinate && (request.hasBpm || request.curveType >= 0);
    if (action == Action::AddNode) return request.hasCoordinate && request.hasBpm && request.curveType >= 0;
    if (action == Action::DeleteNode) return request.hasCoordinate;
    if (action == Action::Curve) {
        MidiNoteReadArgument selector;
        return request.index >= 0 && request.curveType >= 0 && (partPath || partId)
            && midiNoteReadArgument(request.part.c_str(), &selector);
    }
    return request.hasBpm;
}

struct Snapshot {
    TempoNativeFrame nodes;
    uintptr_t map = 0;
    uintptr_t collection = 0;
    float fixedBpm = 0;
    unsigned char fixedMode = 0;
};

enum class MembershipDelta { None, Add, Delete };

struct EditPlan {
    bool fixed = false;
    bool changeBpm = false;
    int node = -1;
    int curveType = -1;
    float bpm = 0;
    MembershipDelta membership = MembershipDelta::None;
    double tick = 0;
    uintptr_t inserted = 0;
};

using Entry = void*(*)(void*);
using Flag = bool(*)(void*);
struct Origin {
    TempoMapOwnerFind map;
    ~Origin() { releaseTempoMapOwnerFind(map); }
};

static bool capture(const TempoMapOwnerFind& map, const unsigned char* host, Snapshot& snapshot) {
    if (!map.ok || !readableNative((void*)(map.map + tempoMapFastBpmOffset), 5)) return false;
    snapshot.map = map.map;
    snapshot.collection = map.collection;
    memcpy(&snapshot.fixedBpm, (const void*)(map.map + tempoMapFastBpmOffset), sizeof(snapshot.fixedBpm));
    memcpy(&snapshot.fixedMode, (const void*)(map.map + tempoMapFastModeOffset), sizeof(snapshot.fixedMode));
    return std::isfinite(snapshot.fixedBpm) && snapshot.fixedMode <= 1
        && captureTempoNativeFrame((BridgeUnknown*)map.generic, host, snapshot.nodes)
        && snapshot.nodes.owner == map.owner;
}

static bool fresh(uintptr_t root, const unsigned char* host, Snapshot& snapshot) {
    Origin origin{tempoMapFindOwner(host)};
    return origin.map.project == root && capture(origin.map, host, snapshot);
}

static float spb(float bpm) { return (float)(60.0 / (double)bpm); }

#include "p0_tempo_track_match.hpp"

static bool effect(const Snapshot& before, const Snapshot& after, const EditPlan& plan = {}) {
    if (!before.nodes.complete || !after.nodes.complete || before.map != after.map
            || before.collection != after.collection || before.fixedMode != after.fixedMode
            || after.fixedBpm != (plan.fixed ? plan.bpm : before.fixedBpm)
            || before.nodes.owner != after.nodes.owner) return false;
    if (plan.membership != MembershipDelta::None) return membershipEffect(before.nodes, after.nodes, plan);
    if (before.nodes.count != after.nodes.count) return false;
    for (int i = 0; i < before.nodes.count; ++i) {
        const auto& old = before.nodes.nodes[i];
        const auto& now = after.nodes.nodes[i];
        const float wanted = (i == plan.node && plan.changeBpm) ? spb(plan.bpm) : old.spbRaw;
        uint32_t bits = 0;
        memcpy(&bits, &wanted, sizeof(bits));
        const int type = (i == plan.node && plan.curveType >= 0) ? plan.curveType : old.curveType;
        if (!old.validPayload || !now.validPayload || old.primary != now.primary || old.generic != now.generic
                || old.positionNative != now.positionNative || bits != now.spbBits || now.curveType != type) return false;
    }
    return true;
}

static int findNode(const Snapshot& before, const Request& request, const unsigned char* host) {
    if (request.seconds && !nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)host)) return -1;
    auto calls = nativeTimeVerifiedCalls((uintptr_t)host);
    int found = -1;
    for (int i = 0; i < before.nodes.count; ++i) {
        const double tick = before.nodes.nodes[i].positionNative;
        const double point = request.seconds ? calls.toScalar((void*)before.map, tick) : tick;
        if (point != request.coordinate) continue;
        if (found >= 0) return -1;
        found = i;
    }
    return found;
}

static bool queue(BridgeUnknown* edit, void* command, const unsigned char* host) {
    if (!command) return false;
    using Queue = void(*)(void*, void*);
    ((Queue)(host + 0x3183740))((unsigned char*)edit - 0x10, command);
    return midiNoteTimeEditModeZero(edit, host);
}

static void* allocateCommand(const unsigned char* host, size_t bytes) {
    using Allocate = void*(*)(size_t);
    return ((Allocate)(host + 0x4ccb324))(bytes);
}

static bool stageFixed(BridgeUnknown* edit, uintptr_t owner, const unsigned char* host, double bpm) {
    if (!fixedTempoBinary(host)) return false;
    using Create = void*(*)(void*, void*, double);
    auto memory = allocateCommand(host, 0x38);
    return memory && queue(edit, ((Create)(host + 0x31df580))(memory, (void*)owner, bpm), host);
}

static bool stageNode(BridgeUnknown* edit, const TempoMapOwnerFind& map, const Snapshot& before,
                      const EditPlan& plan, const unsigned char* host) {
    const auto& node = before.nodes.nodes[plan.node];
    if ((plan.changeBpm && !nodeBpmBinary(host)) || (plan.curveType >= 0 && !tempoProviderCurveTypeBinary(host))) return false;
    TempoContextProviderInfo info;
    auto binding = acquireFreshTempoOwnerContextProvider((BridgeUnknown*)map.project, map.owner, host, info);
    if (binding.error || !binding.context || (uintptr_t)binding.generic != map.generic
            || info.roles.actualCollection != map.collection) {
        releaseTempoOwnerBinding(binding);
        return false;
    }
    // Stage the same command objects as the typed setters, with no direct-store fallback.
    bool staged = true;
    if (plan.changeBpm) {
        using Create = void*(*)(void*, void*, void*, float);
        auto memory = allocateCommand(host, 0x40);
        staged = memory && queue(edit, ((Create)(host + 0x31df420))(memory, (void*)node.primary,
                                                                   (void*)map.collection, plan.bpm), host);
    }
    if (staged && plan.curveType >= 0) {
        using Create = void*(*)(void*, void*, void*, int);
        auto memory = allocateCommand(host, 0x40);
        staged = memory && queue(edit, ((Create)(host + 0x31df660))(memory, (void*)node.primary,
                                                                   (void*)map.collection, plan.curveType), host);
    }
    releaseTempoOwnerBinding(binding);
    return staged;
}

struct ReleaseReceiptRef { void operator()(BridgeUnknown* ref) const { ref->release(); } };
using ReceiptRef = std::unique_ptr<BridgeUnknown, ReleaseReceiptRef>;

struct Receipt {
    bool valid = false;
    bool owned = false;
    bool verified = false;
    bool undoAttempted = false;
    Identity identity;
    EditPlan plan;
    unsigned long long request = 0;
    void* history = nullptr;
    void* entry = nullptr;
    void* previous = nullptr;
    ReceiptRef retainedProject, retainedPrevious, retainedEntry;
    // The shared history ownership projection copies a 256-unit label.
    wchar_t label[256]{};
    std::unique_ptr<Snapshot> before, after;
};

static void emitSnapshot(FILE* f, const Snapshot& snapshot) {
    fprintf(f, "{\"mode\":\"%s\",\"fixed_bpm\":%.9g,\"tempo_map\":", snapshot.fixedMode ? "fixed" : "track",
            (double)snapshot.fixedBpm);
    emitTempoNativeFrame(f, snapshot.nodes);
    fputc('}', f);
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void rejectDialog(FILE* f) {
    fputs("\"ok\":false,\"submitted\":false,\"requires_foreground_ui\":true,"
          "\"error\":\"tempo_value_dialog_owner_not_qualified\"}", f);
}
}

static p0_tempo::Receipt tempoCurveReceipt;
static void clearTempoCurveReceipt() { tempoCurveReceipt = {}; }

namespace p0_tempo {
static bool sameHistory(uintptr_t root, void* history, void* top, void* redo = nullptr, bool checkRedo = false) {
    auto* project = currentProjectOwned();
    const char* error = nullptr;
    const bool same = (uintptr_t)project == root && checkedProjectHistory(project, &error) == history
        && partLengthHistoryTransitionBinary(history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))
        && bridge_edit::top<Entry>(history) == top
        && (!checkRedo || bridge_edit::redo<Entry>(history) == redo);
    if (project) project->release();
    return same;
}

static void edit(FILE* f, unsigned long long requestId, const char* wire, Action action) {
    Request request;
    if (!parse(wire, action, request) || request.identity.pid != GetCurrentProcessId()) {
        refuse(f, "fresh_PID_root_and_valid_tempo_arguments_required"); return;
    }
    if (collectNativeOrdinaryEditPending().any()) { refuse(f, "finish_pending_receipts_before_tempo_edit"); return; }
    auto* host = (const unsigned char*)GetModuleHandleW(nullptr);
    Origin origin{tempoMapFindOwner(host)};
    if (!origin.map.ok || origin.map.project != request.identity.root) { refuse(f, "fresh_project_tempo_owner_required"); return; }
    auto* project = (BridgeUnknown*)origin.map.project;
    const char* error = nullptr;
    auto* history = checkedProjectHistory(project, &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        refuse(f, "typed_idle_project_history_required"); return;
    }
    void* previous = bridge_edit::top<Entry>(history);
    void* redo = bridge_edit::redo<Entry>(history);
    if (previous && !supportedHistoryEntry(previous)) { refuse(f, "unqualified_prior_history_entry"); return; }
    auto before = std::make_unique<Snapshot>();
    auto check = std::make_unique<Snapshot>();
    if (!capture(origin.map, host, *before)) { refuse(f, "complete_project_tempo_map_required"); return; }

    EditPlan plan;
    plan.bpm = (float)request.bpm;
    plan.fixed = action == Action::Fixed || (action == Action::Set && before->fixedMode == 1);
    if (plan.fixed) {
        if (before->fixedMode != 1) { refuse(f, "fixed_tempo_mode_required"); return; }
        plan.changeBpm = before->fixedBpm != plan.bpm;
    } else {
        if (action == Action::Set && before->nodes.count != 1) {
            refuse(f, "multiple_tempo_nodes_use_edit_tempo_node_with_position"); return;
        }
        plan.node = action == Action::Node ? findNode(*before, request, host) : action == Action::Set ? 0 : request.index;
        if (action == Action::Curve) {
            FreshPartTempoScope part;
            const bool match = acquireFreshPartTempoScopeProvider(request.part.c_str(), host, part)
                && part.project == project && part.tempoOwner == origin.map.owner;
            releaseFreshPartTempoScope(part);
            if (!match) { refuse(f, "fresh_part_and_project_tempo_owner_must_match"); return; }
        }
        if (plan.node < 0 || plan.node >= before->nodes.count) { refuse(f, "unique_existing_tempo_node_required"); return; }
        const auto& node = before->nodes.nodes[plan.node];
        plan.changeBpm = request.hasBpm && spb(plan.bpm) != node.spbRaw;
        if (plan.changeBpm && spb(node.bpmDerived) != node.spbRaw) {
            refuse(f, "current_tempo_bpm_does_not_roundtrip_for_exact_native_undo"); return;
        }
        if (request.curveType != node.curveType) plan.curveType = request.curveType;
    }
    if (!fresh(request.identity.root, host, *check) || !effect(*before, *check)
            || !sameHistory(request.identity.root, history, previous, redo, true)) {
        refuse(f, "tempo_owner_payload_or_history_changed_before_staging"); return;
    }
    if (!plan.changeBpm && plan.curveType < 0) {
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f);
        emitSnapshot(f, *check);
        fputc('}', f);
        return;
    }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* aggregate = nullptr;
    if (!liveBroker || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&aggregate) != OK
            || !aggregate || tempoVtableRvaAt(host, (uintptr_t)aggregate, 0) != 0x61d3c30) {
        if (aggregate) aggregate->release();
        refuse(f, "qualified_edit_aggregate_required"); return;
    }
    auto release = [](BridgeUnknown* object) { object->release(); };
    std::unique_ptr<BridgeUnknown, decltype(release)> heldAggregate(aggregate, release);
    if (!tempoQueueBinary(host) || slot<Mode>(aggregate, 3)(aggregate, 0) != OK
            || !midiNoteTimeEditModeZero(aggregate, host)) {
        refuse(f, "mode_zero_aggregate_required"); return;
    }
    const bool staged = plan.fixed ? stageFixed(aggregate, origin.map.owner, host, request.bpm)
                                   : stageNode(aggregate, origin.map, *before, plan, host);
    const bool unchanged = fresh(request.identity.root, host, *check) && effect(*before, *check)
        && sameHistory(request.identity.root, history, previous, redo, true);
    if (!staged || !unchanged) { refuse(f, "tempo_native_stage_or_precommit_verification_failed"); return; }

    auto& receipt = tempoCurveReceipt;
    swprintf_s(receipt.label, L"Codex tempo edit %u %llu", request.identity.pid, requestId);
    bridge_edit::submit(aggregate, project, receipt.label);
    void* top = bridge_edit::top<Entry>(history);
    const bool read = fresh(request.identity.root, host, *check);
    const bool owned = top && top != previous && sameHistory(request.identity.root, history, top)
        && supportedHistoryEntry(top) && partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, receipt.label);
    const bool verified = read && effect(*before, *check, plan);
    receipt.valid = true;
    receipt.owned = owned;
    receipt.verified = owned && verified;
    receipt.identity = request.identity;
    receipt.plan = plan;
    receipt.request = requestId;
    receipt.history = history;
    receipt.entry = top;
    receipt.previous = previous;
    receipt.before = std::move(before);
    if (read) receipt.after = std::move(check);

    const float beforeBpm = plan.fixed ? receipt.before->fixedBpm : receipt.before->nodes.nodes[plan.node].bpmDerived;
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_aggregate_submitted\":true,\"history_ownership\":%s,"
               "\"effect_verified\":%s,\"independent_readback\":%s,\"undo_available\":%s,\"retain_available\":%s,"
               "\"expected_root\":\"%llx\",\"mutation_request_id\":\"%llu\",\"requires_foreground_ui\":false,"
               "\"before_bpm\":%.9g,\"before\":", receipt.verified ? "true" : "false", owned ? "true" : "false",
            verified ? "true" : "false", read ? "true" : "false", owned && read ? "true" : "false",
            receipt.verified ? "true" : "false", (unsigned long long)request.identity.root, requestId, (double)beforeBpm);
    emitSnapshot(f, *receipt.before);
    fputs(",\"after\":", f);
    if (read) emitSnapshot(f, *receipt.after); else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, receipt.verified ? nullptr : "tempo_submit_effect_or_history_unverified");
    fputc('}', f);
}

static bool parseControl(const char* wire, Identity& identity, unsigned long long& requestId, bool acknowledgment) {
    if (!parseScope(wire, identity) || identity.pid != GetCurrentProcessId()
            || sscanf(wire, "mutation_request_id=%llu", &requestId) != 1 || !requestId) return false;
    char canonical[96];
    snprintf(canonical, sizeof(canonical), "mutation_request_id=%llu%s", requestId,
             acknowledgment ? ":acknowledge_unknown_effect=1" : "");
    return !strcmp(wire, canonical);
}

static bool matchesReceipt(const Identity& identity, unsigned long long requestId) {
    const auto& receipt = tempoCurveReceipt;
    return receipt.valid && receipt.request == requestId && receipt.identity.pid == identity.pid
        && receipt.identity.root == identity.root;
}

static bool activeProject(const Identity& identity) {
    auto project = currentProjectOwned();
    const bool active = (uintptr_t)project == identity.root;
    if (project) project->release();
    return active;
}

static void control(FILE* f, const char* wire, bool retain) {
    Identity identity;
    unsigned long long requestId = 0;
    if (!parseControl(wire, identity, requestId, false)) {
        refuse(f, "explicit_PID_root_and_tempo_mutation_request_required"); return;
    }
    auto& receipt = tempoCurveReceipt;
    if (!matchesReceipt(identity, requestId) || !receipt.owned || receipt.undoAttempted) {
        refuse(f, "matching_owned_tempo_receipt_required"); return;
    }
    if (!activeProject(identity)) { refuse(f, "tempo_receipt_project_is_no_longer_active"); return; }
    if (retain) {
        if (!receipt.verified) { refuse(f, "verified_tempo_effect_required_for_retain"); return; }
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,"
                   "\"mutation_request_id\":\"%llu\",\"undo_owner\":{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
                requestId, (unsigned long long)identity.root, (unsigned long long)(uintptr_t)receipt.history,
                (unsigned long long)(uintptr_t)receipt.entry);
        emitRenameWideJson(f, receipt.label);
        fputs("}}", f);
        clearTempoCurveReceipt();
        return;
    }

    auto current = std::make_unique<Snapshot>();
    auto* host = (const unsigned char*)GetModuleHandleW(nullptr);
    const auto ownsTop = [&] {
        return sameHistory(identity.root, receipt.history, receipt.entry) && partLengthHistoryEntryState(receipt.entry, 1)
            && ownedHistoryLabel(receipt.entry, receipt.label);
    };
    if (!receipt.after || !ownsTop() || !fresh(identity.root, host, *current) || !effect(*receipt.after, *current)
            || !ownsTop()) { refuse(f, "tempo_after_frame_or_native_history_changed_no_Undo"); return; }
    receipt.undoAttempted = true;
    const bool invoked = bridge_edit::step<Flag>(receipt.history,5);
    const bool restored = invoked && fresh(identity.root, host, *current) && effect(*receipt.before, *current)
        && sameHistory(identity.root, receipt.history, receipt.previous, receipt.entry, true)
        && partLengthHistoryEntryState(receipt.entry, 2);
    fprintf(f, "\"ok\":%s,\"native_undo_called\":true,\"native_undo_verified\":%s,"
               "\"full_tempo_nodes_restored\":%s,\"mutation_request_id\":\"%llu\"}",
            restored ? "true" : "false", restored ? "true" : "false", restored ? "true" : "false", requestId);
    if (restored) clearTempoCurveReceipt();
}

static void acknowledge(FILE* f, const char* wire) {
    Identity identity;
    unsigned long long requestId = 0;
    auto& receipt = tempoCurveReceipt;
    if (!parseControl(wire, identity, requestId, true) || !matchesReceipt(identity, requestId)
            || (receipt.verified && !receipt.undoAttempted) || !activeProject(identity)) {
        refuse(f, "explicit_acknowledgment_and_matching_unresolved_tempo_receipt_required"); return;
    }
    auto* host = (const unsigned char*)GetModuleHandleW(nullptr);
    auto current = std::make_unique<Snapshot>();
    auto check = std::make_unique<Snapshot>();
    bool stable = fresh(identity.root, host, *current) && fresh(identity.root, host, *check) && effect(*current, *check);
    if (!activeProject(identity)) { refuse(f, "tempo_receipt_project_changed_during_acknowledgment"); return; }
    const char* state = "unknown";
    if (stable) {
        state = effect(*receipt.before, *current) ? "before_matches"
              : effect(*receipt.before, *current, receipt.plan) ? "requested_tempo_matches" : "different";
    }
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,"
               "\"project_content_changed\":false,\"history_command_called\":false,\"current_frame_state\":\"%s\","
               "\"mutation_request_id\":\"%llu\",\"current\":", state, requestId);
    if (stable) emitSnapshot(f, *current); else fputs("null", f);
    fputc('}', f);
    clearTempoCurveReceipt();
}
}
