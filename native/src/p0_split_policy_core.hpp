#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include "p0_midi_split_policy_native.hpp"

namespace p0_split {
using p0_midi_split_policy::CrossingNotePolicy;

struct Scope {
    unsigned pid = 0;
    uintptr_t root = 0;
    uint64_t request = 0;
};

struct Request : Scope {
    uintptr_t hwnd = 0;
    uintptr_t part = 0;
    std::string path;
    double seconds = 0;
    CrossingNotePolicy policy = CrossingNotePolicy::Split;
};

static bool field(std::string_view& wire, std::string_view key, std::string_view& value) {
    if (wire.substr(0, key.size()) != key) return false;
    wire.remove_prefix(key.size());
    const size_t delimiter = wire.find(':');
    value = wire.substr(0, delimiter);
    wire.remove_prefix(delimiter == wire.npos ? wire.size() : delimiter + 1);
    return !value.empty() && (delimiter == std::string_view::npos || !wire.empty());
}

template<class T>
static bool integer(std::string_view value, int base, T& out) {
    if (value.empty() || (value.size() > 1 && value.front() == '0')) return false;
    for (char ch : value)
        if (!(ch >= '0' && ch <= '9') && !(base == 16 && ch >= 'a' && ch <= 'f')) return false;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), out, base);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && out != 0;
}

static bool scopeFields(std::string_view& wire, Scope& scope) {
    std::string_view value;
    return field(wire, "expected_pid=", value) && integer(value, 10, scope.pid)
        && field(wire, "expected_root=", value) && integer(value, 16, scope.root);
}

static bool parseControl(std::string_view wire, Scope& scope) {
    std::string_view value;
    return scopeFields(wire, scope) && field(wire, "mutation_request_id=", value)
        && integer(value, 10, scope.request) && wire.empty();
}

static bool parse(std::string_view wire, Request& request) {
    if (wire.size() > 300 || wire.find_first_of(" \t\r\n") != wire.npos || !scopeFields(wire, request))
        return false;
    std::string_view value;
    if (wire.substr(0, 5) == "hwnd=" &&
        (!field(wire, "hwnd=", value) || !integer(value, 16, request.hwnd))) return false;
    if (!field(wire, "part_path=", value) || value.size() > 95) return false;
    request.path.assign(value.data(), value.size());
    if (!field(wire, "part_id=", value) || !integer(value, 16, request.part)
        || !field(wire, "position=", value)) return false;
    for (char ch : value)
        if ((ch < '0' || ch > '9') && ch != '-' && ch != '+' && ch != '.' && ch != 'e' && ch != 'E')
            return false;
    std::string scalar(value);
    char* end = nullptr;
    request.seconds = std::strtod(scalar.c_str(), &end);
    if (end != scalar.c_str() + scalar.size() || !std::isfinite(request.seconds)
        || request.seconds < 0 || request.seconds > 1000000) return false;
    if (!field(wire, "crossing_note_policy=", value) || !wire.empty()) return false;
    if (value == "split") request.policy = CrossingNotePolicy::Split;
    else if (value == "keep_left") request.policy = CrossingNotePolicy::KeepLeft;
    else return false;
    return true;
}

struct Note {
    // These are independent project-seconds endpoints.
    double start = 0;
    double end = 0;
    int pitch = 0;
    int channel = 0;
    int attack = 0;
    int release = 0;
    int releaseByte = 0;
    double attackNormalized = 0;
    double releaseNormalized = 0;
    bool muted = false;
    // d40 live (build 42): a part holding controller (CC) events is split as Cubase splits it by hand. A CC row is a
    // point event: kind 1, start == end, its controller number / normalized value / stored curve kind + xyw.
    int kind = 0;                 // 0 = Note, 1 = controller (CC)
    int controller = -1;
    double controllerValue = 0;
    int curveKind = -1;
    float curve[3] = {0, 0, 0};

    auto fields() const {
        return std::tie(start, end, pitch, channel, attack, release, releaseByte,
                        attackNormalized, releaseNormalized, muted, kind, controller, controllerValue, curveKind,
                        curve[0], curve[1], curve[2]);
    }
    bool operator==(const Note& row) const { return fields() == row.fields(); }
    bool operator<(const Note& row) const { return fields() < row.fields(); }
};

using Notes = std::vector<Note>;

struct Partition {
    Notes left;
    Notes right;
    size_t crossings = 0;
};

static bool plan(Notes const& source, double cut, CrossingNotePolicy policy, Partition& out) {
    if (!std::isfinite(cut)) return false;
    Partition proposed;
    for (const auto& note : source) {
        if (note.kind == 1) {                       // a CC point: never crosses; at or after the cut -> right
            if (!std::isfinite(note.start) || note.end != note.start || !std::isfinite(note.controllerValue)) return false;
            (note.start >= cut ? proposed.right : proposed.left).push_back(note);
            continue;
        }
        if (note.kind != 0 || !std::isfinite(note.start) || !std::isfinite(note.end) || note.start >= note.end
                || !std::isfinite(note.attackNormalized) || !std::isfinite(note.releaseNormalized))
            return false;
        if (note.start >= cut) {
            proposed.right.push_back(note);
            continue;
        }
        const bool crossing = note.end > cut;
        proposed.crossings += crossing;
        if (crossing && policy == CrossingNotePolicy::Split) {
            auto left = note;
            auto right = note;
            left.end = cut;
            right.start = cut;
            proposed.left.push_back(left);
            proposed.right.push_back(right);
        } else {
            proposed.left.push_back(note);
        }
    }
    std::sort(proposed.left.begin(), proposed.left.end());
    std::sort(proposed.right.begin(), proposed.right.end());
    out = std::move(proposed);
    return true;
}

// R22 (build 43): with Cubase's "Split MIDI Controllers" preference on, Cubase itself adds controller values at the
// cut when it splits by hand. The host's result is then accepted when: the Notes (kind 0) equal the plan exactly, every
// planned controller row is still present (multiset), and every EXTRA row is a controller point at the cut position
// (|start - cut| <= 1e-6 s, start == end). Without the preference the payload must equal the plan exactly, as before.
static constexpr double cutControllerTolerance = 1e-6;
// R33 (build 44): with `source` (the part's content before the split) an extra row must also use a controller number
// the source part holds, and a normalized value in [0,1].
static bool extraCutControllerOk(const Note& have, double cut, const Notes* source) {
    if (!std::isfinite(have.start) || have.end != have.start || std::fabs(have.start - cut) > cutControllerTolerance) return false;
    if (!source) return true;
    if (!std::isfinite(have.controllerValue) || have.controllerValue < 0 || have.controllerValue > 1) return false;
    for (const auto& s : *source) if (s.kind == 1 && s.controller == have.controller) return true;
    return false;
}
static bool payloadMatches(const Notes& actualIn, const Notes& expectedIn, double cut, bool allowCutControllers,
                           bool& extraAtCut, const Notes* source = nullptr) {
    extraAtCut = false;
    if (actualIn == expectedIn) return true;
    if (!allowCutControllers || !std::isfinite(cut)) return false;
    Notes actual = actualIn, expected = expectedIn;
    std::sort(actual.begin(), actual.end());
    std::sort(expected.begin(), expected.end());
    Notes actualNotes, expectedNotes;
    for (const auto& r : actual) if (r.kind != 1) actualNotes.push_back(r);
    for (const auto& r : expected) if (r.kind != 1) expectedNotes.push_back(r);
    if (actualNotes != expectedNotes) return false;                 // Notes: exact
    size_t a = 0;
    bool extra = false;
    for (const auto& want : expected) {                             // planned controllers: all preserved
        if (want.kind != 1) continue;
        bool found = false;
        while (a < actual.size()) {
            const auto& have = actual[a++];
            if (have.kind != 1) continue;
            if (have == want) { found = true; break; }
            if (!extraCutControllerOk(have, cut, source)) return false;   // an extra row away from the cut / foreign CC
            extra = true;
        }
        if (!found) return false;
    }
    for (; a < actual.size(); ++a) {
        const auto& have = actual[a];
        if (have.kind != 1) continue;
        if (!extraCutControllerOk(have, cut, source)) return false;
        extra = true;
    }
    extraAtCut = extra;
    return extra;
}

struct StageCommand {
    uintptr_t event = 0;
    uintptr_t owner = 0;
    bool add = false;
};

template<class Read, class T>
static bool read(Read& memory, uintptr_t base, size_t offset, T& value) {
    return base && base <= UINTPTR_MAX - offset && memory(base + offset, &value, sizeof(value));
}

template<class Read>
static bool pointer(Read& memory, uintptr_t base, size_t offset, uintptr_t expected) {
    uintptr_t value = 0;
    return read(memory, base, offset, value) && value == expected;
}

template<class Read>
static uintptr_t trackCommandOwner(Read memory, uintptr_t context, uintptr_t track) {
    uintptr_t container = 0;
    // MContext holds the track event at +0x28, but Add/Remove uses the backing
    // event container from MContext+0x30 (track's native vt[0x230], backed by +0x58).
    if (!track || !pointer(memory, context, 0x28, track) ||
        !read(memory, track, 0x58, container) || !container ||
        !pointer(memory, context, 0x30, container)) return 0;
    return container;
}

// Verify the original mode-zero MMacroCommand list before one native Submit.
template<class Read>
static bool queueMatches(Read memory, uintptr_t macro, uintptr_t image,
                         const std::array<StageCommand, 3>& expected, size_t expectedCount) {
    uintptr_t head = 0, tail = 0;
    int count = 0;
    if (expectedCount > expected.size() || !pointer(memory, macro, 0, image + 0x5ee1460)
        || !pointer(memory, macro, 0x10, image + 0x5ee1568)
        || !pointer(memory, macro, 0x30, image + 0x5f36738)
        || !read(memory, macro, 0x40, count) || count != int(expectedCount)
        || !read(memory, macro, 0x48, head) || !read(memory, macro, 0x50, tail)) return false;
    uintptr_t previous = 0;
    for (size_t i = 0; i < expectedCount; ++i) {
        const auto& command = expected[i];
        uintptr_t native = 0, next = 0;
        uint16_t flags = 0;
        const auto table = command.add ? 0x6002678 : 0x61d1608;
        if (!command.event || !command.owner || !pointer(memory, head, 0x10, previous)
            || !read(memory, head, 8, native) || !pointer(memory, native, 0, image + table)
            || !pointer(memory, native, 0x10, image + table + 0x108)
            || !read(memory, native, 0x20, flags) || flags != 1
            || !pointer(memory, native, 0x28, command.event)
            || !pointer(memory, native, 0x30, command.owner)
            || !read(memory, head, 0, next)) return false;
        previous = head;
        head = next;
    }
    return !head && previous == tail;
}

static bool matchesScope(const Scope& scope, unsigned thisPid, uintptr_t owner, uint64_t originatingRequest) {
    return owner && originatingRequest && scope.pid == thisPid && scope.root == owner
        && scope.request == originatingRequest;
}
}
