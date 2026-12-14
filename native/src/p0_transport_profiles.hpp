#pragma once

#include <optional>

namespace p0_transport {

constexpr uintptr_t transportSlot = 0x776f100;
constexpr uintptr_t mainTable = 0x6252628;
constexpr uintptr_t parameterTable = 0x6596630;
constexpr uintptr_t parameterBitGetter = 0x4559080;
constexpr uintptr_t metronomeParameter = 0xe98;

static constexpr const auto& parameterBitCode = ::compat_pins::tokens.k772;

// Cubase Pro 15.0.30.287 x64. Executable SHA-256
// 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763.
template<size_t Size>
static bool match(uintptr_t address, const unsigned char (&expected)[Size]) {
    unsigned char actual[Size]{};
    return nativeWindowContextRead(address, actual, Size) && ! compat_pins::compare(actual, expected, Size);
}

static std::optional<bool> readMetronomeEnabled(uintptr_t image, uintptr_t transport) {
    static constexpr const auto& metronomeConstructor = ::compat_pins::tokens.k773;
    // Stock persistence reads the same parameter and passes its value with the MetronomeOn key.
    static constexpr const auto& metronomePersistenceReader = ::compat_pins::tokens.k774;
    static constexpr unsigned char metronomeKey[] = {
        'M', 'e', 't', 'r', 'o', 'n', 'o', 'm', 'e', 'O', 'n', 0,
    };
    if (!image || !transport ||
        !match(image + 0x3450843, metronomeConstructor) ||
        !match(image + 0x345a824, metronomePersistenceReader) ||
        !match(image + 0x6253a50, metronomeKey) ||
        !match(image + parameterBitGetter, parameterBitCode)) {
        return std::nullopt;
    }

    const auto parameter = transport + metronomeParameter;
    auto matchesPointer = [](uintptr_t address, uintptr_t expected) {
        uintptr_t actual = 0;
        return nativeWindowContextRead(address, &actual, sizeof(actual)) && actual == expected;
    };
    auto sameReceiver = [&]() {
        return matchesPointer(image + transportSlot, transport) &&
            matchesPointer(transport, image + mainTable) &&
            matchesPointer(parameter, image + parameterTable) &&
            matchesPointer(image + parameterTable + 0xe0, image + parameterBitGetter);
    };
    // 0x4559080 is a pure getter for bit 8 of the parameter DWORD at +0x20.
    constexpr uint32_t enabledMask = 1u << 8;
    uint32_t first = 0;
    uint32_t second = 0;
    if (!sameReceiver() || !nativeWindowContextRead(parameter + 0x20, &first, sizeof(first)) ||
        !nativeWindowContextRead(parameter + 0x20, &second, sizeof(second)) ||
        !sameReceiver() || ((first ^ second) & enabledMask) != 0) {
        return std::nullopt;
    }
    return (second & enabledMask) != 0;
}

static bool profile(uintptr_t image) {
    if (!image) return false;
    static constexpr const auto& transport_primary_constructor = ::compat_pins::tokens.k775;
    if (!match(image + 0x34505cb, transport_primary_constructor)) return false;
    static constexpr const auto& transport_api_constructor = ::compat_pins::tokens.k776;
    if (!match(image + 0x3450604, transport_api_constructor)) return false;
    static constexpr const auto& transport_publication = ::compat_pins::tokens.k777;
    if (!match(image + 0x3450fed, transport_publication)) return false;
    static constexpr const auto& normal_engine_binding = ::compat_pins::tokens.k778;
    if (!match(image + 0x34544dd, normal_engine_binding)) return false;
    static constexpr const auto& engine_interface_getter = ::compat_pins::tokens.k779;
    if (!match(image + 0x25ffa70, engine_interface_getter)) return false;
    static constexpr const auto& playing_reader = ::compat_pins::tokens.k780;
    if (!match(image + 0x3451fc0, playing_reader)) return false;
    static constexpr const auto& recording_reader = ::compat_pins::tokens.k781;
    if (!match(image + 0x3452750, recording_reader)) return false;
    static constexpr const auto& position_reader = ::compat_pins::tokens.k782;
    if (!match(image + 0x3462f10, position_reader)) return false;
    static constexpr const auto& position_writer = ::compat_pins::tokens.k783;
    if (!match(image + 0x3462d20, position_writer)) return false;
    static constexpr const auto& paired_locator_writer = ::compat_pins::tokens.k784;
    if (!match(image + 0x3462fa0, paired_locator_writer)) return false;
    static constexpr const auto& paired_locator_operation = ::compat_pins::tokens.k785;
    if (!match(image + 0x3452780, paired_locator_operation)) return false;
    static constexpr const auto& left_locator_reader = ::compat_pins::tokens.k786;
    if (!match(image + 0x3463030, left_locator_reader)) return false;
    static constexpr const auto& right_locator_reader = ::compat_pins::tokens.k787;
    if (!match(image + 0x3463050, right_locator_reader)) return false;
    static constexpr const auto& cycle_reader = ::compat_pins::tokens.k788;
    if (!match(image + 0x3452bb0, cycle_reader)) return false;
    static constexpr const auto& punch_in_reader = ::compat_pins::tokens.k789;
    if (!match(image + 0x3463070, punch_in_reader)) return false;
    static constexpr const auto& punch_out_reader = ::compat_pins::tokens.k790;
    if (!match(image + 0x34630e0, punch_out_reader)) return false;
    if (!match(image + parameterBitGetter, parameterBitCode)) return false;
    static constexpr const auto& seconds_descriptor = ::compat_pins::tokens.k76;
    if (!match(image + 0x75eefc8, seconds_descriptor)) return false;
    static constexpr const auto& time_value_constructor = ::compat_pins::tokens.k791;
    if (!match(image + 0x3435030, time_value_constructor)) return false;
    static constexpr const auto& time_value_reader = ::compat_pins::tokens.k165;
    if (!match(image + 0x3435720, time_value_reader)) return false;
    static constexpr const auto& time_model_constructor = ::compat_pins::tokens.k792;
    if (!match(image + 0x3439bd0, time_model_constructor)) return false;
    static constexpr const auto& time_assignment = ::compat_pins::tokens.k793;
    if (!match(image + 0x3439ef0, time_assignment)) return false;
    static constexpr const auto& time_conversion = ::compat_pins::tokens.k75;
    if (!match(image + 0x34349b0, time_conversion)) return false;

    static constexpr const auto& stock_capability_query = ::compat_pins::tokens.k794;
    if (!match(image + 0x44fc750, stock_capability_query)) return false;
    static constexpr const auto& stock_feature_service = ::compat_pins::tokens.k795;
    if (!match(image + 0x44fc420, stock_feature_service)) return false;
    static constexpr const auto& stock_cached_provider = ::compat_pins::tokens.k796;
    if (!match(image + 0x45019a0, stock_cached_provider)) return false;
    static constexpr const auto& separate_punch_feature_name = ::compat_pins::tokens.k797;
    if (!match(image + 0x60e9300, separate_punch_feature_name)) return false;

    struct SlotPin { uintptr_t table; unsigned index; uintptr_t target; };
    static constexpr SlotPin slots[] = {
        {0x6252b70, 5, 0x3451fc0},
        {0x6252b70, 7, 0x3452750},
        {0x6252b70, 8, 0x3462f10},
        {0x6252b70, 9, 0x3462d20},
        {0x6252b70, 12, 0x3462fa0},
        {0x6252b70, 13, 0x3463030},
        {0x6252b70, 14, 0x3463050},
        {0x6252b70, 16, 0x3452bb0},
        {0x6252b70, 17, 0x3463070},
        {0x6252b70, 21, 0x34630e0},
        {0x607c380, 7, 0x25ffa70},
        {parameterTable, 28, parameterBitGetter},
        {0x65912a0, 1, 0x45019a0},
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

}  // namespace p0_transport
