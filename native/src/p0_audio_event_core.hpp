#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace p0_audio_event {

struct Target {
    uintptr_t id = 0;
    std::string stateToken;
};

struct Request {
    uint32_t pid = 0;
    uintptr_t root = 0;
    std::vector<Target> targets;
};

struct Acknowledgment {
    uint32_t pid = 0;
    uintptr_t root = 0;
    unsigned long long request = 0;
};

template<class Value>
static bool number(std::string_view text, Value& value, int base) {
    if (text.empty()) return false;
    const auto converted = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return converted.ec == std::errc{} && converted.ptr == text.data() + text.size() && value != 0;
}

static bool take(std::string_view& wire, std::string_view key, std::string_view& field) {
    if (wire.substr(0, key.size()) != key) return false;
    wire.remove_prefix(key.size());
    const auto colon = wire.find(':');
    if (colon == std::string_view::npos) return false;
    field = wire.substr(0, colon);
    wire.remove_prefix(colon + 1);
    return true;
}

static bool contains(const std::vector<Target>& targets, uintptr_t id) {
    return std::any_of(targets.begin(), targets.end(), [&](const Target& row) { return row.id == id; });
}

static bool parseAcknowledgment(std::string_view wire, Acknowledgment& acknowledgment) {
    std::string_view field;
    constexpr std::string_view key = "expected_request_id=";
    if (wire.size() > 128 ||
        !take(wire, "expected_pid=", field) || !number(field, acknowledgment.pid, 10) ||
        !take(wire, "expected_root=", field) || !number(field, acknowledgment.root, 16) ||
        wire.substr(0, key.size()) != key) {
        return false;
    }
    return number(wire.substr(key.size()), acknowledgment.request, 10);
}

static bool parse(std::string_view wire, Request& request) {
    constexpr size_t prefixLength = sizeof("delete_audio_events:") - 1;
    std::string_view field;
    if (wire.size() + prefixLength >= 4096 ||
        !take(wire, "expected_pid=", field) || !number(field, request.pid, 10) ||
        !take(wire, "expected_root=", field) || !number(field, request.root, 16) ||
        wire.substr(0, 8) != "targets=") {
        return false;
    }
    wire.remove_prefix(8);
    while (!wire.empty()) {
        const auto end = wire.find('|');
        const auto item = wire.substr(0, end);
        const auto delimiter = item.find(',');
        if (delimiter == std::string_view::npos) return false;
        Target target;
        const auto token = item.substr(delimiter + 1);
        if (!number(item.substr(0, delimiter), target.id, 16) || contains(request.targets, target.id) ||
            token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string_view::npos) {
            return false;
        }
        target.stateToken = token;
        request.targets.push_back(std::move(target));
        if (end == std::string_view::npos) return true;
        wire.remove_prefix(end + 1);
    }
    return false;
}

template<class Graph>
static bool removeExpected(Graph& expected, const std::vector<Target>& targets) {
    if (targets.empty()) return false;
    const auto inBatch = [&](const auto& row) { return contains(targets, row.id); };
    const auto oldEvents = expected.audio.size();
    const auto oldNodes = expected.nodes.size();
    expected.audio.erase(std::remove_if(expected.audio.begin(), expected.audio.end(), inBatch), expected.audio.end());
    expected.nodes.erase(std::remove_if(expected.nodes.begin(), expected.nodes.end(),
        [&](const auto& node) { return node.audio && inBatch(node); }), expected.nodes.end());
    return oldEvents - expected.audio.size() == targets.size()
        && oldNodes - expected.nodes.size() == targets.size();
}

}  // namespace p0_audio_event
