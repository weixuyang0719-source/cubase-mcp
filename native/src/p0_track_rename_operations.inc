#include "bridge-edit-ambient.hpp"
#include "folder-sidecar-role.hpp"
#include "native-project-activation-core.hpp"
#include "p0_track_rename_profiles.hpp"

static NativeActivationPending collectNativeOrdinaryEditPending();

namespace p0_track_rename {
struct Identity { unsigned pid = 0; uintptr_t root = 0; };
struct Request { Identity identity; uintptr_t track = 0; wchar_t name[256]{}; };
enum class Control { Retain, Undo, Acknowledge };

static bool parseScope(const char*& wire, Identity& identity) {
    if (!wire || strlen(wire) >= 4096 || strpbrk(wire, " \t\r\n")) return false;
    unsigned long long root = 0;
    int used = 0;
    if (sscanf(wire, "expected_pid=%u:expected_root=%llx%n", &identity.pid, &root, &used) != 2
            || !used || wire[used] != ':' || !identity.pid || !root) return false;
    char canonical[72]{};
    if (snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx", identity.pid, root) != used
            ||  compat_pins::compare(wire, canonical, used)) return false;
    identity.root = (uintptr_t)root;
    wire += used + 1;
    return *wire;
}

static bool parse(const char* wire, Request& request) {
    if (!parseScope(wire, request.identity)) return false;
    unsigned long long target = 0;
    int used = 0;
    if (sscanf(wire, "track_ref=%llx:new_name_utf8_hex=%n", &target, &used) != 1 || !used || !target) return false;
    char canonical[80]{};
    if (snprintf(canonical, sizeof(canonical), "track_ref=%llx:new_name_utf8_hex=", target) != used
            ||  compat_pins::compare(wire, canonical, used) || !tnHexName(wire + used, strlen(wire + used), request.name)) return false;
    request.track = (uintptr_t)target;
    return true;
}

static bool parseControl(const char* wire, Identity& identity, unsigned long long& mutation, Control control) {
    if (!parseScope(wire, identity) || sscanf(wire, "mutation_request_id=%llu", &mutation) != 1 || !mutation) return false;
    char canonical[88]{};
    snprintf(canonical, sizeof(canonical), "mutation_request_id=%llu%s", mutation,
             control == Control::Acknowledge ? ":acknowledge_unknown_effect=1" : "");
    return !strcmp(wire, canonical);
}

struct Release { void operator()(BridgeUnknown* ref) const { ref->release(); } };
using Ref = std::unique_ptr<BridgeUnknown, Release>;
static Ref query(BridgeUnknown* source, const unsigned char* iid) {
    BridgeUnknown* result = nullptr;
    const auto status = source->query(iid, (void**)&result);
    Ref owned(result);
    if (status != OK) owned.reset();
    return owned;
}
using Tree = project_track_tree::Frame;
using Node = project_track_tree::Node;

static const Node* find(const Tree& tree, uintptr_t ref) {
    const Node* found = nullptr;
    for (const auto& node : tree.nodes) {
        if (node.id != ref) continue;
        if (found) return nullptr;
        found = &node;
    }
    return found;
}

// Build 47 (executor ask 2): eligibility by the rename METHOD, not by a list of five track classes. Every track-compatible
// node whose generic vtable slot 11 is the shared generic SetName (0x31a8710; static: the MIDI / Instrument / Audio /
// Group-FX classes AND the Marker 0x60a2bb0 and Ruler 0x62cdcf8 generic vtables all hold it) is renamed through the same
// queued edit; the Folder keeps its own SetName (0x32256e0, folder generic vt only) and its sidecar pair handling. A
// track whose slot 11 is neither is refused by name (track_kind_has_no_known_rename_method), not as a stale snapshot.
static constexpr uintptr_t kGenericSetName = 0x31a8710, kFolderSetName = 0x32256e0, kFolderGeneric = 0x61e5e68;
static uintptr_t setNameRva(const unsigned char* image, uintptr_t vt) {
    void* fn = nullptr;
    if (!vt || !nativePointerAt((void*)vt, 11 * 8, &fn) || !fn) return 0;
    return (uintptr_t)fn - (uintptr_t)image;
}
// R65 (build 48): the method decides eligibility (looser than Cubase's UI, never tighter). The UI rename is confirmed
// only for these generic classes (MIDI, Instrument, Audio, Group/FX, Folder); every other kind says "unknown".
static const char* uiOffersRename(uintptr_t vtRva) {
    return vtRva == 0x5f419b0 || vtRva == 0x5fbfeb0 || vtRva == 0x5fa2908 || vtRva == 0x61e3fd8 || vtRva == 0x61e5e68 ? "confirmed" : "unknown";
}
static bool eligibleVtable(const unsigned char* image, uintptr_t vt) {
    const auto fn = setNameRva(image, vt);
    return fn == kGenericSetName || (fn == kFolderSetName && vt - (uintptr_t)image == kFolderGeneric);
}

static std::vector<const Node*> ancestry(const Tree& tree, uintptr_t target) {
    if (!tree.complete) return {};
    const auto* node = find(tree, target);
    if (!node || !node->nameKnown || !node->track || node->path.empty()) return {};
    std::vector<const Node*> result(node->path.size() + 1);
    for (size_t length = node->path.size(); length; --length) {
        if (!node || !node->track || node->path.size() != length) return {};
        result[length] = node;
        const auto* parent = find(tree, node->parent);
        if (!parent || parent->path.size() + 1 != length
                || !std::equal(parent->path.begin(), parent->path.end(), node->path.begin())) return {};
        node = parent;
    }
    if (node->parent || node->track || !node->path.empty()) return {};
    result[0] = node;
    return result;
}

struct Snapshot { Tree tree; uintptr_t pair = 0; std::wstring pairName; const char* error = nullptr; uintptr_t vtRva = 0; };

static bool capture(BridgeUnknown* project, const unsigned char* image, uintptr_t target, Snapshot& out) {
    out = {};
    out.tree = project_track_tree::captureTracksIteratively(project, true);
    // Build 47 (ask 3): each reason has its own name; only a real tree failure is "fresh_*".
    if (!out.tree.complete) { out.error = "fresh_formal_track_and_name_snapshot_required"; return false; }
    const auto* row = find(out.tree, target);
    if (!row) { out.error = "track_ref_not_in_project_track_tree"; return false; }
    if (!row->track) { out.error = "track_ref_is_not_a_track"; return false; }
    if (!row->nameKnown) { out.error = "track_name_not_readable"; return false; }
    auto route = ancestry(out.tree, target);
    if (route.empty()) { out.error = "track_ancestry_not_resolvable"; return false; }
    const auto& node = *route.back();
    const auto vtable = node.vt - (uintptr_t)image;
    out.vtRva = vtable;
    if (!eligibleVtable(image, node.vt)) { out.error = "track_kind_has_no_known_rename_method"; return false; }
    if (vtable != kFolderGeneric) return true;

    out.error = "folder_sidecar_pair_unverified";
    void* pair = nullptr;
    if (!nativePointerAt((void*)target, 0x1b8, &pair)) return false;
    if (!pair) { out.error = nullptr; return true; }
    const auto primary = (uintptr_t)pair;
    const auto generic = primary + 0x20;
    const auto sidecar = folder_sidecar::inspect((uintptr_t)image, primary, generic, nativeWindowContextRead);
    if (!sidecar.verified || (sidecar.folderData ? sidecar.ownerUI != target - 0x20 : !sidecar.empty)) return false;
    for (const auto& row : out.tree.nodes) {
        if (row.id == primary || row.id == generic || row.type.primary == primary) return false;
        if (row.id != target && row.vt == (uintptr_t)(image + 0x61e5e68)) {
            void* peer = nullptr;
            if (!nativePointerAt((void*)row.id, 0x1b8, &peer) || peer == pair) return false;
        }
    }
    wchar_t name[256]{};
    if (!copiedEventName((BridgeUnknown*)generic, name)) return false;
    out.pair = primary;
    out.pairName = name;
    out.error = nullptr;
    return true;
}

static bool same(const Snapshot& a, const Snapshot& b) {
    return a.pair == b.pair && a.pairName == b.pairName && project_track_tree::same(a.tree, b.tree);
}

static bool effect(const Snapshot& before, const Snapshot& after, uintptr_t target, const wchar_t* newName) {
    if (before.pair != after.pair || after.pairName != (before.pair ? newName : L"")) return false;
    auto projection = before.tree;
    for (auto& row : projection.nodes) {
        if (row.id == target) {
            row.name = newName;
            return project_track_tree::same(projection, after.tree);
        }
    }
    return false;
}

using Context = BridgeUnknown*(*)(void*, void*);
using Entry = void*(*)(void*);
using Flag = bool(*)(void*);

static bool parentContext(BridgeUnknown* context, uintptr_t owner, const unsigned char* image) {
    if (!context || !owner || !vtableMatches(context, image + 0x61d4e90)
            || !slotMatches(context, 3, image + 0x31952f0)) return false;
    Ref primary(normalLeftPrimary(context, image));
    void* object = nullptr;
    void* collection = nullptr;
    void* parentCollection = nullptr;
    return primary && (uintptr_t)primary.get() + 0xe0 == (uintptr_t)context
        && vtableMatches(primary.get(), image + 0x61d4d78) && slotMatches(primary.get(), 26, image + 0x1b72c50)
        && nativePointerAt(primary.get(), 0x28, &object) && (uintptr_t)object == owner
        && (slotMatches((BridgeUnknown*)owner, 70, image + 0x31baef0) || slotMatches((BridgeUnknown*)owner, 70, image + 0x31eb980))
        && nativePointerAt((void*)owner, 0x58, &parentCollection) && parentCollection
        && nativePointerAt(primary.get(), 0x30, &collection) && collection == parentCollection;
}

static Ref child(BridgeUnknown* parent, unsigned index) {
    using Iter = BridgeUnknown*(*)(void*);
    using End = bool(*)(void*);
    using Next = BridgeUnknown*(*)(void*);
    Ref iterator(slot<Iter>(parent, 28)(parent));
    if (!iterator) return {};
    for (unsigned i = 0; i <= index && !slot<End>(iterator.get(), 4)(iterator.get()); ++i) {
        auto event = slot<Next>(iterator.get(), 3)(iterator.get());
        if (!event) return {};
        if (i == index) return query(event, genericEventID);
    }
    return {};
}

struct Target { Ref event; Ref parent; };
static Target resolve(BridgeUnknown* project, const Tree& tree, uintptr_t track, const unsigned char* image) {
    const auto route = ancestry(tree, track);
    if (route.empty() || !vtableMatches(project, image + 0x61d9160)
            || !slotMatches(project, 16, image + 0x31c6400)) return {};
    auto event = query(project, genericEventID);
    if ((uintptr_t)event.get() != route.front()->id) return {};
    Ref context(slot<Context>(project, 16)(project, nullptr));
    if (!parentContext(context.get(), (uintptr_t)project - 0x98, image)) return {};
    for (size_t i = 1; i < route.size(); ++i) {
        auto next = child(event.get(), route[i]->path.back());
        if ((uintptr_t)next.get() != route[i]->id || !vtableMatches(next.get(), (const unsigned char*)route[i]->vt)) return {};
        if (i + 1 == route.size()) return {std::move(next), std::move(context)};
        Ref primary(normalLeftPrimary(next.get(), image));
        if (!primary || (uintptr_t)primary.get() + 0x20 != route[i]->id) return {};
        Ref subContext(slot<Context>(context.get(), 3)(context.get(), primary.get()));
        if (!parentContext(subContext.get(), (uintptr_t)primary.get(), image)) return {};
        event = std::move(next);
        context = std::move(subContext);
    }
    return {};
}

struct Receipt {
    bool pending = false;
    bool owned = false;
    bool verified = false;
    bool undoAttempted = false;
    Identity identity;
    uintptr_t track = 0;
    unsigned long long request = 0;
    void* history = nullptr;
    Ref project, target, entry, previous;
    Snapshot before, after;
    bool afterRead = false;
    wchar_t name[256]{}, label[256]{};
};
static Receipt receipt;

static void cleanup(const char* reason) {
    if (reason && !strcmp(reason, "bridge_stop")) receipt = {};
}

// build 42 (d40 live): takeOk = the write path, where a History grouped only because a take records does not block
static bool exactHistory(BridgeUnknown* root, void* history, void* undo, void* redo = nullptr, bool checkRedo = false, bool takeOk = false) {
    return history && tnSame(root, history) && partLengthHistoryTransitionBinary(history)
        && !(takeOk ? bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) : bridge_edit::historyBusy(slot<Flag>(history,14)(history)))
        && bridge_edit::top<Entry>(history) == undo
        && (!checkRedo || bridge_edit::redo<Entry>(history) == redo);
}

static bool captureActive(BridgeUnknown* project, const unsigned char* image, uintptr_t track, Snapshot& out) {
    return tnSame(project) && capture(project, image, track, out) && tnSame(project);
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void emitSnapshot(FILE* f, const Snapshot& snapshot, uintptr_t track) {
    const auto* row = find(snapshot.tree, track);
    if (!row) { fputs("null", f); return; }
    fprintf(f, "{\"track_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"event_path\":[",
            (unsigned long long)row->id, (unsigned long long)row->parent);
    for (size_t i = 0; i < row->path.size(); ++i) fprintf(f, "%s%u", i ? "," : "", row->path[i]);
    fputs("],\"name\":", f);
    emitRenameWideJson(f, row->name.c_str());
    fputs(",\"associated_folder_name\":", f);
    emitRenameWideJson(f, snapshot.pair ? snapshot.pairName.c_str() : nullptr);
    fputc('}', f);
}

static void report(FILE* f, bool submitted, bool completedLog, const char* error) {
    fprintf(f, "\"ok\":%s,\"submitted\":%s,\"submit_count\":%d,\"effect_verified\":%s,\"history_ownership\":%s,"
               "\"result_unknown\":%s,\"undo_available\":%s,\"retain_available\":%s,\"project_saved\":false,"
               "\"completion_log_committed\":%s,\"expected_root\":\"%llx\",\"mutation_request_id\":\"%llu\",\"cubase_ui_offers_rename\":\"%s\",\"generic_vtable_rva\":\"%llx\",\"before\":",
            receipt.verified ? "true" : "false", submitted ? "true" : "false", submitted ? 1 : 0,
            receipt.verified ? "true" : "false", receipt.owned ? "true" : "false", receipt.verified ? "false" : "true",
            receipt.owned && receipt.afterRead ? "true" : "false", receipt.verified ? "true" : "false",
            completedLog ? "true" : "false", (unsigned long long)receipt.identity.root, receipt.request, uiOffersRename(receipt.before.vtRva), (unsigned long long)receipt.before.vtRva);
    emitSnapshot(f, receipt.before, receipt.track);
    fputs(",\"after\":", f);
    if (receipt.afterRead) emitSnapshot(f, receipt.after, receipt.track); else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void rename(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    if (!parse(wire, request) || request.identity.pid != GetCurrentProcessId()) {
        refuse(f, "current_PID_root_track_ref_and_valid_UTF8_name_required"); return;
    }
    if (collectNativeOrdinaryEditPending().any()) { refuse(f, "finish_pending_receipts_before_track_rename"); return; }
    Ref project(currentProjectOwned());
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    if ((uintptr_t)project.get() != request.identity.root || !binary(image)) { refuse(f, "active_project_or_rename_profile_mismatch"); return; }
    const char* error = nullptr;
    void* history = checkedProjectHistory(project.get(), &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))) {
        refuse(f, "idle_supported_native_history_required"); return;
    }
    // build 42 (d40 live, owner: recording never blocks): the History is grouped because a take records -> the rename
    // runs without its own History bracket, is verified by content read-back, owns no entry and keeps no receipt.
    const bool takeOpen = bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    void* previous = bridge_edit::top<Entry>(history);
    void* redo = bridge_edit::redo<Entry>(history);
    Ref previousLease(previous ? partLengthRetainHistoryEntry(previous) : nullptr);
    if (previous && !previousLease) { refuse(f, "previous_native_history_entry_unavailable"); return; }
    Snapshot before, check;
    if (!captureActive(project.get(), image, request.track, before)) {
        if (before.error && !strcmp(before.error, "track_kind_has_no_known_rename_method")) {
            fprintf(f, "\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"track_kind_has_no_known_rename_method\",\"generic_vtable_rva\":\"%llx\",\"set_name_slot_rva\":\"%llx\"}",
                    (unsigned long long)before.vtRva, (unsigned long long)setNameRva(image, (uintptr_t)image + before.vtRva));
            return;
        }
        refuse(f, before.error ? before.error : "fresh_formal_track_and_name_snapshot_required"); return;
    }
    auto target = resolve(project.get(), before.tree, request.track, image);
    const auto* original = find(before.tree, request.track);
    if (!target.event || !original || !slotMatches(target.event.get(), 11,
                 image + (original->vt == (uintptr_t)(image + kFolderGeneric) ? kFolderSetName : kGenericSetName))) {
        refuse(f, "target_rename_slot_or_formal_parent_context_unqualified"); return;
    }
    if (!captureActive(project.get(), image, request.track, check) || !same(before, check)
            || !exactHistory(project.get(), history, previous, redo, true, true)) { refuse(f, "track_or_history_changed_before_rename"); return; }
    if (original->name == request.name && (!before.pair || before.pairName == request.name)) {
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f);
        emitSnapshot(f, before, request.track);
        fputc('}', f);
        return;
    }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Rename = Result(*)(void*, void*, const wchar_t*, void*);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* raw = nullptr;
    const auto queried = liveBroker ? slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&raw) : NO_INTERFACE;
    Ref edit(raw);
    if (queried != OK || !edit || !vtableMatches(edit.get(), image + 0x61d3c30)
            || slot<Mode>(edit.get(), 3)(edit.get(), 0) != OK || !midiNoteTimeEditModeZero(edit.get(), image)) {
        refuse(f, "supported_mode_zero_edit_aggregate_required"); return;
    }
    wchar_t journalPath[1200]{};
    swprintf_s(journalPath, L"%lstrack-name-journal.jsonl", bridgeDir);
    FILE* file = nullptr;
    _wfopen_s(&file, journalPath, L"ab");
    std::unique_ptr<FILE, decltype(&fclose)> journal(file, fclose);
    if (!journal || fprintf(journal.get(), "{\"operation\":\"rename_track_by_ref\",\"request\":%llu,\"pid\":%u,"
                         "\"project_root\":\"%llx\",\"track_ref\":\"%llx\",\"phase\":\"before_queue\"}\n",
                         requestId, request.identity.pid, (unsigned long long)request.identity.root,
                         (unsigned long long)request.track) < 1 || fflush(journal.get()) || _commit(_fileno(journal.get()))) {
        refuse(f, "track_rename_intent_log_unavailable"); return;
    }

    receipt.pending = true;
    receipt.identity = request.identity;
    receipt.track = request.track;
    receipt.request = requestId;
    receipt.history = history;
    receipt.project = std::move(project);
    receipt.target = std::move(target.event);
    receipt.previous = std::move(previousLease);
    receipt.before = std::move(before);
    wcscpy_s(receipt.name, request.name);
    swprintf_s(receipt.label, L"Codex track rename by ref %u %llu", request.identity.pid, requestId);

    const auto staged = slot<Rename>(receipt.target.get(), 11)(receipt.target.get(), target.parent.get(), request.name, edit.get());
    const bool deferredRead = captureActive(receipt.project.get(), image, request.track, check);
    const bool deferred = deferredRead && same(receipt.before, check);
    const bool canSubmit = staged == OK && deferred && midiNoteTimeEditModeZero(edit.get(), image)
        && exactHistory(receipt.project.get(), history, previous, redo, true, true);
    if (canSubmit) {
        bridge_edit::submit(edit.get(), receipt.project.get(), receipt.label);
        receipt.afterRead = captureActive(receipt.project.get(), image, request.track, receipt.after);
        if (tnSame(receipt.project.get(), history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
            void* top = bridge_edit::top<Entry>(history);
            if (top && top != previous && ownedHistoryLabel(top, receipt.label)) receipt.entry.reset(partLengthRetainHistoryEntry(top));
        }
        receipt.owned = bool(receipt.entry);
        receipt.verified = (receipt.owned || takeOpen) && receipt.afterRead && effect(receipt.before, receipt.after, request.track, request.name);
    } else if (deferredRead) {
        receipt.after = std::move(check);
        receipt.afterRead = true;
    }
    const bool log = fprintf(journal.get(), "{\"request\":%llu,\"submitted\":%s,\"verified\":%s,\"phase\":\"completed\"}\n", requestId,
                             canSubmit ? "true" : "false", receipt.verified ? "true" : "false") > 0
        && !fflush(journal.get()) && !_commit(_fileno(journal.get()));
    if (!canSubmit && deferred) {
        receipt = {};
        refuse(f, "native_rename_queue_or_history_guard_refused_no_submit");
        return;
    }
    if (takeOpen && canSubmit && !receipt.owned) {
        // verified by content -> applied, no receipt (Cubase's own Undo is the safety net); unchanged content -> Cubase
        // did not apply it during the take: its answer is passed through, no receipt; anything else stays an unknown receipt
        const bool unchanged = receipt.afterRead && same(receipt.before, receipt.after);
        fprintf(f, "\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,",
                (receipt.verified || unchanged) ? "false" : "true");
        if (receipt.verified) { report(f, true, log, nullptr); receipt = {}; return; }
        if (unchanged) { report(f, true, log, "cubase_did_not_apply_the_rename_while_recording"); receipt = {}; return; }
    }
    report(f, canSubmit, log, receipt.verified ? nullptr : "track_rename_outcome_requires_review");
}

static bool matchesReceipt(const Identity& identity, unsigned long long mutation) {
    return receipt.pending && receipt.identity.pid == identity.pid && receipt.identity.root == identity.root
        && receipt.request == mutation;
}

static void control(FILE* f, const char* wire, Control action) {
    Identity identity;
    unsigned long long mutation = 0;
    if (!parseControl(wire, identity, mutation, action) || identity.pid != GetCurrentProcessId() || !matchesReceipt(identity, mutation)) {
        refuse(f, "matching_PID_root_and_original_track_rename_request_required"); return;
    }
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    if (action == Control::Acknowledge) {
        if (receipt.verified && !receipt.undoAttempted) { refuse(f, "verified_rename_uses_retain_or_undo"); return; }
        Snapshot current, check;
        const bool read = captureActive(receipt.project.get(), image, receipt.track, current)
            && captureActive(receipt.project.get(), image, receipt.track, check) && same(current, check);
        const char* state = !read ? "unknown" : same(receipt.before, current) ? "before_matches"
            : effect(receipt.before, current, receipt.track, receipt.name) ? "requested_name_matches" : "different";
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"current_frame_state\":\"%s\","
                   "\"project_content_changed\":false,\"history_command_called\":false,\"current\":", state);
        if (read) emitSnapshot(f, current, receipt.track); else fputs("null", f);
        fputc('}', f);
        receipt = {};
        return;
    }
    if (!receipt.owned || receipt.undoAttempted) {
        refuse(f, "owned_track_rename_receipt_required"); return;
    }
    if (action == Control::Retain) {
        if (!receipt.verified) { refuse(f, "verified_track_rename_effect_required_for_retain"); return; }
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"project_content_changed\":false,\"history_command_called\":false,"
                   "\"mutation_request_id\":\"%llu\",\"undo_owner\":{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
                mutation, (unsigned long long)identity.root, (unsigned long long)(uintptr_t)receipt.history,
                (unsigned long long)(uintptr_t)receipt.entry.get());
        emitRenameWideJson(f, receipt.label);
        fputs("}}", f);
        receipt = {};
        return;
    }

    Snapshot fresh;
    const auto ownedTop = [&] {
        return exactHistory(receipt.project.get(), receipt.history, receipt.entry.get()) && ownedHistoryLabel(receipt.entry.get(), receipt.label);
    };
    if (!receipt.afterRead || !ownedTop() || !captureActive(receipt.project.get(), image, receipt.track, fresh)
            || !same(receipt.after, fresh) || !ownedTop()) { refuse(f, "owned_rename_history_or_after_state_changed_no_Undo"); return; }
    receipt.undoAttempted = true;
    const bool invoked = bridge_edit::step<Flag>(receipt.history,5);
    const bool read = captureActive(receipt.project.get(), image, receipt.track, fresh);
    const bool restored = invoked && read && same(receipt.before, fresh)
        && exactHistory(receipt.project.get(), receipt.history, receipt.previous.get(), receipt.entry.get(), true)
        && ownedHistoryLabel(receipt.entry.get(), receipt.label, 2);
    fprintf(f, "\"ok\":%s,\"native_undo_called\":true,\"native_undo_verified\":%s,\"restored\":%s,\"after\":",
            restored ? "true" : "false", restored ? "true" : "false", restored ? "true" : "false");
    if (read) emitSnapshot(f, fresh, receipt.track); else fputs("null", f);
    fputc('}', f);
    if (restored) receipt = {};
}
}

static bool p0TrackRenamePending() { return p0_track_rename::receipt.pending; }
