#pragma once

namespace p0_audio_event_split {

// Cubase Pro 15.0.30.287 x64. Single interior cut through the stock MSplitCommand.
static bool profile(uintptr_t image) {
    if (!p0_audio_event::profile(image)) return false;
    static constexpr const auto& stock_edit_frame_split = ::compat_pins::tokens.k665;
    if (!p0_audio_event::match(image + 0x3182280, stock_edit_frame_split)) return false;

    static constexpr const auto& split_command_constructor = ::compat_pins::tokens.k666;
    if (!p0_audio_event::match(image + 0x3171250, split_command_constructor)) return false;

    static constexpr const auto& split_command_original_list_and_owner = ::compat_pins::tokens.k667;
    if (!p0_audio_event::match(image + 0x316f920, split_command_original_list_and_owner)) return false;

    static constexpr const auto& copy_parent_time_context = ::compat_pins::tokens.k668;
    if (!p0_audio_event::match(image + 0x3186250, copy_parent_time_context)) return false;

    static constexpr const auto& single_double_list_append = ::compat_pins::tokens.k669;
    if (!p0_audio_event::match(image + 0x317c950, single_double_list_append)) return false;

    static constexpr const auto& split_command_apply_outputs = ::compat_pins::tokens.k670;
    if (!p0_audio_event::match(image + 0x3171770, split_command_apply_outputs)) return false;

    static constexpr const auto& split_command_history_inverse = ::compat_pins::tokens.k671;
    if (!p0_audio_event::match(image + 0x3170ef0, split_command_history_inverse)) return false;

    static constexpr const auto& audio_two_result_split = ::compat_pins::tokens.k672;
    if (!p0_audio_event::match(image + 0x1e29610, audio_two_result_split)) return false;

    static constexpr const auto& event_two_result_clone_and_trim = ::compat_pins::tokens.k673;
    if (!p0_audio_event::match(image + 0x31a7ca0, event_two_result_clone_and_trim)) return false;

    static constexpr const auto& mcontext_seconds_start = ::compat_pins::tokens.k30;
    if (!p0_audio_event::match(image + 0x3187670, mcontext_seconds_start)) return false;

    static constexpr const auto& mcontext_seconds_end = ::compat_pins::tokens.k201;
    if (!p0_audio_event::match(image + 0x31882c0, mcontext_seconds_end)) return false;

    static constexpr const auto& stock_split_minimum_boundary_difference = ::compat_pins::tokens.k674;
    if (!p0_audio_event::match(image + 0x5ed55b8, stock_split_minimum_boundary_difference)) return false;

    struct SlotPin { uintptr_t table; unsigned offset; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x61d3af0, 0x68, 0x3182280},
        {0x61d1a78, 0xc8, 0x3171770},
        {0x61d1a78, 0xd0, 0x3170ef0},
        {0x5f968e8, 0x268, 0x1e29610},
        {0x61d4008, 0xf0, 0x3187670},
        {0x61d4008, 0xf8, 0x3187b50},
        {0x5ede808, 0xd0, 0x19b73d0},
        {0x61d1a00, 0x28, 0x317c7d0},
    };
    for (const auto& slot : slots) {
        if (!p0_audio_event::pointer(image + slot.table + slot.offset, image + slot.target)) return false;
    }
    return true;
}

}  // namespace p0_audio_event_split
