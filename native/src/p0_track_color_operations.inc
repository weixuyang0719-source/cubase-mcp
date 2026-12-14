#include "bridge-edit-ambient.hpp"
#include "unified-track-color.hpp"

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
    uintptr_t target = 0, parent = 0, primary = 0, collection = 0;
    unified_track_color::Index index;
    bool folder = false, hasRgb = false;
    uint32_t rgb = 0;
    unified_track_color::Palette palette;
};

static bool capture(BridgeUnknown* project, const unsigned char* image, uintptr_t target, Frame& out) {
    Ref active(currentProjectOwned());
    if (active.get() != project) return false;
    const auto tree = project_track_tree::captureTracksIteratively(project);
    const auto route = p0_track_rename::ancestry(tree, target);
    if (route.empty() || !route.back()->type.verified) return false;
    const auto& node = *route.back();
    auto resolved = p0_track_rename::resolve(project, tree, target, image);
    if (!resolved.event) return false;
    Ref primary(normalLeftPrimary(resolved.event.get(), image));
    if (!primary || (uintptr_t)primary.get() != node.type.primary ||
        !p0_track_rename::slotMatches(primary.get(), 70, image + 0x31eb980)) return false;
    uintptr_t collection = 0;
    if (!read(primary.get(), 0x58, collection) || !collection) return false;

    Frame now;
    now.target = target;
    now.folder = node.vt == (uintptr_t)(image + 0x61e5e68);
    now.parent = node.parent;
    now.primary = node.type.primary;
    now.collection = collection;
    now.index = unified_track_color::readPrimary(primary.get());
    using ReadRgb = bool(*)(void*, uint32_t*);
    now.hasRgb = ((ReadRgb)(image + 0x31aac80))(primary.get(), &now.rgb);
    now.palette = unified_track_color::capture((uintptr_t)project - 0x98);
    active.reset(currentProjectOwned());
    if (active.get() != project || !now.palette.available) return false;
    out = std::move(now);
    return true;
}

static bool sameTarget(const Frame& a, const Frame& b) {
    return a.target == b.target && a.parent == b.parent && a.primary == b.primary && a.folder == b.folder &&
        a.collection == b.collection && unified_track_color::same(a.palette, b.palette);
}

static bool same(const Frame& a, const Frame& b) {
    return sameTarget(a, b) && a.index.available == b.index.available && a.index.value == b.index.value &&
        a.index.customColorPresent == b.index.customColorPresent &&
        a.index.overridePresent == b.index.overridePresent && a.hasRgb == b.hasRgb && (!a.hasRgb || a.rgb == b.rgb);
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

static void setColor(FILE* f, unsigned long long id, const char* wire) {
    Identity identity;
    unsigned long long target = 0;
    unsigned index = 0;
    char canonical[120]{};
    if (!id || !p0_track_rename::parseScope(wire, identity) || identity.pid != GetCurrentProcessId()
            || sscanf(wire, "track_ref=%llx:palette_index=%u", &target, &index) != 2 || !target || index > 511) {
        refuse(f, "explicit_pid_root_track_and_palette_index_required"); return;
    }
    snprintf(canonical, sizeof(canonical), "track_ref=%llx:palette_index=%u", target, index);
    if (strcmp(wire, canonical) || GetCurrentThreadId() != bridgeThread || !liveBroker ||
            collectNativeOrdinaryEditPending().any()) {
        refuse(f, "canonical_track_color_request_and_idle_host_required"); return;
    }
    const auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    Ref project(currentProjectOwned());
    if ((uintptr_t)project.get() != identity.root || !profile(image)) {
        refuse(f, "active_project_or_track_color_profile_mismatch"); return;
    }
    const char* error = nullptr;
    void* history = checkedProjectHistory(project.get(), &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))) {
        refuse(f, "idle_project_history_required"); return;
    }
    // build 43: the History is grouped because a take records -> the colour is
    // written without its own History bracket and verified by content read-back (as rename_track_by_ref, build 42).
    const bool takeOpen = bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    auto root = p0_time_signature::qualifiedSubmitProject(project.get(), history, image);
    auto prior = bridge_edit::top<Entry>(history);
    auto redo = bridge_edit::redo<Entry>(history);
    Ref priorPin(prior ? partLengthRetainHistoryEntry(prior) : nullptr);
    Frame before, fresh;
    if (!root || (prior && !priorPin) || !capture(project.get(), image, (uintptr_t)target, before) ||
        index >= before.palette.colors.size()) {
        refuse(f, "qualified_attached_track_and_existing_palette_choice_required"); return;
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
    Ref track(normalLeftPrimary((BridgeUnknown*)(uintptr_t)target, image));
    if ((uintptr_t)track.get() != before.primary) { refuse(f, "track_color_event_identity_changed"); return; }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Create = BridgeUnknown*(*)(void*, void*, int, void*);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* raw = nullptr;
    auto status = slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&raw);
    Ref edit(raw);
    if (status != OK || !edit || !vtableMatches(edit.get(), image + 0x61d3c30) ||
            slot<Mode>(edit.get(), 3)(edit.get(), 0) != OK) {
        refuse(f, "private_native_color_aggregate_unavailable"); return;
    }
    Ref editPrimary(normalLeftPrimary(edit.get(), image));
    p0_time_signature::Ref group;
    if (before.folder) {
        if (!folderPaletteProfile(image)) {
            refuse(f, "native_folder_palette_macro_profile_mismatch"); return;
        }
        group = folderPaletteMacro(image, track.get(), (int)index);
    } else {
        auto memory = ((p0_time_signature::Allocate)(image + 0x4ccb324))(0x40);
        if (!memory) { refuse(f, "native_color_command_allocation_failed"); return; }
        p0_time_signature::Ref command(((Create)(image + 0x3165390))(memory, track.get(), (int)index, (void*)before.collection));
        uint16_t flags = 0;
        uintptr_t commandTrack = 0, commandCollection = 0;
        int stagedIndex = -1;
        if (!command || command.get() != memory || !vtableMatches(command.get(), image + 0x61cfef0) ||
            !read(command.get(), 0x20, flags) || flags != 5 ||
            !read(command.get(), 0x28, commandTrack) || commandTrack != before.primary ||
            !read(command.get(), 0x30, commandCollection) || commandCollection != before.collection ||
            !read(command.get(), 0x38, stagedIndex) || stagedIndex != (int)index) {
            refuse(f, "typed_native_palette_command_mismatch"); return;
        }
        group = p0_time_signature::commandGroup(std::move(command), image);
    }
    if (!group || !capture(project.get(), image, (uintptr_t)target, fresh) || !same(before, fresh)
            || !exactHistory(project.get(), history, prior, redo, true, true)
            || !p0_time_signature::privateAggregate(editPrimary.get(), edit.get(), image, 0)) {
        refuse(f, "track_color_state_changed_before_submit"); return;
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
    receipt.afterRead = capture(receipt.project.get(), image, (uintptr_t)target, receipt.after)
        && capture(receipt.project.get(), image, (uintptr_t)target, confirmed) && same(receipt.after, confirmed);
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
    if (!receipt.entry || !receipt.afterRead || receipt.undoAttempted ||
        !capture(receipt.project.get(), image, receipt.before.target, current) || !same(receipt.after, current) ||
        !exactHistory(receipt.project.get(), receipt.history, receipt.entry.get()) ||
        !ownedHistoryLabel(receipt.entry.get(), receipt.label)) {
        refuse(f, "verified_track_color_after_and_owned_history_required_no_undo"); return;
    }
    receipt.undoAttempted = true;
    const bool called = bridge_edit::step<Flag>(receipt.history,5);
    const bool readBack = capture(receipt.project.get(), image, receipt.before.target, current);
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
