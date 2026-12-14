#pragma once

namespace p0_audio_event {

// Cubase Pro 15.0.30.287 x64. Executable SHA-256
// 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763.
template<size_t Size>
static bool match(uintptr_t address, const unsigned char (&expected)[Size]) {
    unsigned char actual[Size]{};
    return nativeWindowContextRead(address, actual, Size) && ! compat_pins::compare(actual, expected, Size);
}

static bool profile(uintptr_t image) {
    if (!image) return false;
    static constexpr const auto& ordinary_event_remove = ::compat_pins::tokens.k134;
    if (!match(image + 0x3183bf0, ordinary_event_remove)) return false;
    static constexpr const auto& ordinary_remove_ctor = ::compat_pins::tokens.k643;
    if (!match(image + 0x316ebc0, ordinary_remove_ctor)) return false;
    static constexpr const auto& audio_event_non_track_predicate = ::compat_pins::tokens.k529;
    if (!match(image + 0x31a7020, audio_event_non_track_predicate)) return false;
    static constexpr const auto& parent_context_owner_getter = ::compat_pins::tokens.k23;
    if (!match(image + 0x1b72c50, parent_context_owner_getter)) return false;
    static constexpr const auto& mode_zero_queue = ::compat_pins::tokens.k157;
    if (!match(image + 0x3183740, mode_zero_queue)) return false;
    static constexpr const auto& command_macro_ctor = ::compat_pins::tokens.k644;
    if (!match(image + 0x316c160, command_macro_ctor)) return false;
    static constexpr const auto& command_macro_append = ::compat_pins::tokens.k645;
    if (!match(image + 0x316c2a0, command_macro_append)) return false;
    static constexpr const auto& private_list_append = ::compat_pins::tokens.k646;
    if (!match(image + 0x4586b30, private_list_append)) return false;
    static constexpr const auto& private_list_count = ::compat_pins::tokens.k247;
    if (!match(image + 0x19b73d0, private_list_count)) return false;

    static constexpr const auto& audio_track_identity_ctor = ::compat_pins::tokens.k647;
    if (!match(image + 0x1e8b06a, audio_track_identity_ctor)) return false;

    struct SlotPin { uintptr_t table; unsigned index; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x61d3c30, 3, 0x31838a0},
        {0x61d3c30, 4, 0x31838d0},
        {0x61d3c30, 6, 0x3183bf0},
        {0x5f968e8, 87, 0x31a7020},
        {0x61d4d78, 26, 0x1b72c50},
        {0x5f36738, 26, 0x19b73d0},
        {0x5f36738, 28, 0x4586b30},
    };
    for (const auto& pin : slots) {
        uintptr_t target = 0;
        if (!nativeWindowContextRead(image + pin.table + pin.index * sizeof(uintptr_t), &target, sizeof(target))
                || target != image + pin.target) {
            return false;
        }
    }
    return true;
}

}  // namespace p0_audio_event
