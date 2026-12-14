#pragma once

#include "p0_audio_event_owner_core.hpp"

namespace p0_audio_event_owner {

// Cubase Pro 15.0.30.287 x64. Context subject and command content are separate.
static bool profile(uintptr_t image) {
    static constexpr const auto& context_subject_getter = ::compat_pins::tokens.k22;
    if (!p0_audio_event::match(image + 0x1f64110, context_subject_getter)) return false;

    static constexpr const auto& context_content_getter = ::compat_pins::tokens.k23;
    if (!p0_audio_event::match(image + 0x1b72c50, context_content_getter)) return false;

    static constexpr const auto& track_content_getter = ::compat_pins::tokens.k253;
    if (!p0_audio_event::match(image + 0x31eb980, track_content_getter)) return false;

    static constexpr const auto& audio_clip_getter = ::compat_pins::tokens.k34;
    if (!p0_audio_event::match(image + 0x1e291d0, audio_clip_getter)) return false;

    static constexpr const auto& context_subject_and_content_stores = ::compat_pins::tokens.k639;
    if (!p0_audio_event::match(image + 0x318643a, context_subject_and_content_stores)) return false;

    static constexpr const auto& child_context_create_with_parent = ::compat_pins::tokens.k640;
    if (!p0_audio_event::match(image + 0x3195391, child_context_create_with_parent)) return false;

    static constexpr const auto& child_parent_context_store = ::compat_pins::tokens.k641;
    if (!p0_audio_event::match(image + 0x3195714, child_parent_context_store)) return false;

    static constexpr const auto& ordinary_remove_content_constructor_call = ::compat_pins::tokens.k642;
    if (!p0_audio_event::match(image + 0x3183d4d, ordinary_remove_content_constructor_call)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x61d4d78, 0xd0, 0x1b72c50},
        {0x61d4d78, 0xd8, 0x1f64110},
        {0x61d4e90, 0x18, 0x31952f0},
        {0x5fa2448, 0x230, 0x31eb980},
        {0x5f968e8, 0x230, 0x1e291d0},
    };
    for (const auto& slot : slots) {
        uintptr_t target = 0;
        if (!nativeWindowContextRead(image + slot.table + slot.offset, &target, sizeof(target)) ||
            target != image + slot.target) return false;
    }
    return true;
}

}  // namespace p0_audio_event_owner
