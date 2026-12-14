#pragma once
// Deploy 20: pure decision core of the channel automation lane creation receipt (no host access).
// Measured on deploy 19: three Sampler / Instrument lane creations (pan, mute) created the lane, kept the history
// boundary and added exactly one child, yet the single combined proof failed and no receipt action could release
// the receipt (only a Cubase restart did). The proof is now split into predicates; the structural part decides
// whether our own lane can be settled, the rest is reported.
#include <cstdint>

namespace p0_channel_lane_settle {

struct CreatedCheck {
    bool createdIsBound = false;   // the lane the factory returned is the lane bound for this parameter now
    bool structural = false;       // project / channel / owner / parameter / collection / parent / history object
    bool history = false;          // history top unchanged (creation adds no undo step)
    bool value = false;            // live parameter value unchanged
    bool readFlag = false;         // track Read flag unchanged
    bool displayedSame = false;    // the collection's displayed lane unchanged
    bool parentFlagsSame = false;  // collection flags unchanged
    bool laneEmpty = false;        // the new lane holds no points
    bool laneDisplayed = false;    // the new lane is the displayed lane
    bool viewFlagsClear = false;   // lane / track view flags clear
    bool childrenDelta = false;    // children == before + exactly this lane, original order kept
    bool flagsRead = false;
    uint32_t laneFlags = 0, trackFlags = 0;
};

// Exactly our empty lane was added and nothing else in the collection or the history changed.
inline bool settleable(const CreatedCheck& c) {
    return c.createdIsBound && c.structural && c.history && c.laneEmpty && c.childrenDelta;
}

// Created, and only display state differs (displayed lane / view flags): value and Read untouched.
inline bool displayOnly(const CreatedCheck& c) { return settleable(c) && c.value && c.readFlag; }

// A compensating remove never takes a lane Cubase is displaying out from under the view; retain settles it.
inline bool removable(const CreatedCheck& c) { return settleable(c) && !c.laneDisplayed; }

}  // namespace p0_channel_lane_settle
