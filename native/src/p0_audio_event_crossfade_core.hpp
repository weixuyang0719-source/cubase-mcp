#pragma once

#include <cmath>
#include <cstdint>

namespace p0_audio_event_crossfade {

constexpr uint32_t nextKey = 0x744e4643;
constexpr uint32_t previousKey = 0x76504643;
constexpr uint16_t nextType = 0x00c2;
constexpr uint16_t previousType = 0x0082;

static bool linkHeader(uint32_t key, uint16_t type) {
    return (key == nextKey && type == nextType) || (key == previousKey && type == previousType);
}

static bool partialOverlap(double leftStart, double leftEnd, double rightStart, double rightEnd) {
    return std::isfinite(leftStart) && std::isfinite(rightEnd) &&
        leftStart < rightStart && rightStart < leftEnd && leftEnd < rightEnd;
}

using Read = bool (*)(void*, uintptr_t, void*, size_t);

template<class Attributes>
static void completeLinks(Attributes& attributes, Read read, void* context, uintptr_t image) {
    if (attributes.valuesComplete || !attributes.enumerated || !read ||
        image > UINTPTR_MAX - 0x5f968e8) return;
    for (auto& item : attributes.items) {
        if (item.complete) continue;
        uintptr_t vtable = 0;
        if (!item.header || !linkHeader(item.key, item.type) || !item.raw ||
            !read(context, static_cast<uintptr_t>(item.raw), &vtable, sizeof(vtable)) ||
            vtable != image + 0x5f968e8) {
            return;
        }
        item.kind = 3;
        item.complete = true;
        item.error = nullptr;
    }
    attributes.valuesComplete = true;
    attributes.error = nullptr;
}

}  // namespace p0_audio_event_crossfade
