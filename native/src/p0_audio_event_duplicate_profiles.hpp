#pragma once

namespace p0_audio_event_duplicate {

// Cubase Pro 15.0.30.287 x64. Same executable and read method as the delete overlay.
static bool profile(uintptr_t image) {
    if (!p0_audio_event::profile(image)) return false;
    static constexpr const auto& audio_clone = ::compat_pins::tokens.k610;
    if (!p0_audio_event::match(image + 0x1e28a80, audio_clone)) return false;

    static constexpr const auto& audio_clone_constructor = ::compat_pins::tokens.k55;
    if (!p0_audio_event::match(image + 0x1e282f0, audio_clone_constructor)) return false;

    static constexpr const auto& event_copy_constructor = ::compat_pins::tokens.k611;
    if (!p0_audio_event::match(image + 0x31a5880, event_copy_constructor)) return false;

    static constexpr const auto& detached_start_setter = ::compat_pins::tokens.k612;
    if (!p0_audio_event::match(image + 0x1e28da0, detached_start_setter)) return false;

    static constexpr const auto& detached_start_getter = ::compat_pins::tokens.k47;
    if (!p0_audio_event::match(image + 0x1e28db0, detached_start_getter)) return false;

    static constexpr const auto& ordinary_event_add = ::compat_pins::tokens.k133;
    if (!p0_audio_event::match(image + 0x31839b0, ordinary_event_add)) return false;

    static constexpr const auto& add_command_constructor = ::compat_pins::tokens.k318;
    if (!p0_audio_event::match(image + 0x316e980, add_command_constructor)) return false;

    static constexpr const auto& add_command_apply = ::compat_pins::tokens.k613;
    if (!p0_audio_event::match(image + 0x316eac0, add_command_apply)) return false;

    static constexpr const auto& add_event_to_owner = ::compat_pins::tokens.k614;
    if (!p0_audio_event::match(image + 0x315c2b0, add_event_to_owner)) return false;

    static constexpr const auto& parent_seconds_to_native = ::compat_pins::tokens.k559;
    if (!p0_audio_event::match(image + 0x3187110, parent_seconds_to_native)) return false;

    static constexpr const auto& parent_native_to_seconds = ::compat_pins::tokens.k615;
    if (!p0_audio_event::match(image + 0x3186fe0, parent_native_to_seconds)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x5f968e8, 0xc8, 0x1e28a80},
        {0x5f968e8, 0xd0, 0x1e28da0},
        {0x5f968e8, 0xd8, 0x1e28db0},
        {0x61d3c30, 0x28, 0x31839b0},
        {0x6002678, 0xc8, 0x316eac0},
    };
    for (const auto& slot : slots) {
        if (!p0_audio_event::pointer(image + slot.table + slot.offset, image + slot.target)) return false;
    }
    return true;
}

}  // namespace p0_audio_event_duplicate
