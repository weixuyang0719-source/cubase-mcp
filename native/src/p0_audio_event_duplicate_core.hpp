#pragma once

#include <cmath>
#include <limits>
#include <vector>

#include "audio-event-payload.hpp"
#include "p0_audio_event_core.hpp"

namespace p0_audio_event_duplicate {

struct Request {
    uint32_t pid = 0;
    uintptr_t root = 0;
    uintptr_t event = 0;
    double positionSeconds = 0;
    // Deploy 32: duplicate_audio_event accepts position_seconds=a,b,c (up to 16 copies in ONE submit / one history
    // entry); positions[0] == positionSeconds. split_audio_event takes exactly one.
    std::vector<double> positions;
    std::string stateToken;
};

static bool parse(std::string_view wire, Request& request) {
    using p0_audio_event::number;
    using p0_audio_event::take;
    std::string_view field;
    constexpr std::string_view tokenKey = "token=";
    if (wire.size() > 640 ||
        !take(wire, "expected_pid=", field) || !number(field, request.pid, 10) ||
        !take(wire, "expected_root=", field) || !number(field, request.root, 16) ||
        !take(wire, "event_id=", field) || !number(field, request.event, 16) ||
        !take(wire, "position_seconds=", field) || field.empty() || field.front() == '-' ||
        wire.substr(0, tokenKey.size()) != tokenKey) {
        return false;
    }
    request.positions.clear();
    for (std::string_view rest = field;;) {
        const auto comma = rest.find(',');
        const auto one = rest.substr(0, comma);
        double value = 0;
        if (one.empty() || one.front() == '-') return false;
        const auto converted = std::from_chars(one.data(), one.data() + one.size(), value);
        if (converted.ec != std::errc{} || converted.ptr != one.data() + one.size() || !std::isfinite(value) || value > 1000000) {
            return false;
        }
        request.positions.push_back(value);
        if (request.positions.size() > 16) return false;
        if (comma == std::string_view::npos) break;
        rest = rest.substr(comma + 1);
    }
    request.positionSeconds = request.positions.front();
    const auto token = wire.substr(tokenKey.size());
    if (token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string_view::npos) {
        return false;
    }
    request.stateToken = token;
    return true;
}

static bool sameSeconds(double a, double b) {
    if (!std::isfinite(a) || !std::isfinite(b)) return false;
    const double scale = (std::max)({1.0, std::abs(a), std::abs(b)});
    return std::abs(a - b) <= 16 * std::numeric_limits<double>::epsilon() * scale;
}

template<class Graph, class Same>
static bool oneAddition(const Graph& before, const Graph& after, uintptr_t addition, Same same,
                        const char** failure = nullptr) {
    if (failure) *failure = nullptr;
    const auto fail = [&](const char* predicate) {
        if (failure) *failure = predicate;
        return false;
    };
    if (!addition) return fail("added_event_identity");
    if (after.audio.size() != before.audio.size() + 1) return fail("audio_event_count");
    if (after.nodes.size() != before.nodes.size() + 1) return fail("project_node_count");
    Graph peers = after;
    if (!p0_audio_event::removeExpected(peers, {{addition, {}}})) return fail("added_event_projection");
    if (!same(before, peers)) return fail("peer_graph_changed");
    return true;
}

// Deploy 32: N copies in one submit -- exactly these N identities were added, every peer unchanged.
template<class Graph, class Same>
static bool additions(const Graph& before, const Graph& after, const std::vector<uintptr_t>& added, Same same,
                      const char** failure = nullptr) {
    if (failure) *failure = nullptr;
    const auto fail = [&](const char* predicate) { if (failure) *failure = predicate; return false; };
    if (added.empty()) return fail("added_event_identity");
    if (after.audio.size() != before.audio.size() + added.size()) return fail("audio_event_count");
    if (after.nodes.size() != before.nodes.size() + added.size()) return fail("project_node_count");
    Graph peers = after;
    for (auto id : added) if (!id || !p0_audio_event::removeExpected(peers, {{id, {}}})) return fail("added_event_projection");
    if (!same(before, peers)) return fail("peer_graph_changed");
    return true;
}

// Diagnostic detail for the authoritative audio_event_payload::same result.
template<class Report>
static void reportPayloadDifferences(const audio_event_payload::Snapshot& expected,
                                     const audio_event_payload::Snapshot& observed, Report report) {
    using audio_event_payload::bitsEqual;
    if (!expected.complete || !observed.complete) report("payload_complete");
    if (expected.primary != observed.primary) report("primary");
    if (expected.vt != observed.vt) report("vtable");
    if (expected.sourceClip != observed.sourceClip) report("source_clip");
    if (expected.auxiliaryModel != observed.auxiliaryModel) report("auxiliary_model");
    if (expected.flags != observed.flags) report("flags");
    if (expected.gainBits != observed.gainBits) report("gain_bits");
    if (!bitsEqual(expected.snap, observed.snap)) report("snap");
    if (expected.startMode != observed.startMode) report("start_mode");
    if (expected.endMode != observed.endMode) report("end_mode");
    if (expected.audioFlags != observed.audioFlags) report("audio_flags");
    if (expected.rawByteA0 != observed.rawByteA0) report("raw_byte_a0");
    if (!audio_event_payload::sameFade(expected.fades[0], observed.fades[0])) report("fade_in");
    if (!audio_event_payload::sameFade(expected.fades[1], observed.fades[1])) report("fade_out");
    if (!audio_event_payload::sameAttributes(expected, observed)) report("attributes");
    if (!audio_event_string::same(expected.ownText, observed.ownText)) report("own_text");
    if (!bitsEqual(expected.nativeStart, observed.nativeStart)) report("native_start");
    if (!bitsEqual(expected.rawLength, observed.rawLength)) report("raw_length");
    if (!bitsEqual(expected.rawOffset, observed.rawOffset)) report("raw_offset");
}

}  // namespace p0_audio_event_duplicate
