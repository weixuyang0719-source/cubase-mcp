#include "bridge-edit-ambient.hpp"
#include "unified-track-color.hpp"
#include "p0_track_move_profile.hpp"

namespace p0_track_color {
using p0_track_rename::Control;
using p0_track_rename::Entry;
using p0_track_rename::Flag;
using p0_track_rename::Identity;
using p0_track_rename::Ref;
using p0_track_rename::exactHistory;
using p0_track_rename::vtableMatches;
using p0_time_signature::read;

static bool folderPaletteProfile(const unsigned char* image) {
    using p0_track_rename::bytes;
    // The project window builds this macro using the owner's folder-color preference.
    return bytes(image, 0x316c0c0, ::compat_pins::tokens.k1685)
        && bytes(image, 0x28ffd20, ::compat_pins::tokens.k1686)
        && bytes(image, 0x28ffd8d, ::compat_pins::tokens.k1687)
        && bytes(image, 0x28ffe30, ::compat_pins::tokens.k1688);
}

static bool fillFolderPaletteMacro(const unsigned char* image, void* group, void* folder, int index) {
    using Fill = void (*)(void*, void*, int, int, int);
    __try {
        // Match the project window caller's stack flags.
        ((Fill)(image + 0x28ffd20))(group, folder, index, 0, 3);
        return true;
    } __except (bridge_edit::sehFilter(GetExceptionInformation(), "folder_palette_macro")) {
        return false;
    }
}

static p0_time_signature::Ref folderPaletteMacro(const unsigned char* image, void* folder, int index) {
    using Create = BridgeUnknown* (*)(void*);
    auto memory = ((p0_time_signature::Allocate)(image + 0x4ccb324))(0x58);
    if (!memory) return {};
    p0_time_signature::Ref group(((Create)(image + 0x316c0c0))(memory));
    if (!group || !vtableMatches(group.get(), image + 0x5ee1460)) return {};
    if (!fillFolderPaletteMacro(image, group.get(), folder, index)) return {};
    auto* list = (BridgeUnknown*)((unsigned char*)group.get() + 0x30);
    int count = 0;
    if (!vtableMatches(list, image + 0x5f36738) || !read(list, 0x10, count) || count < 1) return {};
    return group;
}

static bool profile(const unsigned char* image) {
    using p0_track_rename::bytes;
    return p0_time_signature::codePins(image, p0_time_signature::commonCode)
        && p0_time_signature::slotPins(image, p0_time_signature::commonSlots)
        && unified_track_color::binary((uintptr_t)image, nativeWindowContextRead)
        && bytes(image, 0x28ffd64, ::compat_pins::tokens.k1689)
        && bytes(image, 0x3165390, ::compat_pins::tokens.k1690)
        && bytes(image, 0x31652ad, ::compat_pins::tokens.k1691)
        && bytes(image, 0x31eb980, ::compat_pins::tokens.k1664)
        && bytes(image, 0x31aac80, ::compat_pins::tokens.k1692);
}

struct Frame {
    uintptr_t target = 0, parent = 0, primary = 0, collection = 0, genericVT = 0;
    int32_t deviceRole = 0;
    unified_track_color::Index index;
    bool folder = false, hasRgb = false;
    uint32_t rgb = 0;
    unified_track_color::Palette palette;
    const char* error = nullptr;
};

using Path = project_track_tree::Frame;

// D155. One fresh, track-only directory per request. Keep only the root and
// ancestors of the requested track. Reopen every link by its actual iterator
// ordinal on each use, never by name, mixer channel, folder or a saved pointer.
static const char* bindColorTrack(BridgeUnknown* project, uintptr_t target, Path& path) {
    Path directory;
    auto scan = [&] {
        NativeRegionCacheScope regions;
        directory = project_track_tree::captureTrackRows(project, false, true);
    };
    if (!nativeGuardedWindow(scan, "track_color_owners") || !directory.complete)
        return "track_color_track_directory_unavailable";
    const auto* row = p0_track_rename::find(directory, target);
    if (!row || !row->track) return "track_color_track_ref_not_found";
    const auto route = p0_track_rename::ancestry(directory, target);
    if (route.empty()) return "track_color_event_identity_changed";
    path.nodes.reserve(route.size());
    for (const auto* node : route) path.nodes.push_back(*node);
    return nullptr;
}

// Attached FX, Group and VCA tracks share MDeviceTrackEvent, which is
// intentionally absent from the general arrangement type map. Match both
// interfaces of the real event. A role is an identity witness here, not a
// move/delete policy. A failed check on a known class never falls through.
static bool qualified(const unsigned char* image, const project_track_tree::Node& node,
                      BridgeUnknown* primary, int32_t& role) {
    if (!primary || node.id < 0x20 || (uintptr_t)primary != node.id - 0x20) return false;
    if (node.type.type) {
        return node.type.verified && node.type.primary == (uintptr_t)primary
            && vtableMatches(primary, image + node.type.type->primaryVT);
    }
    for (const auto& entry : p0_track_move::kExtraMovableTracks) {
        if (node.vt != (uintptr_t)image + entry.genericVT) continue;
        return vtableMatches(primary, image + entry.primaryVT)
            && p0_track_move::extraTrackConstructors(image)
            && (!entry.isDeviceTrack || read(primary, 0x1b0, role));
    }
    return false;
}

// Read-only inspection needs no edit context, collection or project palette.
static Ref inspectEvent(BridgeUnknown* project, const Path& path) {
    auto event = p0_track_rename::query(project, genericEventID);
    for (const auto& node : path.nodes) {
        if (!node.path.empty()) event = p0_track_rename::child(event.get(), node.path.back());
        if (!event || (uintptr_t)event.get() != node.id ||
            !vtableMatches(event.get(), (const unsigned char*)node.vt)) return {};
    }
    return event;
}

enum class Access { Inspect, Edit };
static bool capture(BridgeUnknown* project, const unsigned char* image, const Path& path,
                    Frame& out, Access access = Access::Edit, Ref* hold = nullptr) {
    auto fail = [&](const char* error) { out.error = error; return false; };
    Ref active(currentProjectOwned());
    if (active.get() != project || path.nodes.size() < 2) return fail("track_color_event_identity_changed");
    const auto& node = path.nodes.back();
    p0_track_rename::Target resolved;
    if (access == Access::Inspect) resolved.event = inspectEvent(project, path);
    else resolved = p0_track_rename::resolve(project, path, node.id, image);
    if (!resolved.event) return fail("track_color_event_identity_changed");
    Ref primary(normalLeftPrimary(resolved.event.get(), image));
    Frame now;
    if (!qualified(image, node, primary.get(), now.deviceRole))
        return fail("track_color_target_class_unverified");
    auto back = p0_track_rename::query(primary.get(), genericEventID);
    if (back.get() != resolved.event.get()) return fail("track_color_event_identity_changed");

    now.target = node.id;
    now.genericVT = node.vt;
    now.folder = node.vt == (uintptr_t)(image + 0x61e5e68);
    now.parent = node.parent;
    now.primary = (uintptr_t)primary.get();
    now.index = unified_track_color::readPrimary(primary.get());
    if (access == Access::Edit) {
        if (!p0_track_rename::slotMatches(primary.get(), 70, image + 0x31eb980) ||
            !read(primary.get(), 0x58, now.collection) || !now.collection)
            return fail("track_color_collection_unverified");
        using ReadRgb = bool(*)(void*, uint32_t*);
        now.hasRgb = ((ReadRgb)(image + 0x31aac80))(primary.get(), &now.rgb);
        now.palette = unified_track_color::capture((uintptr_t)project - 0x98);
        if (!now.palette.available) return fail("track_color_palette_unavailable");
    }
    active.reset(currentProjectOwned());
    if (active.get() != project) return fail("track_color_event_identity_changed");
    if (hold) *hold = std::move(primary);
    out = std::move(now);
    return true;
}

static bool sameIdentity(const Frame& a, const Frame& b) {
    return a.target == b.target && a.parent == b.parent && a.primary == b.primary && a.folder == b.folder &&
        a.genericVT == b.genericVT && a.deviceRole == b.deviceRole && a.collection == b.collection;
}

static bool sameTarget(const Frame& a, const Frame& b) {
    return sameIdentity(a, b) && unified_track_color::same(a.palette, b.palette);
}

static bool sameColor(const Frame& a, const Frame& b) {
    return a.index.available == b.index.available && a.index.value == b.index.value &&
        a.index.customColorPresent == b.index.customColorPresent &&
        a.index.overridePresent == b.index.overridePresent && a.hasRgb == b.hasRgb && (!a.hasRgb || a.rgb == b.rgb);
}

static bool same(const Frame& a, const Frame& b) {
    return sameTarget(a, b) && sameColor(a, b);
}

static void emit(FILE* f, const Frame* frame) {
    if (!frame) { fputs("null", f); return; }
    fprintf(f, "{\"track_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"index_available\":%s,\"palette_index\":%d,"
               "\"custom_color_property_present\":%s,\"color_override_property_present\":%s}",
            (unsigned long long)frame->target, (unsigned long long)frame->parent,
            frame->index.available ? "true" : "false", frame->index.value,
            frame->index.customColorPresent ? "true" : "false", frame->index.overridePresent ? "true" : "false");
}

struct Receipt {
    bool pending = false, verified = false, afterRead = false, undoAttempted = false;
    Identity identity;
    unsigned long long request = 0;
    void* history = nullptr;
    Ref project, prior, entry, track;
    Frame before, after;
    wchar_t label[256]{};
};
static Receipt receipt;

static void cleanup(const char* reason) {
    if (reason && !strcmp(reason, "bridge_stop")) receipt = {};
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"submitted\":false,\"effect_verified\":false,\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

// Only calls before the native submit attest zero submissions. Receipt
// control failures concern a previous write and must not carry this claim.
static void refuseBeforeSubmit(FILE* f, const char* error) {
    fputs("\"submit_count\":0,", f);
    refuse(f, error);
}

static void setColor(FILE* f, unsigned long long id, const char* wire) {
    Identity identity;
    unsigned long long target = 0;
    unsigned index = 0;
    char canonical[120]{};
    if (!id || !p0_track_rename::parseScope(wire, identity) || identity.pid != GetCurrentProcessId()
            || sscanf(wire, "track_ref=%llx:palette_index=%u", &target, &index) != 2 || !target || index > 511) {
        refuseBeforeSubmit(f, "explicit_pid_root_track_and_palette_index_required"); return;
    }
    snprintf(canonical, sizeof(canonical), "track_ref=%llx:palette_index=%u", target, index);
    if (strcmp(wire, canonical) || GetCurrentThreadId() != bridgeThread || !liveBroker ||
            collectNativeOrdinaryEditPending().any()) {
        refuseBeforeSubmit(f, "canonical_track_color_request_and_idle_host_required"); return;
    }
    const auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    Ref project(currentProjectOwned());
    if ((uintptr_t)project.get() != identity.root || !profile(image)) {
        refuseBeforeSubmit(f, "active_project_or_track_color_profile_mismatch"); return;
    }
    const char* error = nullptr;
    void* history = checkedProjectHistory(project.get(), &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))) {
        refuseBeforeSubmit(f, "idle_project_history_required"); return;
    }
    // build 43: the History is grouped because a take records -> the colour is
    // written without its own History bracket and verified by content read-back (as rename_track_by_ref, build 42).
    const bool takeOpen = bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    auto root = p0_time_signature::qualifiedSubmitProject(project.get(), history, image);
    auto prior = bridge_edit::top<Entry>(history);
    auto redo = bridge_edit::redo<Entry>(history);
    Ref priorPin(prior ? partLengthRetainHistoryEntry(prior) : nullptr);
    if (!root || (prior && !priorPin)) {
        refuseBeforeSubmit(f, "track_color_history_scope_unverified"); return;
    }
    Path path;
    if (const auto reason = bindColorTrack(project.get(), (uintptr_t)target, path)) {
        refuseBeforeSubmit(f, reason); return;
    }
    Ref track;
    Frame before, fresh;
    if (!capture(project.get(), image, path, before, Access::Edit, &track)) {
        refuseBeforeSubmit(f, before.error); return;
    }
    if (index >= before.palette.colors.size()) {
        refuseBeforeSubmit(f, "track_color_palette_index_out_of_range"); return;
    }
    if (!before.folder && before.index.available && before.index.value == (int)index) {
        fputs("\"ok\":true,\"submitted\":false,\"effect_verified\":true,\"already_at_requested_value\":true,\"after\":", f);
        emit(f, &before);
        // build 46a (live d44 item 3): during a take the same-index answer carries the same take keys as every other
        // take reply (nothing submitted, verified by the content read, no receipt).
        if (takeOpen) bridge_edit::takeReplyFields(f, true, false, true, false);
        fputc('}', f);
        return;
    }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Create = BridgeUnknown*(*)(void*, void*, int, void*);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* raw = nullptr;
    auto status = slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&raw);
    Ref edit(raw);
    if (status != OK || !edit || !vtableMatches(edit.get(), image + 0x61d3c30) ||
            slot<Mode>(edit.get(), 3)(edit.get(), 0) != OK) {
        refuseBeforeSubmit(f, "private_native_color_aggregate_unavailable"); return;
    }
    Ref editPrimary(normalLeftPrimary(edit.get(), image));
    p0_time_signature::Ref group;
    if (before.folder) {
        if (!folderPaletteProfile(image)) {
            refuseBeforeSubmit(f, "native_folder_palette_macro_profile_mismatch"); return;
        }
        group = folderPaletteMacro(image, track.get(), (int)index);
    } else {
        auto memory = ((p0_time_signature::Allocate)(image + 0x4ccb324))(0x40);
        if (!memory) { refuseBeforeSubmit(f, "native_color_command_allocation_failed"); return; }
        p0_time_signature::Ref command(((Create)(image + 0x3165390))(memory, track.get(), (int)index, (void*)before.collection));
        uint16_t flags = 0;
        uintptr_t commandTrack = 0, commandCollection = 0;
        int stagedIndex = -1;
        if (!command || command.get() != memory || !vtableMatches(command.get(), image + 0x61cfef0) ||
            !read(command.get(), 0x20, flags) || flags != 5 ||
            !read(command.get(), 0x28, commandTrack) || commandTrack != before.primary ||
            !read(command.get(), 0x30, commandCollection) || commandCollection != before.collection ||
            !read(command.get(), 0x38, stagedIndex) || stagedIndex != (int)index) {
            refuseBeforeSubmit(f, "typed_native_palette_command_mismatch"); return;
        }
        group = p0_time_signature::commandGroup(std::move(command), image);
    }
    if (!group) { refuseBeforeSubmit(f, "track_color_state_changed_before_submit"); return; }
    if (!capture(project.get(), image, path, fresh)) { refuseBeforeSubmit(f, fresh.error); return; }
    if (!unified_track_color::same(before.palette, fresh.palette)) {
        refuseBeforeSubmit(f, "track_color_palette_changed_before_submit"); return;
    }
    if (!sameIdentity(before, fresh)) { refuseBeforeSubmit(f, "track_color_event_identity_changed"); return; }
    if (!sameColor(before, fresh)
            || !exactHistory(project.get(), history, prior, redo, true, true)
            || !p0_time_signature::privateAggregate(editPrimary.get(), edit.get(), image, 0)) {
        refuseBeforeSubmit(f, "track_color_state_changed_before_submit"); return;
    }
    receipt.pending = true;
    receipt.identity = identity;
    receipt.request = id;
    receipt.history = history;
    receipt.project = std::move(project);
    receipt.track = std::move(track);
    receipt.prior = std::move(priorPin);
    receipt.before = std::move(before);
    swprintf_s(receipt.label, L"Codex track palette index %u %llu", identity.pid, id);
    const int mode = 0;
    auto aggregate = (unsigned char*)editPrimary.get();
    auto groupPointer = group.release();
    memcpy(aggregate + 0x24, &mode, sizeof(mode));
    memcpy(aggregate + 0x28, &groupPointer, sizeof(groupPointer));
    bridge_edit::submit(edit.get(), receipt.project.get(), receipt.label);

    if (tnSame(receipt.project.get(), history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        void* top = bridge_edit::top<Entry>(history);
        if (top && top != prior && supportedHistoryEntry(top) && ownedHistoryLabel(top, receipt.label)) {
            receipt.entry.reset(partLengthRetainHistoryEntry(top));
        }
    }
    Frame confirmed;
    receipt.afterRead = capture(receipt.project.get(), image, path, receipt.after)
        && capture(receipt.project.get(), image, path, confirmed) && same(receipt.after, confirmed);
    receipt.verified = receipt.afterRead && receipt.entry && sameTarget(receipt.before, receipt.after)
        && receipt.after.index.available && receipt.after.index.value == (int)index
        && exactHistory(receipt.project.get(), history, receipt.entry.get());
    if (takeOpen && !receipt.entry) {
        // verified by content -> applied, no receipt (Cubase's own Undo is the safety net); unchanged -> Cubase did not
        // apply it during the take: its answer is passed through, no receipt; anything else keeps the unknown receipt
        const bool contentOk = receipt.afterRead && sameTarget(receipt.before, receipt.after)
            && receipt.after.index.available && receipt.after.index.value == (int)index;
        const bool unchanged = receipt.afterRead && same(receipt.before, receipt.after);
        // build 44 (R34): the same take fields as every other family (takeReplyFields), incl.
        // cubase_did_not_apply_while_recording; the unknown case keeps this family's receipt (receiptExists).
        fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"owned_history\":false,\"mutation_request_id\":\"%llu\",\"before\":",
                contentOk ? "true" : "false", contentOk ? "true" : "false", id);
        emit(f, &receipt.before);
        fputs(",\"after\":", f);
        emit(f, receipt.afterRead ? &receipt.after : nullptr);
        bridge_edit::takeReplyFields(f, contentOk, unchanged && !contentOk, true, true);
        fputc('}', f);
        if (contentOk || unchanged) receipt = {};
        return;
    }
    const char* verified = receipt.verified ? "true" : "false";
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"owned_history\":%s,"
               "\"mutation_request_id\":\"%llu\",\"before\":", verified, verified, receipt.entry ? "true" : "false", id);
    emit(f, &receipt.before);
    fputs(",\"after\":", f);
    emit(f, receipt.afterRead ? &receipt.after : nullptr);
    fputs(",\"error\":", f);
    if (receipt.verified) fputs("null", f); else jsonString(f, "track_color_effect_or_history_unverified");
    fputc('}', f);
}

static void finish(FILE* f, const char* wire, Control mode) {
    Identity identity;
    unsigned long long id = 0;
    if (!p0_track_rename::parseControl(wire, identity, id, mode) || identity.pid != GetCurrentProcessId()
            || GetCurrentThreadId() != bridgeThread || !receipt.pending || identity.root != receipt.identity.root
            || identity.pid != receipt.identity.pid || id != receipt.request) {
        refuse(f, "exact_original_track_color_receipt_required"); return;
    }
    if (mode == Control::Retain || mode == Control::Acknowledge) {
        const bool retain = mode == Control::Retain;
        const bool eligible = retain ? receipt.verified && !receipt.undoAttempted
                                     : !receipt.verified || receipt.undoAttempted;
        if (!eligible) { refuse(f, "track_color_receipt_not_eligible_for_requested_release"); return; }
        receipt = {};
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":%s,\"history_command_called\":false}",
                retain ? "true" : "false");
        return;
    }
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    Frame current;
    Path path;
    if (!receipt.entry || !receipt.afterRead || receipt.undoAttempted ||
        !tnSame(receipt.project.get(), receipt.history) ||
        bindColorTrack(receipt.project.get(), receipt.before.target, path) ||
        !capture(receipt.project.get(), image, path, current) || !same(receipt.after, current) ||
        !exactHistory(receipt.project.get(), receipt.history, receipt.entry.get()) ||
        !ownedHistoryLabel(receipt.entry.get(), receipt.label)) {
        refuse(f, "verified_track_color_after_and_owned_history_required_no_undo"); return;
    }
    receipt.undoAttempted = true;
    const bool called = bridge_edit::step<Flag>(receipt.history,5);
    const bool readBack = capture(receipt.project.get(), image, path, current);
    const bool restored = called && readBack && same(receipt.before, current)
        && exactHistory(receipt.project.get(), receipt.history, receipt.prior.get(), receipt.entry.get(), true)
        && ownedHistoryLabel(receipt.entry.get(), receipt.label, 2);
    const char* ok = restored ? "true" : "false";
    fprintf(f, "\"ok\":%s,\"native_undo_called\":true,\"effect_verified\":%s,\"receipt_released\":%s,\"after\":",
            ok, ok, ok);
    emit(f, readBack ? &current : nullptr);
    fputc('}', f);
    if (restored) receipt = {};
}
}
