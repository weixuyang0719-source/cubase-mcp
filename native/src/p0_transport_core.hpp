#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace p0_transport {

enum class Action { Inspect, Position, Locators };

struct Request {
    uint32_t pid = 0;
    uintptr_t root = 0;
    double first = 0;
    double second = 0;
};

static bool take(std::string_view& wire, std::string_view key, std::string_view& value) {
    if (wire.substr(0, key.size()) != key) return false;
    wire.remove_prefix(key.size());
    const auto colon = wire.find(':');
    value = wire.substr(0, colon);
    if (colon != std::string_view::npos && colon + 1 == wire.size()) return false;
    wire.remove_prefix(colon == std::string_view::npos ? wire.size() : colon + 1);
    return !value.empty();
}

template<class Value>
static bool number(std::string_view field, Value& result, int base = 10) {
    const auto converted = std::from_chars(field.data(), field.data() + field.size(), result, base);
    return converted.ec == std::errc{} && converted.ptr == field.data() + field.size();
}

static bool seconds(std::string_view field, double& result) {
    const auto converted = std::from_chars(field.data(), field.data() + field.size(), result);
    return converted.ec == std::errc{} && converted.ptr == field.data() + field.size()
        && std::isfinite(result);
}

static bool parse(std::string_view wire, Action action, Request& request) {
    std::string_view field;
    if (wire.size() > 192 ||
        !take(wire, "expected_pid=", field) || !number(field, request.pid) || !request.pid ||
        !take(wire, "expected_root=", field) || !number(field, request.root, 16) || !request.root) {
        return false;
    }
    if (action == Action::Position) {
        if (!take(wire, "seconds=", field) || !seconds(field, request.first)) return false;
    } else if (action == Action::Locators) {
        if (!take(wire, "left_seconds=", field) || !seconds(field, request.first) ||
            !take(wire, "right_seconds=", field) || !seconds(field, request.second) ||
            request.first > request.second) {
            return false;
        }
    }
    return wire.empty();
}

struct Snapshot {
    double position = 0;
    double left = 0;
    double right = 0;
    double punchIn = 0;
    double punchOut = 0;
    bool playing = false;
    bool recording = false;
    bool cycle = false;
    bool punchLinked = false;
    std::optional<bool> metronomeEnabled;
};

// Deploy 32: the cursor moves by itself during playback, so position is compared only when both reads are stopped.
static bool sameSnapshot(const Snapshot& a, const Snapshot& b) {
    return (a.playing || b.playing || a.position == b.position) && a.left == b.left && a.right == b.right &&
        a.punchIn == b.punchIn && a.punchOut == b.punchOut && a.playing == b.playing &&
        a.recording == b.recording && a.cycle == b.cycle && a.punchLinked == b.punchLinked;
}

static bool requested(const Snapshot& state, const Request& request, Action action) {
    return action == Action::Position ? state.position == request.first
        : state.left == request.first && state.right == request.second;
}

static bool needsSeparatePunchPoints(const Snapshot& state, const Request& request) {
    return !state.punchLinked && !requested(state, request, Action::Locators)
        && (state.punchIn != request.first || state.punchOut != request.second);
}

static bool verified(const Snapshot& before, const Snapshot& after, const Request& request, Action action) {
    // Deploy 32: positioning and locators during playback are ordinary hand actions. While playing, the cursor
    // read back must lie at or just after the requested seconds (it keeps running); locators stay exact.
    const bool landed = action == Action::Position && after.playing
        ? after.position >= request.first - 1e-6 && after.position - request.first < 2.0
        : requested(after, request, action);
    if (!landed || before.cycle != after.cycle ||
        before.punchLinked != after.punchLinked) {
        return false;
    }
    const bool punchesSame = before.punchIn == after.punchIn && before.punchOut == after.punchOut;
    if (action == Action::Position) {
        return punchesSame && before.left == after.left && before.right == after.right;
    }
    const bool punchesFollowLocators = before.punchLinked && after.punchIn == after.left
        && after.punchOut == after.right;
    return (before.playing || after.playing || before.position == after.position) && (punchesSame || punchesFollowLocators);
}

}  // namespace p0_transport
