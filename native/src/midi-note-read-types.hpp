#pragma once
// Build 46a (R46): the MIDI note snapshot types, split out of midi_notes_read.inc unchanged so the offline
// contract test (fortysixth_midi_reset_test.cpp) runs the real types. MidiNoteRead holds a GrowArray (std::deque)
// and a GrowIdIndex (std::unordered_map): it is NOT trivially copyable, so it must never be cleared or copied with
// memset/memcpy (build 45 did, 27+4 sites: container corruption and leaks). Reset only with midiNoteReadReset.
#include <cstdint>
#include <type_traits>
#include "bridge-grow-array.hpp"

struct MidiNoteRow {
    int pitch = 0;
    int velocity = 0;
    double velocityNormalized = 0.0;
    bool valuesRead = false;
    const char* valuesError = "not_a_classified_note";
    double start = 0.0;
    double duration = 0.0;
    bool timeRead = false;
    bool vtableMatchesNoteClass = false;
    bool vtableMatchesNoteFactory = false;
    bool isController=false,controllerValuesRead=false;
    int controller=0,controllerValue=0;double controllerNormalized=0;
    const char* controllerError="not_a_classified_controller";
    uintptr_t eventId=0;
    void* vtableRaw = nullptr;
    unsigned long long vtableRva = 0;
    bool vtableInHostImage = false;
    // Build 51: stored native ticks of a Note (main+0x58 start relative to the Part context origin, main+0xb8 length),
    // read from the pinned layout. R80: a start-only move keeps the TICK length; seconds are not compared for it.
    double nativeStart = 0.0;
    double nativeLength = 0.0;
    bool nativeRead = false;
};

struct MidiNoteRead {
    GrowArray<MidiNoteRow> rows;        // build 45: heap rows, grows on demand (was MidiNoteRow rows[512])
    GrowIdIndex rowIndex;               // build 45: id -> row cache for before/after compares
    int count = 0;
    int notes = 0;
    int otherChildren = 0;
    int factoryMatches = 0;
    bool truncated = false;
    bool timeUnreadable = false;
    // DIAGNOSTIC, added 2026-10-20 (round 70): the reader answered `note_children: 0` with exactly one
    // child in a part that CONTAINS a note, so the child's real vtable is the one fact the reply was
    // not carrying. These two fields report it as RVAs, so the classifier can be corrected from a
    // measurement instead of from a guess about which of the constructor's three vtables is the note one.
    uintptr_t firstChildVtable = 0;
    uintptr_t firstOtherVtable = 0;
};

static_assert(!std::is_trivially_copyable_v<MidiNoteRead>, "MidiNoteRead holds containers: reset with midiNoteReadReset, never memset");
static_assert(std::is_trivially_copyable_v<MidiNoteRow>, "MidiNoteRow rows are compared byte-wise (growBytesEqual)");
// Value reset: destroys the containers properly and starts an empty snapshot (rows, index, counters).
static inline void midiNoteReadReset(MidiNoteRead& r) { r = MidiNoteRead(); }
