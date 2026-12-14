#pragma once

namespace p0_audio_event_fades {

// Cubase Pro 15.0.30.287 x64. Verified native detached linear curves and stock history commands.
static bool profile(uintptr_t image) {
    if (!p0_audio_event::profile(image)) return false;
    static constexpr const auto& fade_in_wrapper_constructor = ::compat_pins::tokens.k616;
    if (!p0_audio_event::match(image + 0x1f39550, fade_in_wrapper_constructor)) return false;

    static constexpr const auto& fade_out_wrapper_constructor = ::compat_pins::tokens.k617;
    if (!p0_audio_event::match(image + 0x1f39810, fade_out_wrapper_constructor)) return false;

    static constexpr const auto& linear_fade_in_factory = ::compat_pins::tokens.k618;
    if (!p0_audio_event::match(image + 0x1f391b0, linear_fade_in_factory)) return false;

    static constexpr const auto& linear_fade_out_factory = ::compat_pins::tokens.k619;
    if (!p0_audio_event::match(image + 0x1f39260, linear_fade_out_factory)) return false;

    static constexpr const auto& linear_interpolator_constructor = ::compat_pins::tokens.k620;
    if (!p0_audio_event::match(image + 0x273a210, linear_interpolator_constructor)) return false;

    static constexpr const auto& default_linear_curve_base = ::compat_pins::tokens.k621;
    if (!p0_audio_event::match(image + 0x27378d0, default_linear_curve_base)) return false;

    static constexpr const auto& linear_point_constructor = ::compat_pins::tokens.k622;
    if (!p0_audio_event::match(image + 0x273ab80, linear_point_constructor)) return false;

    static constexpr const auto& linear_point_add = ::compat_pins::tokens.k623;
    if (!p0_audio_event::match(image + 0x2737c80, linear_point_add)) return false;

    static constexpr const auto& linear_curve_update_boundaries = ::compat_pins::tokens.k624;
    if (!p0_audio_event::match(image + 0x2739250, linear_curve_update_boundaries)) return false;

    static constexpr const auto& official_fade_duration_getter = ::compat_pins::tokens.k625;
    if (!p0_audio_event::match(image + 0x1f39120, official_fade_duration_getter)) return false;

    static constexpr const auto& native_fade_duration_is_clip_sample_scalar = ::compat_pins::tokens.k626;
    if (!p0_audio_event::match(image + 0x1e2b080, native_fade_duration_is_clip_sample_scalar)) return false;

    static constexpr const auto& fade_in_curve_command_constructor = ::compat_pins::tokens.k627;
    if (!p0_audio_event::match(image + 0x1e3fdf0, fade_in_curve_command_constructor)) return false;

    static constexpr const auto& fade_out_curve_command_constructor = ::compat_pins::tokens.k628;
    if (!p0_audio_event::match(image + 0x1e40360, fade_out_curve_command_constructor)) return false;

    static constexpr const auto& fade_in_curve_command_apply = ::compat_pins::tokens.k629;
    if (!p0_audio_event::match(image + 0x1e3feb0, fade_in_curve_command_apply)) return false;

    static constexpr const auto& fade_out_curve_command_apply = ::compat_pins::tokens.k630;
    if (!p0_audio_event::match(image + 0x1e40420, fade_out_curve_command_apply)) return false;

    static constexpr const auto& fade_in_curve_command_inverse = ::compat_pins::tokens.k631;
    if (!p0_audio_event::match(image + 0x1e3ffd0, fade_in_curve_command_inverse)) return false;

    static constexpr const auto& fade_out_curve_command_inverse = ::compat_pins::tokens.k631;
    if (!p0_audio_event::match(image + 0x1e40540, fade_out_curve_command_inverse)) return false;

    static constexpr const auto& native_fade_curve_transfer = ::compat_pins::tokens.k632;
    if (!p0_audio_event::match(image + 0x1f39140, native_fade_curve_transfer)) return false;

    static constexpr const auto& stock_fade_in_curve_context_content = ::compat_pins::tokens.k633;
    if (!p0_audio_event::match(image + 0x1e5565b, stock_fade_in_curve_context_content)) return false;

    static constexpr const auto& stock_fade_out_curve_context_content = ::compat_pins::tokens.k634;
    if (!p0_audio_event::match(image + 0x1e55589, stock_fade_out_curve_context_content)) return false;

    static constexpr const auto& next_crossfade_link_getter = ::compat_pins::tokens.k635;
    if (!p0_audio_event::match(image + 0x1e2b1c0, next_crossfade_link_getter)) return false;

    static constexpr const auto& previous_crossfade_link_getter = ::compat_pins::tokens.k636;
    if (!p0_audio_event::match(image + 0x1e2b1e0, previous_crossfade_link_getter)) return false;

    static constexpr const auto& native_fade_in_curve_dtor = ::compat_pins::tokens.k637;
    if (!p0_audio_event::match(image + 0x1e44a10, native_fade_in_curve_dtor)) return false;

    static constexpr const auto& native_fade_out_curve_dtor = ::compat_pins::tokens.k638;
    if (!p0_audio_event::match(image + 0x1e45220, native_fade_out_curve_dtor)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x5f99140, 0x20, 0x1e44a10},
        {0x5f99140, 0xc8, 0x1e3feb0},
        {0x5f99140, 0xd0, 0x1e3ffd0},
        {0x5f99578, 0x20, 0x1e45220},
        {0x5f99578, 0xc8, 0x1e40420},
        {0x5f99578, 0xd0, 0x1e40540},
        {0x60aaaa0, 0x30, 0x273a7e0},
        {0x60aaaa0, 0xc8, 0x2737c80},
        {0x60aabe0, 0x50, 0x2739250},
        {0x60aabe0, 0x60, 0x1f4c320},
    };
    for (const auto& slot : slots) {
        if (!p0_audio_event::pointer(image + slot.table + slot.offset, image + slot.target)) return false;
    }
    return true;
}

}  // namespace p0_audio_event_fades
