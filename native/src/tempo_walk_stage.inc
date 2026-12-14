// The stage record for the tempo project walk: WHICH STEP the walk stopped at.
//
// WHY THIS IS ITS OWN COMPONENT, and the reason is a build failure rather than tidiness. The struct used
// to live in `transport_object_probe.inc` (component 30) while its only reader is `tempo_native.inc`
// (component 15) -- and that reader needs the type COMPLETE, because it reads the member fields to emit
// them. A forward declaration is not enough for that: a member of incomplete type is a hard error (the
// compiler must know the size), and `C2027: use of undefined type` follows every field access.
//
// The cascade that produced is worth recording, because it sent readers after faults that were not
// there. The build stopped eighteen times across two attempts, and the SAME missing definition surfaced
// as four different-looking errors:
//
//   C2065 'TempoWalkStage': undeclared identifier            -- the type was never named before use
//   C2660 objectProbeFindTempoInterface: does not take 7 args -- an ill-formed declaration is DROPPED,
//                                                                so the call resolves against nothing and
//                                                                the only describable difference is arity
//   C2027 use of undefined type 'TempoWalkStage'             -- the fields were read on a pointer to an
//                                                                incomplete type
//   C2039 'stage': is not a member of 'TempoProjectRead'     -- a by-value member of incomplete type
//
// So the type moves to the EARLIEST position any of its users needs, which is what a type's own
// translation-unit position is for. The definition is unchanged from `transport_object_probe.inc`.
//
// THE INCLUDE IS GUARDED SO THIS FILE STILL COMPILES STANDALONE, the idiom the generator defines
// `CODEX_BRIDGE_WHOLE` for: in the whole-bridge build the index has already pulled this in, and
// `transport_object_probe.inc` (which also includes it) does not pull it in twice.
#ifndef CODEX_BRIDGE_WHOLE
#include "tempo_walk_stage.inc"
#endif

// Fields are counts of how far the walk got, PLUS a name for the stage that ended it. `stoppedAt` is the
// load-bearing one: `matches:0` on its own has four distinct causes with four different repairs (the IID
// was unreadable / the project query failed / the root yielded no iterator / nothing answered), and
// before this record all four produced the same reply, so the fix had to be guessed.
struct TempoWalkStage {
    int idReadable;         // 1: the IID was readable
    int rootQueryOk;        // 2: project->query(genericEventID) returned OK with a non-null root
    int iteratorOk;         // 3: slot(root,28) returned an iterator
    int rootEntriesVisited; // 4: top-level children pulled from the root iterator (0..128)
    int rootsAnsweringEventId; // 5: children whose own query(genericEventID) answered
    int elementIteratorsOk;    // 6: of those, how many yielded an element iterator
    int elementsVisited;       // 7: elements pulled from all element iterators
    int elementsAnsweringTempoIid; // 8: elements whose query(tempoIid) returned OK
    // `vtableRejected` WAS DROPPED IN THE MOVE, and the build is what caught it: `C2039:
    // 'vtableRejected': is not a member of 'TempoWalkStage'` at BOTH read sites (`tempo_native.inc`
    // and `transport_object_probe.inc`). A struct relocated by hand loses exactly this kind of field --
    // one that only some readers touch -- and had it been present with the wrong TYPE instead of
    // missing, the result would have been a silent wrong number rather than two compile errors. The
    // definition is otherwise identical to the one that was in `transport_object_probe.inc`.
    int vtableRejected;        // 9: QI hits rejected because the vtable was neither pinned RVA
    const char* stoppedAt;     // a NAME for the stage that ended the walk
};
