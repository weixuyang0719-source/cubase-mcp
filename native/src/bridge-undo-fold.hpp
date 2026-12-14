#pragma once
// Deploy 35. ONE host Undo for a whole transaction: fold the project-history entries the transaction pushed
// into the oldest of them. Host-free logic; the host primitives arrive through `Host` (real ones in
// bridge-undo-fold-host.inc, stubs in thirtyfifth_undo_fold_test.cpp).
//
// What the host offers (Cubase 15.0.30, read from Cubase15.exe, see NOTES Deploy 35):
//   * history (vtable 0x6649e50): slot 7 = undo top, slot 10 (0x4a77b30) = remove an entry's node from the stack
//     without undoing it (0x4a79630: unlink, current := older when it was current, vt+0xd8, notify), slot 14 =
//     inhibited OR a collecting group open (+0xa0). current node = [history+0x88]; node+0x10 = older node;
//     node->vt[+8]() = its entry (null for the root node).
//   * entry (GUndoEntry, vtable 0x62a6830): +0x18 command list, +0x40 state (1 done, 2 undone),
//     +0x78 label string. 0x46abb50(into, from) MOVES every command of `from` to the end of `into` and copies
//     from's state -- the exact routine the history's own push uses while a collecting group is open
//     (0x4a775f0: `if([this+0xa0]) 0x46abb50(group, entry)`). Undo of an entry runs its commands in reverse
//     (0x46ab8c0), redo forward (0x46ab9a0). 0x46aaaa0(entry, const wchar_t*) assigns the label.
// So: entries E1 (oldest) .. EN (newest) pushed by the items -> move E2..EN into E1 in push order, relabel E1,
// remove EN..E2 from the stack. One Undo then reverts EN..E1 in reverse order; one Redo replays E1..EN.
// Each item still executes and verifies against Cubase at its own Submit; only the history is regrouped.
#include <cstddef>
#include <vector>

namespace bridge_undo_fold {

struct Session {
    void* project = nullptr;   // retained by open(), released by close()
    void* history = nullptr;   // borrowed from the project
    void* preTop = nullptr;    // undo top before the first item (retained), null when the stack was empty
    bool bracketable = false;  // profile pinned and not inhibited at open
    const char* openError = nullptr;
};

struct Host {
    bool (*open)(Session&);                 // fills the session; false = no history at all
    void (*close)(Session&);                // releases what open retained
    bool (*sameHistory)(const Session&);    // project and history still the ones open() saw
    unsigned (*pendingReceipts)();          // bridge receipts still waiting for retain/undo
    bool (*inhibited)(void* history);
    void* (*top)(void* history);
    void* (*currentNode)(void* history);
    void* (*olderNode)(void* node);
    void* (*nodeEntry)(void* node);
    bool (*foldable)(void* entry);          // stock GUndoEntry, state 1 (done)
    bool (*retain)(void* entry);
    void (*release)(void* entry);
    bool (*move)(void* into, void* from);
    bool (*label)(void* entry, const wchar_t* text);
    bool (*remove)(void* history, void* entry);
    bool (*labelled)(void* entry, const wchar_t* text);
    void* (*redoTop)(void* history);            // Deploy 37: slot 8, the real redo top (foreign Redo detection, H4)
    bool (*undo)(void* history);                // Deploy 36: slot 5, host Undo of the top entry
};

struct Outcome {
    bool counted = false;        // the transaction's entries were located on the undo stack
    size_t entries = 0;          // project-history entries the items pushed
    bool folded = false;         // regrouped into one
    size_t removed = 0;          // emptied entries taken off the stack
    size_t emptyLeft = 0;        // emptied entries the host refused to remove (harmless no-op undo steps)
    bool verified = false;       // after the fold: top is the kept entry, done, with our label
    const char* error = nullptr;
    size_t undoEntries() const { return folded ? 1 + emptyLeft : entries; }
};

static constexpr size_t kMaxEntries = size_t(1) << 20;   // a walk guard only: Cubase's own undo limit bounds the stack

// Locate the entries pushed since `s.preTop` (newest first). Read only.
static bool locate(const Host& h, const Session& s, std::vector<void*>& out, const char*& error) {
    out.clear();
    void* node = h.currentNode(s.history);
    for (size_t guard = 0; node && guard <= kMaxEntries; ++guard) {
        void* entry = h.nodeEntry(node);
        if (entry == s.preTop) return true;          // also the empty-at-start case: root entry is null
        if (!entry) { error = "pre_transaction_undo_entry_no_longer_on_the_stack"; return false; }
        out.push_back(entry);
        node = h.olderNode(node);
    }
    error = node ? "more_than_1048576_entries_pushed" : "pre_transaction_undo_entry_no_longer_on_the_stack";
    return false;
}

// Deploy 37 (B1): undo EXACTLY the given entries (newest first), each verified to be the real undo top before its
// Undo and gone from the top after it. Never "until the stack looks right": on any mismatch it stops and reports
// what is left. Build 36's reorder (lift + push back, H6) is gone.
struct UndoExact { size_t undone = 0; size_t remaining = 0; const char* error = nullptr; };
static UndoExact undoExactly(const Host& h, void* history, const std::vector<void*>& newestFirst) {
    UndoExact r;
    for (size_t i = 0; i < newestFirst.size(); ++i) {
        void* e = newestFirst[i];
        if (h.top(history) != e) { r.error = "rollback_incomplete_stack_not_as_the_transaction_left_it"; r.remaining = newestFirst.size() - i; return r; }
        if (!h.undo(history) || h.top(history) == e) { r.error = "rollback_incomplete_host_undo_refused"; r.remaining = newestFirst.size() - i; return r; }
        ++r.undone;
    }
    return r;
}

// Deploy 37 (H4): the undo side above `before` plus the redo top, read only.
struct StackShot { bool ok = false; std::vector<void*> above; void* redoTop = nullptr; };
// N11 (build 38): with `prev`, walk only down to prev's newest entry and reuse prev's list below it (O(new entries));
// if that entry is not reached, fall back to the full walk (which then reports the drift). The end-of-transaction
// checks always take full shots.
static StackShot shot(const Host& h, void* history, void* before, const StackShot* prev = nullptr) {
    StackShot s;
    if (prev && prev->ok && !prev->above.empty()) {
        void* stop = prev->above.front();
        std::vector<void*> fresh;
        void* node = h.currentNode(history);
        for (size_t guard = 0; node && guard <= kMaxEntries; ++guard) {
            void* entry = h.nodeEntry(node);
            if (entry == stop) {
                s.ok = true;
                s.above = std::move(fresh);
                s.above.insert(s.above.end(), prev->above.begin(), prev->above.end());
                s.redoTop = h.redoTop(history);
                return s;
            }
            if (!entry || entry == before) break;
            fresh.push_back(entry);
            node = h.olderNode(node);
        }
    }
    Session x; x.history = history; x.preTop = before;
    const char* why = nullptr;
    s.ok = locate(h, x, s.above, why);
    s.redoTop = h.redoTop(history);
    return s;
}
// What happened to the stack between two shots: entries pushed on top (newest first), or a drift (anything else:
// an entry below undone / removed / the pre-transaction entry gone / a redone entry came back).
struct Delta { bool drift = false; const char* why = nullptr; std::vector<void*> pushed; };
static Delta delta(const StackShot& a, const StackShot& b) {
    Delta d;
    if (!a.ok || !b.ok) { d.drift = true; d.why = "pre_transaction_undo_entry_no_longer_on_the_stack"; return d; }
    if (b.above.size() < a.above.size()) { d.drift = true; d.why = "entries_undone_or_removed_by_another_actor"; return d; }
    const size_t added = b.above.size() - a.above.size();
    for (size_t i = 0; i < a.above.size(); ++i)
        if (b.above[added + i] != a.above[i]) { d.drift = true; d.why = "entries_below_changed_by_another_actor"; return d; }
    for (size_t i = 0; i < added; ++i) {
        if (a.redoTop && b.above[i] == a.redoTop) { d.drift = true; d.why = "a_redone_entry_came_back_foreign_redo"; d.pushed.clear(); return d; }
        d.pushed.push_back(b.above[i]);
    }
    return d;
}

static Outcome finish(const Host& h, const Session& s, bool fold, const wchar_t* label) {
    Outcome o;
    if (!s.history) { o.error = s.openError ? s.openError : "project_history_unavailable"; return o; }
    if (!h.sameHistory(s)) { o.error = "project_or_history_changed_during_transaction"; return o; }
    std::vector<void*> e;
    const char* why = nullptr;
    if (!locate(h, s, e, why)) { o.error = why; return o; }
    o.counted = true;
    o.entries = e.size();
    if (!fold) return o;
    if (!s.bracketable) { o.error = s.openError ? s.openError : "history_fold_profile_unavailable"; return o; }
    if (e.empty()) { o.verified = true; return o; }
    if (h.inhibited(s.history)) { o.error = "history_inhibited_or_grouped_at_close"; return o; }
    if (const unsigned n = h.pendingReceipts()) { (void)n; o.error = "item_receipts_still_pending_retain_them_inside_the_transaction"; return o; }
    if (h.top(s.history) != e.front()) { o.error = "undo_top_is_not_the_newest_transaction_entry"; return o; }
    for (void* x : e) if (!h.foldable(x)) { o.error = "foreign_or_not_done_history_entry_in_transaction_range"; return o; }
    size_t held = 0;
    for (; held < e.size(); ++held) if (!h.retain(e[held])) break;
    if (held != e.size()) {
        while (held) h.release(e[--held]);
        o.error = "transaction_history_entry_could_not_be_retained";
        return o;
    }
    void* keep = e.back();
    bool moved = true;
    for (size_t i = e.size() - 1; moved && i-- > 0;) moved = h.move(keep, e[i]);   // E2..EN, push order
    if (!moved) {
        for (void* x : e) h.release(x);
        o.error = "native_command_move_faulted_partial_fold_stack_unchanged";
        return o;
    }
    o.folded = true;
    const bool labelled = h.label(keep, label);
    for (size_t i = 0; i + 1 < e.size(); ++i) {                                      // newest first
        if (h.remove(s.history, e[i])) ++o.removed; else ++o.emptyLeft;
    }
    for (void* x : e) h.release(x);
    o.verified = labelled && !o.emptyLeft && h.top(s.history) == keep && h.labelled(keep, label);
    if (!o.verified) o.error = !labelled ? "label_not_applied" : o.emptyLeft ? "emptied_entries_left_on_stack" : "fold_readback_mismatch";
    return o;
}

}  // namespace bridge_undo_fold
