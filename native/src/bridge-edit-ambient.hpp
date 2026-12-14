#pragma once
// Deploy 36/37. The AMBIENT EDIT CONTEXT: inside a transaction every write family's Submit joins ONE host edit
// aggregate in mode 1 (execute on add, one Submit -> one history entry), the way Cubase's own multi-object edits do.
// Outside a transaction every helper below makes exactly the call the family made before (same slot, same args).
//
// Requires `slot<F>(void*,int)` and <windows.h> (declared before this header everywhere it is included).
//
// How a family joins without changing its own logic (Cubase15.exe 15.0.30, see NOTES Deploy 36/37):
//   * The family still looks up its PRIVATE aggregate, sets mode 0, Adds (queued, nothing executes) and runs every
//     pre-commit check unchanged. At Submit, `bridge_edit::submit` takes the private aggregate's queued macro
//     ([edit+0x18]), clears that field (exactly what Submit does) and hands the macro to the AMBIENT aggregate's add
//     path 0x3183740 (base = iface-0x10; [base+0x20] = mode, [base+0x28] = macro). In mode 1 that calls 0x316b430:
//     setState(0), do (vt+0xc8), and setState(1) ONLY when do returned true -- then it appends the child to the
//     ambient macro WHATEVER the result (disassembled, build 37). So a failed child sits in the ambient macro with a
//     state != 1. MMacroCommand undo (0x316e420) undoes only children whose state == 1 (`[child+0x10]->vt[4]() == 1`)
//     and then sets EVERY child to 2, so a later redo would replay the failed child. Build 37 therefore reads the
//     child's state after every join; a failed child TAINTS the ambient macro: it is never committed, only rolled
//     back (where it is skipped, never undone twice) -- B2.
//   * The family's post-Submit history check reads "undo top" through `bridge_edit::top`: while the ambient context
//     is open it answers a SHADOW entry (a real GUndoEntry labelled with the family's label, state 1, never pushed).
//   * History Undo/Redo (slots 5/6) on the transaction's project history are BLOCKED while a bracketed transaction
//     runs (shared AND merged -- B1): the item fails and the transaction rolls back.
//   * The transaction ends with ONE Submit of the ambient aggregate or a rollback (the ambient macro's own undo,
//     state 2, release -- nothing reaches the history).
//   * Every native call is SEH-guarded through `sehFilter`: a fault records HOST FAULT, after which the transaction
//     makes no further host call except reads and reports an unknown state (H5).
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace bridge_edit {

// ---- host fault record (H5) --------------------------------------------------------------------------------
struct Fault {
    bool any = false;
    unsigned long code = 0;
    unsigned long long addressRva = 0;   // faulting address minus the Cubase image base (0 if outside it)
    const char* where = nullptr;
};
inline Fault& fault() { static Fault f; return f; }
inline void noteFault(unsigned long code, const void* address, const char* where) {
    Fault& f = fault();
    if (f.any) return;
    f.any = true; f.code = code; f.where = where;
    const auto image = reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr));
    const auto a = reinterpret_cast<unsigned long long>(address);
    f.addressRva = a > image && a - image < 0x10000000ULL ? a - image : 0;
}
// Deploy 38 (N6): the marker a helper raises to stop the FAMILY's own routine right after a host fault recorded
// inside a primitive. Raised only while a transaction item runs under sehWriteSnapshot's __try (itemDepth > 0).
constexpr unsigned long kFaultAbort = 0xE0B38F00UL;
inline int& itemDepth() { static int d = 0; return d; }
// __except filter for every host call: records the fault; never handles stack overflow / breakpoints (L6).
// R70 (build 49): set by project_history.inc. Called from the fault filter so the read cache never outlives a fault
// (under /EHsc the NativeRegionCacheScope destructors of the faulting frames are not guaranteed to run).
inline void (*&readCacheResetHook())() { static void (*h)() = nullptr; return h; }
inline int sehFilter(EXCEPTION_POINTERS* e, const char* where) {
    const unsigned long code = e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionCode : 0;
    if (code == EXCEPTION_STACK_OVERFLOW || code == EXCEPTION_BREAKPOINT || code == EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    if (code == kFaultAbort) return fault().any ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;   // already recorded
    noteFault(code, e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionAddress : nullptr, where);
    if (readCacheResetHook()) readCacheResetHook()();   // R70: no stretch survives a fault
    return EXCEPTION_EXECUTE_HANDLER;
}
// N6: after a recorded fault, a family must not take one more step -- leave its routine now.
inline void abortIfFault() {
    if (fault().any && itemDepth() > 0) RaiseException(kFaultAbort, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

// Host primitives. Real ones: bridge-edit-ambient-host.inc. Test ones: thirtysixth_shared_edit_test.cpp.
// Every function that calls host code returns false / -1 on a fault (and records it through sehFilter).
struct Native {
    bool (*openAggregate)(void** aggregate, int* originalMode);  // look up + verify + setMode(1)
    void (*releaseAggregate)(void* aggregate, int originalMode);  // restore the mode (macro empty), release
    void* (*takeQueued)(void* privateEdit);                        // [edit+0x18] -> nullptr, returns it (null = empty)
    bool (*sameClass)(void* privateEdit);                          // the private aggregate is the stock class
    bool (*ambientModeIsExecute)(void* aggregate);                 // mode field == 1 (re-checked before every join)
    bool (*addExecuted)(void* aggregate, void* macro);             // 0x3183740 in mode 1: execute + append (always)
    int (*childState)(void* child);                                // [child+0x10]->vt[4]: 1 = done; -1 = fault
    bool (*ambientMacroClassOk)(void* aggregate);                  // [agg+0x18] is MMacroCommand with pinned undo/state
    void* (*newShadow)(const wchar_t* label);                      // a labelled, done, never-pushed GUndoEntry
    void (*releaseEntry)(void* entry);
    bool (*submitAmbient)(void* aggregate, void* project, const wchar_t* label);
    bool (*rollbackAmbient)(void* aggregate);                      // undo the ambient macro, drop it
    bool (*hasAmbientMacro)(void* aggregate);
    void (*retainProject)(void* project);
    void (*releaseProject)(void* project);
    void (*originalSubmit)(void* edit, void* project, const wchar_t* label);   // slot 4, as the family did
};

struct Context {
    bool active = false;
    int depth = 0;
    unsigned long long owner = 0;        // transaction request id
    void* aggregate = nullptr;           // ambient aggregate (iface)
    int originalMode = 0;                // restored before release (M3)
    void* history = nullptr;             // project history the transaction belongs to
    void* project = nullptr;             // first project passed to a joined Submit (retained)
    const Native* native = nullptr;
    void* shadowTop = nullptr;           // newest shadow entry
    std::vector<void*> shadows;          // every shadow made (one per joined Submit)
    size_t deferred = 0;                 // Submits that joined
    size_t emptySubmits = 0;             // Submits with nothing queued (no-op, as before)
    size_t foreignSubmits = 0;           // Submits that could not join (went to Cubase directly)
    size_t failedChildren = 0;           // joined children whose native do failed (B2): macro tainted, never committed
    bool blockedStep = false;            // a history Undo/Redo was refused while open
    bool joinFault = false;              // the join could not be made (mode lost, self-submit, host fault)
    bool macroClassChecked = false;      // H2: the ambient macro class was pinned at the first join
    bool macroClassOk = true;
    unsigned long long lastExecuteUs = 0;
    unsigned long long totalExecuteUs = 0;
};

inline Context& ctx() { static Context c; return c; }
inline bool active() { return ctx().active && ctx().depth > 0; }

// The project history a bracketed transaction (shared OR merged) protects: Undo/Redo on it are refused (B1).
inline void*& guardedHistory() { static void* h = nullptr; return h; }

inline unsigned long long nowUs() {
    LARGE_INTEGER f{}, t{};
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    return f.QuadPart ? (unsigned long long)(t.QuadPart * 1000000 / f.QuadPart) : 0;
}

// ---- codemod targets ----------------------------------------------------------------------------------------
// R1  slot<Submit>(E,4)(E,P,L)          -> bridge_edit::submit(E,P,L)
inline void submit(void* edit, void* project, const wchar_t* label) {
    Context& c = ctx();
    if (!active() || !c.native) {
        using Submit = void (*)(void*, void*, const wchar_t*);
        slot<Submit>(edit, 4)(edit, project, label);
        return;
    }
    if (fault().any) { c.joinFault = true; abortIfFault(); return; }   // after a host fault: no host call at all (N6)
    // The broker hands every lookup its own aggregate; if it ever handed back the ambient one, the family's own
    // setMode(0) would already have changed it -- refuse to join (the item fails and the transaction rolls back).
    if (edit == c.aggregate) { c.joinFault = true; return; }
    if (!c.native->sameClass(edit)) { ++c.foreignSubmits; c.native->originalSubmit(edit, project, label); return; }
    if (!c.native->ambientModeIsExecute(c.aggregate)) { c.joinFault = true; return; }   // M3: never queue silently
    void* macro = c.native->takeQueued(edit);
    if (!macro) { ++c.emptySubmits; return; }    // stock Submit with nothing queued does nothing either
    if (!c.project && project) { c.native->retainProject(project); c.project = project; }
    const unsigned long long t0 = nowUs();
    const bool joined = c.native->addExecuted(c.aggregate, macro);   // takes the reference, appends ALWAYS
    c.lastExecuteUs = nowUs() - t0;
    c.totalExecuteUs += c.lastExecuteUs;
    abortIfFault();
    if (!joined) { c.joinFault = true; return; }
    // N5: the child's state FIRST (a class mismatch below must never hide a failed child from close()); N8: the host
    // primitive checks the child's class before the virtual call (unknown class = not 1 = failed).
    const int state = c.native->childState(macro);                    // B2: did the child's do succeed?
    abortIfFault();
    if (state != 1) ++c.failedChildren;
    if (!c.macroClassChecked) {                                       // H2: pin the class before anything relies on it
        c.macroClassChecked = true;
        c.macroClassOk = c.native->ambientMacroClassOk(c.aggregate);
        abortIfFault();
    }
    if (state != 1 || !c.macroClassOk) { c.joinFault = true; return; }   // tainted: rollback only, no shadow
    ++c.deferred;
    if (void* s = c.native->newShadow(label)) { c.shadows.push_back(s); c.shadowTop = s; }
    abortIfFault();
}

template <class F>
using Ret = decltype(std::declval<F>()(nullptr));

// R2  slot<Entry>(H,7)(H)  -> bridge_edit::top<Entry>(H)
template <class F>
inline Ret<F> top(void* history) {
    Context& c = ctx();
    abortIfFault();
    if constexpr (std::is_pointer_v<Ret<F>>) {
        if (active() && history && history == c.history && c.shadowTop) return reinterpret_cast<Ret<F>>(c.shadowTop);
    }
    return slot<F>(history, 7)(history);
}
// R3  slot<Entry>(H,8)(H)  -> bridge_edit::redo<Entry>(H)
template <class F>
inline Ret<F> redo(void* history) {
    Context& c = ctx();
    abortIfFault();
    if constexpr (std::is_pointer_v<Ret<F>>) {
        if (active() && history && history == c.history && c.deferred) return nullptr;
    }
    return slot<F>(history, 8)(history);
}
// R4  slot<Flag>(H,5|6)(H) -> bridge_edit::step<Flag>(H,5|6)
template <class F>
inline Ret<F> step(void* history, int index) {
    Context& c = ctx();
    abortIfFault();
    if (history && ((active() && history == c.history) || history == guardedHistory())) {
        c.blockedStep = true;
        if constexpr (std::is_void_v<Ret<F>>) return; else return Ret<F>{};
    }
    return slot<F>(history, index)(history);
}

// ---- receipts inside a transaction --------------------------------------------------------------------------
// Owner's rule: a receipt must not block unrelated writes. Build 37 (M4): only in a BRACKETED transaction (shared or
// merged; never per_item), only while every earlier item succeeded, a receipt that an EARLIER item of the same transaction left does not block the next
// item. A pure "*_unknown" receipt (unknown write result) always blocks, as do receipts pending when the transaction
// began, an incomplete (overflowing) inventory and a dispatch in flight. At the end of a bracketed transaction the
// receipts its items created are RETIRED (H3): the transaction's one entry / rollback replaces them, and they would
// otherwise point at shadow entries that can never be retained or undone.
struct TxReceipts {
    bool on = false;                     // a transaction is running
    bool filter = false;                 // shared + no failure so far: earlier items' receipts do not block
    bool snapshot = false;
    std::vector<std::pair<std::string, unsigned long long>> preexisting;
    std::vector<std::string> noted;
};
inline TxReceipts& txr() { static TxReceipts t; return t; }
using PendingList = std::vector<std::pair<std::string, unsigned long long>>;
// Set by the real inventory (native-project-activation-pending.inc) or a test: the raw pending list.
inline bool (*&pendingHook())(PendingList&) { static bool (*h)(PendingList&) = nullptr; return h; }
// Set by bridge-receipt-retire.inc or a test: clear ONE receipt kind exactly as bridge stop does. false = no retirer.
inline bool (*&retireHook())(const char* name) { static bool (*h)(const char*) = nullptr; return h; }
// R56 (build 47): what undoes a kind's change once its receipt is retired: "cubase_edit_undo" (the change is a project
// History entry), "mixconsole_history", or "none" (the receipt is the ONLY undo route). nullptr = unknown kind (treated
// as "none"). Set by bridge-receipt-retire.inc or a test.
inline const char* (*&undoAfterRetainHook())(const char* name) { static const char* (*h)(const char*) = nullptr; return h; }
// R9 (build 42): undo ONE outside-History receipt kind through the family's own exact receipt undo (it restores the
// recorded before-state and clears the receipt). true = undone and verified. Not set = no family undo is callable from
// a transaction yet: such receipts are kept pending (the family's own undo_/restore_ op still works) and reported.
inline bool (*&outsideUndoHook())(const char* name) { static bool (*h)(const char*) = nullptr; return h; }
// R20 (build 43): an outside-History family keeps ONE receipt slot and gates on it directly. Inside a bracketed
// transaction the receipt an EARLIER item of the same kind left is moved out of the slot into the transaction's stash
// before the next item runs (so the family's own gate passes) and stays the transaction's until the end: commit
// destroys it (retired), rollback moves it back into the empty slot and runs that receipt's own undo, newest first.
// Anything that cannot go back into its slot is PARKED: listed by the pending inventory under its kind, never lost.
// action: 0 = take the slot's receipt into *handle, 1 = put *handle into the EMPTY slot, 2 = destroy *handle.
inline bool (*&stashHook())(const char* kind, void** handle, int action) { static bool (*h)(const char*, void**, int) = nullptr; return h; }
struct Stashed { std::string kind; unsigned long long serial = 0; size_t item = 0; void* handle = nullptr; };
inline std::vector<Stashed>& stashed() { static std::vector<Stashed> v; return v; }   // inside the running transaction
inline std::vector<Stashed>& parked() { static std::vector<Stashed> v; return v; }    // left over: reported pending
inline bool unstash(Stashed& s) { return stashHook() && s.handle && stashHook()(s.kind.c_str(), &s.handle, 1); }
// The end of every transaction: whatever is still stashed goes back to its slot, or is parked (never dropped).
inline void unstashOrPark() {
    auto& v = stashed();
    for (size_t i = v.size(); i-- > 0;) { if (!unstash(v[i])) parked().push_back(v[i]); }
    v.clear();
}
inline void destroyStashed(size_t item, const std::string& kind) {
    auto& v = stashed();
    for (size_t i = v.size(); i-- > 0;)
        if (v[i].item == item && v[i].kind == kind) { if (stashHook()) stashHook()(v[i].kind.c_str(), &v[i].handle, 2); v.erase(v.begin() + long(i)); }
}
inline void destroyParked(const char* kind) {   // bridge stop only: clears every parked copy of the kind
    auto& v = parked();
    for (size_t i = v.size(); i-- > 0;)
        if (v[i].kind == kind) { if (stashHook()) stashHook()(v[i].kind.c_str(), &v[i].handle, 2); v.erase(v.begin() + long(i)); }
}
// R28 (build 44): a later transaction committing the same kind no longer destroys an EARLIER transaction's parked
// receipt (retire() does not touch parked entries). Only the ledger release of that exact receipt (its project was
// closed) destroys it, by serial.
inline void destroyParkedSerial(const char* kind, unsigned long long serial) {
    auto& v = parked();
    for (size_t i = v.size(); i-- > 0;)
        if (v[i].kind == kind && v[i].serial == serial) { if (stashHook()) stashHook()(v[i].kind.c_str(), &v[i].handle, 2); v.erase(v.begin() + long(i)); }
}
// R29 (build 44): a parked receipt stays undoable by the bridge: restore_parked_receipt moves it back into the
// family's EMPTY slot (the same move the transaction uses), after which the family's own undo_ op (receipt=<serial>)
// matches it again. 1 = restored, 0 = no such parked receipt, -1 = the family slot holds another receipt (undo or
// retain that one first), -2 = no stash hook.
inline int restoreParked(const char* kind, unsigned long long serial) {
    if (!stashHook()) return -2;
    auto& v = parked();
    for (size_t i = v.size(); i-- > 0;)
        if (v[i].kind == kind && v[i].serial == serial) {
            if (!unstash(v[i])) return -1;
            v.erase(v.begin() + long(i));
            return 1;
        }
    return 0;
}

// d40 live (build 42): set by the request wrapper for a write
// while the transport records (a take is open and the project History is grouped). A family that honours it runs its
// edit WITHOUT its own History bracket, verifies by content read-back, owns no entry and keeps no receipt; Cubase's own
// Undo is the safety net. `groupedBlocks(flag)` = the History-idle guard: grouped blocks unless a take is recording.
inline bool& recordingWrite() { static bool r = false; return r; }
// Build 46a (live d44 item 3): set by the request wrapper
// for a READ-ONLY op while the transport records. Every "project History idle" gate goes through historyBusy(), which
// then ignores the group the take holds open. False for every write, so write paths behave exactly as before.
inline bool& readDuringTake() { static bool r = false; return r; }
inline bool historyBusy(bool grouped) { return grouped && !readDuringTake(); }
inline bool groupedBlocks(bool grouped) { return grouped && !recordingWrite(); }
// build 43: the reply fields of a family write made during a take (no History bracket of its own; content read-back).
// verified -> applied, no receipt; unchanged -> Cubase did not apply it: its answer is passed through, no receipt;
// anything else keeps the family's unknown receipt. withError adds the "error" key for replies that have none.
// build 44 (R24): receiptExists=false for families that keep no unknown/unowned receipt (note batch, note time,
// controller edit, CC envelope): then an unknown effect says receipt_kept:false + effect_unknown_no_receipt:true.
// R26: take_effect_unknown lets a transaction list the item in items_effect_unknown_while_recording.
inline void takeReplyFields(FILE* f, bool verified, bool unchanged, bool withError, bool receiptExists = true) {
    const bool unknown = !verified && !unchanged;
    fprintf(f, ",\"undo_bracket\":\"unavailable_while_recording\",\"verified_by\":\"content_read_back\",\"receipt_kept\":%s,"
               "\"cubase_did_not_apply_while_recording\":%s,\"take_effect_unknown\":%s,\"effect_unknown_no_receipt\":%s",
            unknown && receiptExists ? "true" : "false", (!verified && unchanged) ? "true" : "false",
            unknown ? "true" : "false", unknown && !receiptExists ? "true" : "false");
    if (withError)
        fprintf(f, ",\"error\":%s", verified ? "null" : unchanged ? "\"cubase_did_not_apply_the_edit_while_recording\""
                                   : receiptExists ? "\"edit_effect_unverified_while_recording_receipt_kept\""
                                                   : "\"edit_effect_unknown_while_recording_no_receipt\"");
}

inline void beginReceipts() {
    txr() = TxReceipts{};
    TxReceipts& t = txr();
    t.on = true;
    PendingList now;
    if (pendingHook() && pendingHook()(now)) { t.preexisting = std::move(now); t.snapshot = true; }
}
inline void endReceipts() { txr() = TxReceipts{}; }
inline bool pureUnknown(const std::string& n) {
    const auto ends = [&](const char* s) { const size_t k = strlen(s); return n.size() >= k && n.compare(n.size() - k, k, s) == 0; };
    return ends("_unknown") && !ends("_or_unknown") && n.find("including_unknown") == std::string::npos;
}
inline bool wasPending(const std::string& n, unsigned long long id) {
    for (const auto& e : txr().preexisting) if (e.first == n && e.second == id) return true;
    return false;
}

template <class P>   // P = NativeActivationPending: names[], receiptIds[], count, overflow, add()
inline P filterPending(const P& raw) {
    TxReceipts& t = txr();
    if (!t.on || !t.filter || !t.snapshot || raw.overflow) return raw;
    P kept;
    for (unsigned i = 0; i < raw.count; ++i) {
        const std::string n = raw.names[i] ? raw.names[i] : "";
        const bool blocks = n == "native_command_dispatch_in_flight" || pureUnknown(n) || wasPending(n, raw.receiptIds[i]);
        if (blocks) { kept.add(true, raw.names[i], raw.receiptIds[i]); continue; }
        bool listed = false; for (auto& s : t.noted) listed = listed || s == n;
        if (!listed) t.noted.push_back(n);
    }
    return kept;
}

// H3: re-read the inventory after retiring: `stillPending` = receipts created by the transaction that are STILL pending
// afterwards (not covered, no retirer, or the retirer kept it) -- listed in the reply, never hidden.
// Invariant reported by the transaction: after == before (the count when the transaction began).
struct RetireResult { bool inventoryOk = false; size_t before = 0, after = 0; std::vector<std::string> retired, stillPending; };
// Deploy 38 (N1): retire ONLY the kinds in `covered` -- the caller passes the kinds whose every creating item's change
// is provably in the verified transaction entry or provably reverted by a completed rollback (possibly none). A kind
// that also has a receipt pending from before the transaction is never retired (the retirer clears the whole kind).
inline RetireResult retireTransactionReceipts(const std::vector<std::string>& covered) {
    RetireResult r;
    TxReceipts& t = txr();
    r.before = t.preexisting.size();
    PendingList now;
    if (!t.snapshot || !pendingHook() || !pendingHook()(now)) return r;
    for (const auto& e : now) {
        if (wasPending(e.first, e.second) || e.first == "native_command_dispatch_in_flight") continue;
        bool want = false; for (auto& k : covered) want = want || k == e.first;
        bool older = false; for (auto& p : t.preexisting) older = older || p.first == e.first;
        if (!want || older) continue;
        bool done = false; for (auto& s : r.retired) done = done || s == e.first;
        if (!done && retireHook() && retireHook()(e.first.c_str())) r.retired.push_back(e.first);
    }
    PendingList after;
    r.inventoryOk = pendingHook()(after);
    r.after = after.size();
    for (const auto& e : after) {
        if (wasPending(e.first, e.second)) continue;
        bool listed = false; for (auto& s : r.stillPending) listed = listed || s == e.first;
        if (!listed) r.stillPending.push_back(e.first);
    }
    return r;
}

// Build 41 (live d38, B): a receipt that an EARLIER item of the SAME bracketed transaction created must not block a
// later item -- including families that gate on their own receipt variable directly (markers, channel automation
// points, ...), which the inventory filter above cannot reach. Before item k runs, the kinds earlier items created
// are retired exactly as bridge stop clears them (the transaction's one entry / its rollback replaces them). Never a
// kind that was pending before the transaction, never a pure *_unknown result, never a dispatch in flight; only
// while the filter is on (bracketed, no failure so far). Kinds without a retirer keep the build-37 filter behaviour.
inline void retireEarlierItemReceipts(const std::vector<std::string>& kinds, std::vector<std::string>& retiredOut) {
    TxReceipts& t = txr();
    if (!t.on || !t.filter || !t.snapshot || kinds.empty() || !pendingHook() || !retireHook()) return;
    PendingList now;
    if (!pendingHook()(now)) return;
    for (const auto& e : now) {
        if (e.first == "native_command_dispatch_in_flight" || pureUnknown(e.first) || wasPending(e.first, e.second)) continue;
        bool want = false; for (auto& k : kinds) want = want || k == e.first;
        bool older = false; for (auto& p : t.preexisting) older = older || p.first == e.first;
        bool done = false; for (auto& s : retiredOut) done = done || s == e.first;
        // d42 live (build 45): a kind retired once is retired AGAIN when a later item created a new receipt of it (the 3rd
        // create_marker in one transaction was refused by the marker family's own receipt gate); it is listed once.
        if (!want || older) continue;
        if (retireHook()(e.first.c_str()) && !done) retiredOut.push_back(e.first);
    }
}

// ---- lifecycle (used only by bridge-transaction.inc) --------------------------------------------------------
// Release everything the context holds. `native` = false after a host fault: NO host call (references leak).
inline void reset(bool native = true) {
    Context& c = ctx();
    const Native* n = c.native;
    if (n && native) {
        for (void* s : c.shadows) if (s) n->releaseEntry(s);
        if (c.project) n->releaseProject(c.project);
        if (c.aggregate) n->releaseAggregate(c.aggregate, c.originalMode);
    }
    c = Context{};
}

struct CloseResult {
    bool submitted = false, rolledBack = false, hadMacro = false, nativeOk = true, skipped = false;
    bool rollbackFailedCommitted = false;   // H2: the rollback could not run; committed instead (one undoable entry)
    unsigned long long us = 0;
};

// commit: one Submit of everything that joined; otherwise roll back. Always leaves the context cleared.
// A tainted macro (a failed child, B2) is never committed; a host fault means no host call at all (H5).
// P1 (build 39): undoIfSubmitFails -- used by seal(): when the Submit of a segment fails, the segment's edits are undone
// by the macro's own undo, so nothing stays applied without an entry (rolledBack reports whether that worked).
inline CloseResult close(bool commit, const wchar_t* label, bool undoIfSubmitFails = false) {
    CloseResult r;
    Context& c = ctx();
    if (!c.native || !c.aggregate) { reset(!fault().any); return r; }
    c.active = false;                    // from here on every helper is a plain pass-through again
    if (fault().any) { r.skipped = true; r.nativeOk = false; reset(false); return r; }
    r.hadMacro = c.native->hasAmbientMacro(c.aggregate);
    const unsigned long long t0 = nowUs();
    if (r.hadMacro) {
        if (commit && !c.failedChildren) {
            r.nativeOk = c.native->submitAmbient(c.aggregate, c.project, label); r.submitted = r.nativeOk;
            if (!r.submitted && undoIfSubmitFails && !fault().any && c.native->hasAmbientMacro(c.aggregate))
                r.rolledBack = c.native->rollbackAmbient(c.aggregate) && !fault().any;
        }
        else {
            r.nativeOk = c.native->rollbackAmbient(c.aggregate); r.rolledBack = r.nativeOk;
            if (!r.nativeOk && !fault().any && !c.failedChildren && c.native->hasAmbientMacro(c.aggregate)) {   // H2 fallback (N5: never a failed child)
                r.submitted = c.native->submitAmbient(c.aggregate, c.project, label ? label : L"MCP transaction (rollback unavailable)");
                r.rollbackFailedCommitted = r.submitted;
            }
        }
    }
    r.us = nowUs() - t0;
    reset(!fault().any);
    return r;
}

inline bool open(const Native* n, void* history, unsigned long long owner, const char** why);
// Deploy 38 (H6/N4): SEAL -- commit what joined so far as its own entry and continue in a fresh ambient aggregate, so an
// item that pushes its own history entry lands AFTER the earlier joined edits (time order kept; the build-35 fold
// merges the entries at the end). false = nothing sealed (failed child / join fault / no context) or the Submit failed.
// `reopened` = a fresh ambient context is active again.
inline bool seal(const wchar_t* label, CloseResult& cr, bool& reopened) {
    Context& c = ctx();
    reopened = false;
    if (!c.native || !c.aggregate || !c.active || c.failedChildren || c.joinFault || fault().any) return false;
    const Native* n = c.native;
    void* history = c.history;
    const unsigned long long owner = c.owner;
    cr = close(true, label, true);
    if (!cr.submitted || fault().any) return false;
    const char* why = nullptr;
    reopened = open(n, history, owner, &why);
    return true;
}
inline bool open(const Native* n, void* history, unsigned long long owner, const char** why) {
    *why = nullptr;
    if (ctx().active || ctx().depth || ctx().aggregate) {             // L5: a stale context is rolled back, never dropped
        close(false, nullptr);
        *why = "stale_ambient_context_rolled_back_refused";
        return false;
    }
    if (!n || !history) { *why = "no_native_edit_host_or_history"; return false; }
    void* aggregate = nullptr;
    int originalMode = 0;
    if (!n->openAggregate(&aggregate, &originalMode) || !aggregate) { *why = "ambient_mode1_aggregate_unavailable"; return false; }
    Context& c = ctx();
    c.native = n; c.aggregate = aggregate; c.originalMode = originalMode; c.history = history; c.owner = owner; c.depth = 1; c.active = true;
    return true;
}

}  // namespace bridge_edit
