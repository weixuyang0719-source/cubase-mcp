#pragma once

#include "p0_audio_event_duplicate_core.hpp"

namespace p0_audio_event_split {

struct Range {
    double projectStart = 0;
    double projectEnd = 0;
    double clipOffset = 0;
    double clipLength = 0;
};

constexpr double minimumInteriorSeconds = 0.0001;

static bool interior(double cut, double start, double end) {
    return std::isfinite(cut) && std::isfinite(start) && std::isfinite(end) &&
        cut - start >= minimumInteriorSeconds && end - cut >= minimumInteriorSeconds;
}

// Project-time boundaries of a split on a musical-timebase track are re-derived by Cubase from its
// tick position, so they can differ from the explicit cut by far less than one sample but by more
// than a few ULPs. Live 88320ebe at 114 BPM: the right event's start read back 0.001 tick (~1.1 us)
// before the 55.00000096559525 s cut and the strict comparison rejected a correct split.
// 5 us stays below half a sample up to 96 kHz; clip offsets/lengths keep the strict comparison.
constexpr double projectBoundaryToleranceSeconds = 5e-6;

static bool sameBoundary(double a, double b) {
    return p0_audio_event_duplicate::sameSeconds(a, b) ||
        (std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= projectBoundaryToleranceSeconds);
}

static bool contiguous(const Range& old, const Range& left, const Range& right, double cut) {
    using p0_audio_event_duplicate::sameSeconds;
    return left.projectEnd > left.projectStart && right.projectEnd > right.projectStart &&
        std::isfinite(left.clipLength) && left.clipLength > 0 &&
        std::isfinite(right.clipLength) && right.clipLength > 0 &&
        sameBoundary(left.projectStart, old.projectStart) && sameBoundary(left.projectEnd, cut) &&
        sameBoundary(right.projectStart, cut) && sameBoundary(right.projectEnd, old.projectEnd) &&
        sameSeconds(left.clipOffset, old.clipOffset) &&
        sameSeconds(right.clipOffset, old.clipOffset + left.clipLength) &&
        sameSeconds(left.clipLength + right.clipLength, old.clipLength);
}

template<class Graph, class Same>
static bool splitPeers(const Graph& before, const Graph& after, uintptr_t source, uintptr_t left, uintptr_t right, Same same) {
    if (!source || !left || !right || left == right || left == source || right == source ||
        after.audio.size() != before.audio.size() + 1 || after.nodes.size() != before.nodes.size() + 1) {
        return false;
    }
    Graph oldPeers = before;
    Graph currentPeers = after;
    return p0_audio_event::removeExpected(oldPeers, {{source, {}}}) &&
        p0_audio_event::removeExpected(currentPeers, {{left, {}}, {right, {}}}) &&
        same(oldPeers, currentPeers);
}

}  // namespace p0_audio_event_split
