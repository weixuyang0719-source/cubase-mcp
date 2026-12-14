#pragma once

namespace p0_audio_event_properties {

// Cubase Pro 15.0.30.287 x64. Native command, published amplitude and mute semantics.
static bool profile(uintptr_t image) {
    if (!p0_audio_event::profile(image)) return false;
    static constexpr const auto& event_gain_command_ctor = ::compat_pins::tokens.k648;
    if (!p0_audio_event::match(image + 0x1e42710, event_gain_command_ctor)) return false;

    static constexpr const auto& event_gain_apply = ::compat_pins::tokens.k649;
    if (!p0_audio_event::match(image + 0x1e427f0, event_gain_apply)) return false;

    static constexpr const auto& event_gain_undo = ::compat_pins::tokens.k631;
    if (!p0_audio_event::match(image + 0x1e42870, event_gain_undo)) return false;

    static constexpr const auto& linear_gain_getter = ::compat_pins::tokens.k650;
    if (!p0_audio_event::match(image + 0x1e2aef0, linear_gain_getter)) return false;

    static constexpr const auto& linear_gain_setter = ::compat_pins::tokens.k651;
    if (!p0_audio_event::match(image + 0x1e2af00, linear_gain_setter)) return false;

    static constexpr const auto& stock_gain_clip_owner = ::compat_pins::tokens.k652;
    if (!p0_audio_event::match(image + 0x1ddba64, stock_gain_clip_owner)) return false;

    static constexpr const auto& stock_gain_amplitude_from_db = ::compat_pins::tokens.k653;
    if (!p0_audio_event::match(image + 0x1dded46, stock_gain_amplitude_from_db)) return false;

    static constexpr const auto& stock_gain_db_from_amplitude = ::compat_pins::tokens.k654;
    if (!p0_audio_event::match(image + 0x1aa9c43, stock_gain_db_from_amplitude)) return false;

    static constexpr const auto& stock_gain_editor_limits = ::compat_pins::tokens.k655;
    if (!p0_audio_event::match(image + 0x1ddbb2e, stock_gain_editor_limits)) return false;

    static constexpr const auto& event_mute_command_ctor = ::compat_pins::tokens.k656;
    if (!p0_audio_event::match(image + 0x31737a0, event_mute_command_ctor)) return false;

    static constexpr const auto& event_mute_apply = ::compat_pins::tokens.k657;
    if (!p0_audio_event::match(image + 0x31738c0, event_mute_apply)) return false;

    static constexpr const auto& event_mute_undo = ::compat_pins::tokens.k631;
    if (!p0_audio_event::match(image + 0x3173940, event_mute_undo)) return false;

    static constexpr const auto& event_mute_setter = ::compat_pins::tokens.k658;
    if (!p0_audio_event::match(image + 0x31a5bf0, event_mute_setter)) return false;

    static constexpr const auto& event_mute_getter = ::compat_pins::tokens.k384;
    if (!p0_audio_event::match(image + 0x31a5c10, event_mute_getter)) return false;

    static constexpr const auto& stock_mute_event_lock_guard = ::compat_pins::tokens.k659;
    if (!p0_audio_event::match(image + 0x3196ca5, stock_mute_event_lock_guard)) return false;

    static constexpr const auto& stock_mute_parent_owner_and_queue = ::compat_pins::tokens.k660;
    if (!p0_audio_event::match(image + 0x31a8922, stock_mute_parent_owner_and_queue)) return false;

    static constexpr const auto& native_command_allocation = ::compat_pins::tokens.k661;
    if (!p0_audio_event::match(image + 0x4ccb324, native_command_allocation)) return false;

    static constexpr const auto& amplitude_scale_exponent = ::compat_pins::tokens.k662;
    if (!p0_audio_event::match(image + 0x5f0e938, amplitude_scale_exponent)) return false;

    static constexpr const auto& amplitude_scale_base = ::compat_pins::tokens.k663;
    if (!p0_audio_event::match(image + 0x5ed3d90, amplitude_scale_base)) return false;

    static constexpr const auto& decibel_scale = ::compat_pins::tokens.k664;
    if (!p0_audio_event::match(image + 0x5ef3780, decibel_scale)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x5f96c88, 0x78, 0x31a8850},
        {0x5f968e8, 0x150, 0x31a5bf0},
        {0x5f968e8, 0x158, 0x31a5c10},
        {0x5f9afa0, 0xc8, 0x1e427f0},
        {0x5f9afa0, 0xd0, 0x1e42870},
        {0x61d2b90, 0xc8, 0x31738c0},
        {0x61d2b90, 0xd0, 0x3173940},
    };
    for (const auto& slot : slots) {
        if (!p0_audio_event::pointer(image + slot.table + slot.offset, image + slot.target)) return false;
    }
    return true;
}

}  // namespace p0_audio_event_properties
