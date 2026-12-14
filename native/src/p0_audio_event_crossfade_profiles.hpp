#pragma once

namespace p0_audio_event_crossfade {

// Cubase Pro 15.0.30.287 x64. Native paired command and object-attribute storage.
static bool profile(uintptr_t image) {
    if (!p0_audio_event_fades::profile(image)) return false;
    static constexpr const auto& stock_crossfade_command_constructor = ::compat_pins::tokens.k597;
    if (!p0_audio_event::match(image + 0x1e40750, stock_crossfade_command_constructor)) return false;

    static constexpr const auto& stock_crossfade_apply = ::compat_pins::tokens.k598;
    if (!p0_audio_event::match(image + 0x1e40ac0, stock_crossfade_apply)) return false;

    static constexpr const auto& stock_crossfade_undo = ::compat_pins::tokens.k599;
    if (!p0_audio_event::match(image + 0x1e40b60, stock_crossfade_undo)) return false;

    static constexpr const auto& stock_crossfade_redo = ::compat_pins::tokens.k600;
    if (!p0_audio_event::match(image + 0x1e40bf0, stock_crossfade_redo)) return false;

    static constexpr const auto& stock_mode_zero_queue_call = ::compat_pins::tokens.k601;
    if (!p0_audio_event::match(image + 0x1e2dea7, stock_mode_zero_queue_call)) return false;

    static constexpr const auto& stock_asymmetric_create_call = ::compat_pins::tokens.k602;
    if (!p0_audio_event::match(image + 0x1e6b32d, stock_asymmetric_create_call)) return false;

    static constexpr const auto& crossfade_link_attribute_producer = ::compat_pins::tokens.k603;
    if (!p0_audio_event::match(image + 0x1e2b200, crossfade_link_attribute_producer)) return false;

    static constexpr const auto& crossfade_attribute_object_flags = ::compat_pins::tokens.k604;
    if (!p0_audio_event::match(image + 0x19d0065, crossfade_attribute_object_flags)) return false;

    static constexpr const auto& native_attribute_object_storage = ::compat_pins::tokens.k605;
    if (!p0_audio_event::match(image + 0x456f0f0, native_attribute_object_storage)) return false;

    static constexpr const auto& crossfade_left_overlap_native_span = ::compat_pins::tokens.k606;
    if (!p0_audio_event::match(image + 0x3188ff0, crossfade_left_overlap_native_span)) return false;

    static constexpr const auto& crossfade_right_overlap_native_span = ::compat_pins::tokens.k607;
    if (!p0_audio_event::match(image + 0x3188890, crossfade_right_overlap_native_span)) return false;

    static constexpr const auto& out_curve_preset_and_default = ::compat_pins::tokens.k608;
    if (!p0_audio_event::match(image + 0x1e55b50, out_curve_preset_and_default)) return false;

    static constexpr const auto& in_curve_preset_and_default = ::compat_pins::tokens.k609;
    if (!p0_audio_event::match(image + 0x1e55c70, in_curve_preset_and_default)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x5f99848, 0xc8, 0x1e40ac0},
        {0x5f99848, 0xd0, 0x1e40b60},
        {0x5f99848, 0xd8, 0x1e40bf0},
        {0x5f98fd8, 0xc8, 0x1e3fce0},
        {0x5f99410, 0xc8, 0x1e40250},
    };
    for (const auto& slot : slots) {
        if (!p0_audio_event::pointer(image + slot.table + slot.offset, image + slot.target)) return false;
    }
    return true;
}

}  // namespace p0_audio_event_crossfade
