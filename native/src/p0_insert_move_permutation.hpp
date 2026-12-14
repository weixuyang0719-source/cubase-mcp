#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace p0_insert_move_permutation {
using Frame = std::array<std::uintptr_t, 16>;
struct Step { int from, to; };

// Zero is an indistinguishable hole. Failure clears the plan, with no partial plan.
inline bool plan(const Frame& before, const Frame& desired, std::vector<Step>& out) {
    out.clear();
    auto a = before, b = desired;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    if (a != b) return false;
    for (int i = 1; i < 16; ++i)
        if (a[i] && a[i] == a[i-1]) return false;
    if (before == desired) return true;
    if (a[0] != 0) return false;

    auto current = before;
    while (current != desired) {
        int to = 0;
        for (; to < 16; ++to)
            if (!current[to] && desired[to]) break;
        if (to < 16) {
            // A chain already has a hole at its end. One final move per token.
            const int from = int(std::find(current.begin(), current.end(), desired[to]) -
                                 current.begin());
            out.push_back({from, to});
            current[to] = current[from];
            current[from] = 0;
        } else {
            // Remaining occupied mismatches are closed cycles. One move out is
            // unavoidable for each cycle: no member can be the first to reach
            // its destination without an empty slot inside that cycle.
            int from = 0;
            while (current[from] == desired[from]) ++from;
            to = int(std::find(current.begin(), current.end(), 0) - current.begin());
            out.push_back({from, to});
            current[to] = current[from];
            current[from] = 0;
        }
    }
    return true;
}
} // namespace p0_insert_move_permutation
