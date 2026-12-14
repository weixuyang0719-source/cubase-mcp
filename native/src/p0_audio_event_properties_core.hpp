#pragma once

#include <cmath>
#include <cstring>

#include "p0_audio_event_core.hpp"

namespace p0_audio_event_properties {

constexpr uint32_t mutedFlag = 2;
constexpr bool isMuted(uint32_t flags) noexcept { return (flags & mutedFlag) != 0; }
constexpr double minimumGainDb = -60.0;
constexpr double maximumGainDb = 24.0;

struct Scope {
    uint32_t pid = 0;
    uintptr_t root = 0;
    uintptr_t event = 0;
};

struct Request {
    Scope scope;
    bool setGain = false;
    bool setMute = false;
    bool muted = false;
    double gainDb = 0;
    std::string stateToken;
};

static bool parseScope(std::string_view wire, Scope& scope) {
    using p0_audio_event::number;
    using p0_audio_event::take;
    std::string_view field;
    constexpr std::string_view eventKey = "event_id=";
    return wire.size() <= 112 &&
        take(wire, "expected_pid=", field) && number(field, scope.pid, 10) &&
        take(wire, "expected_root=", field) && number(field, scope.root, 16) &&
        wire.substr(0, eventKey.size()) == eventKey &&
        number(wire.substr(eventKey.size()), scope.event, 16);
}

static bool parse(std::string_view wire, Request& request) {
    using p0_audio_event::take;
    constexpr std::string_view gainKey = ":gain_db=";
    constexpr std::string_view tokenKey = "token=";
    const auto end = wire.find(gainKey);
    if (wire.size() > 256 || end == std::string_view::npos ||
        !parseScope(wire.substr(0, end), request.scope)) {
        return false;
    }
    wire.remove_prefix(end + 1);
    std::string_view gain, mute;
    if (!take(wire, "gain_db=", gain) || !take(wire, "muted=", mute) ||
        wire.substr(0, tokenKey.size()) != tokenKey) {
        return false;
    }
    request.setGain = gain != "keep";
    request.setMute = mute != "keep";
    if (!request.setGain && !request.setMute) return false;
    if (request.setGain) {
        if (gain.empty()) return false;
        const auto result = std::from_chars(gain.data(), gain.data() + gain.size(), request.gainDb);
        if (result.ec != std::errc{} || result.ptr != gain.data() + gain.size() ||
            !std::isfinite(request.gainDb) || request.gainDb < minimumGainDb || request.gainDb > maximumGainDb) {
            return false;
        }
    }
    if (request.setMute && mute != "0" && mute != "1") return false;
    request.muted = mute == "1";
    const auto token = wire.substr(tokenKey.size());
    if (token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string_view::npos) return false;
    request.stateToken = token;
    return true;
}

static float fromDb(double decibels) {
    return static_cast<float>(std::pow(10.0, decibels * 0.05));
}

static double toDb(float linear) {
    return 20.0 * std::log10(static_cast<double>(linear));
}

static uint32_t floatBits(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float linearGain(uint32_t bits) {
    float value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

struct Desired {
    uint32_t gain = 0;
    uint32_t flags = 0;
    bool gainChange = false;
    bool muteChange = false;
};

static Desired desired(const Request& request, uint32_t gain, uint32_t flags) {
    Desired result{gain, flags};
    if (request.setGain) {
        result.gain = floatBits(fromDb(request.gainDb));
        result.gainChange = result.gain != gain;
    }
    if (request.setMute) {
        result.flags = request.muted ? flags | mutedFlag : flags & ~mutedFlag;
        result.muteChange = result.flags != flags;
    }
    return result;
}

}  // namespace p0_audio_event_properties
