#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace p0_audio_event_fades {

using Read = bool (*)(void*, uintptr_t, void*, size_t);

struct Point {
    double x = 0;
    double y = 0;
};

struct Linear {
    bool available = false;
    double length = 0;
    uint32_t mode = 0;
    std::array<Point, 2> points{};
};

template<class T>
static bool value(Read read, void* context, uintptr_t address, T& result) {
    return read && address && read(context, address, &result, sizeof(result));
}

static bool sameLinear(const Linear& left, const Linear& right) {
    if (left.available != right.available) return false;
    if (!left.available) return true;
    return ! compat_pins::compare(&left.length, &right.length, sizeof(double)) && left.mode == right.mode &&
        ! compat_pins::compare(left.points.data(), right.points.data(), sizeof(Point) * 2);
}

static bool matchesShape(const Linear& curve, bool out) {
    return curve.available && std::isfinite(curve.length) && curve.length > 0 && curve.mode == 0 &&
        curve.points[0].x == 0 && curve.points[1].x == curve.length &&
        curve.points[0].y == (out ? 1 : 0) && curve.points[1].y == (out ? 0 : 1);
}

static Linear captureLinear(Read read, void* context, uintptr_t curve, uintptr_t image) {
    Linear result;
    uintptr_t primary = 0, interpolation = 0;
    double origin = 0, minGain = 0, maxGain = 0;
    std::array<uintptr_t, 3> range{};
    constexpr uintptr_t stride = 0x20;
    if (!curve || curve > UINTPTR_MAX - 0x50 || !image || image > UINTPTR_MAX - 0x60aae68 ||
        !value(read, context, curve, primary) || primary != image + 0x60aaaa0 ||
        !value(read, context, curve + 0x10, interpolation) || interpolation != image + 0x60aabe0 ||
        !value(read, context, curve + 0x18, origin) || origin != 0 ||
        !value(read, context, curve + 0x20, result.length) || !std::isfinite(result.length) || result.length <= 0 ||
        !value(read, context, curve + 0x28, minGain) || minGain != 0 ||
        !value(read, context, curve + 0x30, maxGain) || maxGain != 1 ||
        !value(read, context, curve + 0x38, range) || !range[0] ||
        range[1] < range[0] || range[1] - range[0] != 2 * stride || range[2] < range[1] ||
        !value(read, context, curve + 0x50, result.mode) || result.mode != 0) {
        return result;
    }
    for (size_t i = 0; i < result.points.size(); ++i) {
        const auto address = range[0] + i * stride;
        auto& point = result.points[i];
        uintptr_t type = 0;
        if (!value(read, context, address, type) || type != image + 0x60aae68 ||
            !value(read, context, address + 0x10, point.x) || !value(read, context, address + 0x18, point.y) ||
            !std::isfinite(point.x) || !std::isfinite(point.y)) {
            return result;
        }
    }
    std::array<uintptr_t, 3> unchanged{};
    if (!value(read, context, curve + 0x38, unchanged) || range != unchanged) return result;
    result.available = true;
    return result;
}

constexpr uint64_t idleWrapperCoefficient = 0x3fe0000000000000;

}  // namespace p0_audio_event_fades
