#pragma once
#include <cmath>

namespace plugin_normalized_target {
// Single and batched plug-in writes carry binary32. At a half step the
// nearest float can be just below the mathematical midpoint (e.g. 0.7).
// Only count that one wire representation as the tie, never its neighbour.
inline double fromWire(float wire, int steps) {
    if (steps <= 0 || !std::isfinite(wire) || wire < 0 || wire > 1) return wire;
    const double scaled = double(wire) * steps;
    const double low = std::floor(scaled);
    if (low >= steps) return 1.;
    const bool tie = steps <= 8388608 && wire == float((low + .5) / steps);
    return (low + ((tie || scaled - low >= .5) ? 1. : 0.)) / steps;
}
} // namespace plugin_normalized_target
