#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace p1_master_loudness_bindings {
// bigMeter getter 0x3600130 is reached only via the VSTVUChannel secondary vtable at
// +0x40 (rdata 0x6298850 = 0x6298820+0x30), so its `lea rdi,[r9+0x1790]` is
// primary+0x17d0; primary-vtable method 0x36002a0 (slot 0x430) reads [this+0x17d0].
constexpr uintptr_t bigMeterSlot = 0x17d0, primaryTable = 0x6298f48, accessTable = 0x6299010;
constexpr uintptr_t keyTable = 0x6261ed8, nativeKeyStringTable = 0x641ec28;
constexpr uintptr_t internalEffectTable = 0x6175660, nativeBindingOffset = 0x1069;
constexpr uintptr_t nativeBinding = 0x2c0f310;
struct Pin { uintptr_t rva; const char* hex; };
static constexpr Pin pins[] = {
    {0x3600191,
        ::compat_pins::tokens.k1739}, // cached_bigmeter_and_no_creation_branch
    {0x360025e,
        ::compat_pins::tokens.k1740}, // stock_return_existing_secondary
    {0x35fee68,
        ::compat_pins::tokens.k1741}, // bigmeter_type_and_device_constructor_roles
    {0x35feec7,
        ::compat_pins::tokens.k1742}, // bigmeter_registered_key_subobject_layout
    {0x35fd4df,
        ::compat_pins::tokens.k1743}, // stock_registered_id_and_existing_device_numeric_binding
    {0x35fefce,
        ::compat_pins::tokens.k1744}, // stock_bind_supplier_from_associated_internal_effect
    {0x35ff0a0,
        ::compat_pins::tokens.k1745}, // stock_registry_ids_and_names
    {0x35ff172,
        ::compat_pins::tokens.k1746}, // stock_loudness_contract_names
    {0x34b81d0,
        ::compat_pins::tokens.k1747}, // key_map_read_existing_list
    {0x34b7a79,
        ::compat_pins::tokens.k1748}, // key_node_layout_and_linkage
    {0x39cc530,
        ::compat_pins::tokens.k1749}, // exact_key_string_layout
    {0x2c0f310,
        ::compat_pins::tokens.k1750}, // native_numeric_parameter_lookup_and_type
    {0x2c20670,
        ::compat_pins::tokens.k1751}, // native_existing_unit_traversal
};
} // namespace p1_master_loudness_bindings
