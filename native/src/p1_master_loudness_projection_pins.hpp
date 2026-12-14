#pragma once
#include <cstdint>
namespace p1_master_loudness_projection {
constexpr uint32_t vstTimestamp=0x69e82432, vstImageSize=0x6c1c000;
constexpr uintptr_t vstController=0x5a95e20, vstConverter=0x5aafa08;
struct LowerPin {uintptr_t rva;const char* bytes;};
constexpr LowerPin lowerPins[] = {
    {0x4ae0e09,
        ::compat_pins::tokens.k1758}, // exact_builtin_loudness_controller_type
    {0x4b842ca,
        ::compat_pins::tokens.k1759}, // converter_allocated_and_attached_to_controller
    {0x4b82350,
        ::compat_pins::tokens.k1760}, // converter_type_and_param_descriptor_pointer
    {0x4b84b40,
        ::compat_pins::tokens.k1761}, // normalized_to_plain_controller_dispatch
    {0x4b823d0,
        ::compat_pins::tokens.k1762}, // bounded_existing_paramid_lookup
    {0x4b825e0,
        ::compat_pins::tokens.k1763}, // linear_normalized_to_plain_formula
    {0x4ae34ff,
        ::compat_pins::tokens.k1764}, // absolute_lufs_vs_relative_lu_display
    {0x4ae32cd,
        ::compat_pins::tokens.k1765}, // range_without_lufs_offset
    {0x4ae3386,
        ::compat_pins::tokens.k1766}, // true_peak_floor_in_native_display
    {0x4ae7617,
        ::compat_pins::tokens.k1767}, // raw_peak_amplitude_to_twenty_log10_dbtp
    {0x4ae7587,
        ::compat_pins::tokens.k1768}, // gate_value_is_dsp_state_not_measurement_enable
    {0x4ae8c29,
        ::compat_pins::tokens.k1769}, // existing_loudness_enable_and_hold_switch_encoding
    {0x4ae8443,
        ::compat_pins::tokens.k1770}, // measurement_enable_gates_processing
    {0x4ae8622,
        ::compat_pins::tokens.k1771}, // independent_stop_hold_flag
    {0x4ae3b40,
        ::compat_pins::tokens.k1772}, // meter_parameter_catalog
    {0x5a96688,
        ::compat_pins::tokens.k1773}, // no_signal_display_floor_minus_80
};
}
