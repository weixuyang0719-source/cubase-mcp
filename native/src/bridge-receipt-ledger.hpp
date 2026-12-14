#pragma once
// Build 41 (live d38, A): a receipt whose project is CLOSED is released automatically.
//
// Every receipt family pins the project it was written in; once that project is closed no retain_/undo_/acknowledge_
// op can match it (they all require the receipt's project to be the active one), so before this build it blocked the
// family -- or every write -- until Cubase restarted (live: a leaked marker receipt refused every create_marker).
//
// The ledger remembers, for every pending receipt (kind, id) that APPEARED across one bridge write op, the root of
// the project that was active when it appeared. Before each write op it re-reads the host's open-project list
// (ProjectManager list, project-activation-readonly.hpp, memory reads only); a ledger row whose root is no longer in
// that list -- read completely and consistently, with the active root equal to the broker's current project -- is
// released through the same retirer a bridge stop / transaction uses (bridge-receipt-retire.inc). Nothing is released
// when the list cannot be read, when the receipt was pending before the ledger saw it appear (no root known), while a
// transaction is running, after a host fault, or for a kind with no retirer (it stays pending and is listed).
// Pure logic; the host reads are hooks (tests install fakes).
#include <cstdint>
#include <string>
#include <vector>
#include "bridge-edit-ambient.hpp"

namespace bridge_receipt_ledger {

struct Row { std::string kind; unsigned long long id = 0; uintptr_t root = 0; };
struct Released { std::string kind; unsigned long long id = 0; uintptr_t root = 0; bool retired = false; };
struct State {
    std::vector<Row> rows;
    std::vector<Released> released;   // most recent last, capped
    unsigned long long sweeps = 0, skippedUnreadable = 0;
    bool disabled = false;             // set after a fault inside a sweep (no further host reads)
};
inline State& state() { static State s; return s; }

// hooks: current broker project root (0 = none), and the complete open-project root list (false = not read).
inline uintptr_t (*&currentRootHook())() { static uintptr_t (*h)() = nullptr; return h; }
inline bool (*&openRootsHook())(std::vector<uintptr_t>& roots, uintptr_t& activeRoot) {
    static bool (*h)(std::vector<uintptr_t>&, uintptr_t&) = nullptr; return h;
}

// Build 55 (Round 22 HIGH): the retirer for a receipt whose project is CLOSED (abandons, never releases, host references
// of the dead project; covers every kind, plug-in / instrument / preset loads included). Null: retireHook as before.
inline bool (*&closedRetireHook())(const char* kind, unsigned long long id) { static bool (*h)(const char*, unsigned long long) = nullptr; return h; }

inline bool same(const bridge_edit::PendingList& list, const std::string& kind, unsigned long long id) {
    for (const auto& e : list) if (e.first == kind && e.second == id) return true;
    return false;
}

// After one write op: rows for receipts that appeared get the active root; rows whose receipt is gone are dropped.
inline void observe(const bridge_edit::PendingList& before, const bridge_edit::PendingList& after, uintptr_t root) {
    State& s = state();
    for (size_t i = s.rows.size(); i-- > 0;)
        if (!same(after, s.rows[i].kind, s.rows[i].id)) s.rows.erase(s.rows.begin() + long(i));
    if (!root) return;
    for (const auto& e : after) {
        if (e.first == "native_command_dispatch_in_flight" || same(before, e.first, e.second)) continue;
        bool have = false;
        for (auto& r : s.rows) if (r.kind == e.first && r.id == e.second) { r.root = root; have = true; }
        if (!have) s.rows.push_back(Row{e.first, e.second, root});
    }
}

// Before one write op. Returns the number of receipts released.
inline size_t sweep() {
    State& s = state();
    if (s.disabled || s.rows.empty() || bridge_edit::txr().on || bridge_edit::fault().any) return 0;
    if (!bridge_edit::pendingHook() || !openRootsHook() || !currentRootHook()) return 0;
    ++s.sweeps;
    bridge_edit::PendingList now;
    if (!bridge_edit::pendingHook()(now)) { ++s.skippedUnreadable; return 0; }
    for (size_t i = s.rows.size(); i-- > 0;)
        if (!same(now, s.rows[i].kind, s.rows[i].id)) s.rows.erase(s.rows.begin() + long(i));
    if (s.rows.empty()) return 0;
    std::vector<uintptr_t> open;
    uintptr_t active = 0;
    if (!openRootsHook()(open, active) || active != currentRootHook()()) { ++s.skippedUnreadable; return 0; }
    size_t n = 0;
    for (size_t i = s.rows.size(); i-- > 0;) {
        const Row r = s.rows[i];
        bool isOpen = false; for (auto o : open) isOpen = isOpen || o == r.root;
        if (isOpen || !r.root) continue;
        // a kind may hold one receipt only: release only when no OTHER pending receipt of the kind has a live root
        bool shared = false;
        for (const auto& o : s.rows) if (o.kind == r.kind && o.id != r.id) { bool live = false; for (auto x : open) live = live || x == o.root; shared = shared || live; }
        if (shared) continue;
        const bool ok = closedRetireHook() ? closedRetireHook()(r.kind.c_str(), r.id) : bridge_edit::retireHook() && bridge_edit::retireHook()(r.kind.c_str());
        if (ok) bridge_edit::destroyParkedSerial(r.kind.c_str(), r.id);   // R28 (build 44): this receipt only
        s.released.push_back(Released{r.kind, r.id, r.root, ok});
        if (s.released.size() > 32) s.released.erase(s.released.begin());
        if (ok) { s.rows.erase(s.rows.begin() + long(i)); ++n; }
        else s.rows[i].root = 0;   // no retirer: listed once, stays pending (explicit control / restart)
    }
    return n;
}

}  // namespace bridge_receipt_ledger
