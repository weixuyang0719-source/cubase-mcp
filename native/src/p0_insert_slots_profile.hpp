#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace p0_insert_slot_profile {

// Exact Cubase 15.0.30.287 APluginSlot registration and member interfaces.
// Each addressed slot must supply this Mixer node and its own host parameter.
constexpr uintptr_t ownerVT = 0x5f77f80;
constexpr uintptr_t nodeVT = 0x5f78440;
constexpr uintptr_t nodeOffset = 0x48;
constexpr uintptr_t parameterVT = 0x6599b08;
constexpr uintptr_t parameterPrimaryVT = 0x65998b8;
constexpr uintptr_t bypassOffset = 0x398;
constexpr uintptr_t onOffset = 0x348;
constexpr uintptr_t bypassGetter = 0x1d466d0;
constexpr uintptr_t textEnd = 0x5c325b3;

static constexpr const auto& insert_constructor = ::compat_pins::tokens.k746;
static constexpr const auto& registered_field_types = ::compat_pins::tokens.k747;
static constexpr const auto& on_and_bypass_bindings = ::compat_pins::tokens.k748;
static constexpr const auto& bypass_native_read = ::compat_pins::tokens.k749;
static constexpr const auto& node_lookup = ::compat_pins::tokens.k715;
static constexpr const auto& bool_variant_constructor = ::compat_pins::tokens.k750;
static constexpr const auto& normalized_reader = ::compat_pins::tokens.k751;
static constexpr const auto& normalized_setter = ::compat_pins::tokens.k752;
static constexpr const auto& edit_bracket = ::compat_pins::tokens.k753;
static constexpr const auto& on_name = ::compat_pins::tokens.k754;
static constexpr const auto& bypass_name = ::compat_pins::tokens.k755;
static constexpr const auto& first_on_row_tag_and_offset = ::compat_pins::tokens.k756;

struct Pin { uintptr_t rva; const unsigned char* data; size_t size; };
static constexpr Pin pins[] = {
    {0x1d4a8fd, insert_constructor, sizeof(insert_constructor)},
    {0x1d4a985, registered_field_types, sizeof(registered_field_types)},
    {0x1d4a6d1, on_and_bypass_bindings, sizeof(on_and_bypass_bindings)},
    {0x1d466d0, bypass_native_read, sizeof(bypass_native_read)},
    {0x3319700, node_lookup, sizeof(node_lookup)},
    {0x45849cb, bool_variant_constructor, sizeof(bool_variant_constructor)},
    {0x4584e30, normalized_reader, sizeof(normalized_reader)},
    {0x45856a0, normalized_setter, sizeof(normalized_setter)},
    {0x455a8d0, edit_bracket, sizeof(edit_bracket)},
    {0x5f5fe4c, on_name, sizeof(on_name)},
    {0x5ed7218, bypass_name, sizeof(bypass_name)},
    {0x75c0a90, first_on_row_tag_and_offset, sizeof(first_on_row_tag_and_offset)},
};

struct Method { uintptr_t vtable; unsigned index; uintptr_t rva; };
static constexpr Method methods[] = {
    {0x5f78440, 3, 0x33195a0},
    {0x5f78440, 8, 0x3319700},
    {0x5f78440, 10, 0x3319760},
    {0x5f78440, 11, 0x3319780},
    {0x5f77f80, 114, 0x1d4a640},
    {0x5f77f80, 120, 0x1d466d0},
    {0x6599b08, 15, 0x455a8d0},
    {0x6599b08, 17, 0x455a920},
    {0x6599b08, 28, 0x4584e30},
    {0x6599b08, 29, 0x45856a0},
};

template<class Read>bool binary(uintptr_t image, Read& read) {
    if (!image) return false;
    for (const auto& pin : pins) {
        unsigned char bytes[256]{};
        if (pin.size > sizeof(bytes) || !read(image + pin.rva, bytes, pin.size) ||  compat_pins::compare(bytes, pin.data, pin.size))
            return false;
    }
    for (const auto& method : methods) {
        uintptr_t address = 0;
        if (!read(image + method.vtable + method.index * sizeof(address), &address, sizeof(address)) ||
            address != image + method.rva) return false;
    }
    return true;
}

template<class Read>bool owner(uintptr_t image, uintptr_t node, uintptr_t& out, Read& read) {
    if (node < nodeOffset) return false;
    uintptr_t nativeVT = 0, mixerVT = 0;
    const auto candidate = node - nodeOffset;
    if (!read(node, &mixerVT, sizeof(mixerVT)) || mixerVT != image + nodeVT ||
        !read(candidate, &nativeVT, sizeof(nativeVT)) || nativeVT != image + ownerVT) return false;
    out = candidate;
    return true;
}

template<class Read>bool member(uintptr_t image, uintptr_t owner, uintptr_t parameter, uintptr_t offset, Read& read) {
    if (!owner || !parameter || owner > UINTPTR_MAX - offset - 0x10 || parameter != owner + offset + 0x10) return false;
    uintptr_t vt = 0, primary = 0, source = 0, sourceVT = 0, sourceSetter = 0;
    return read(parameter, &vt, sizeof(vt)) && vt == image + parameterVT &&
           read(parameter - 0x10, &primary, sizeof(primary)) && primary == image + parameterPrimaryVT &&
           read(parameter + 0x38, &source, sizeof(source)) && source &&
           read(source, &sourceVT, sizeof(sourceVT)) && sourceVT &&
           read(sourceVT + 0x110, &sourceSetter, sizeof(sourceSetter)) &&
           sourceSetter >= image + 0x1000 && sourceSetter - image < textEnd;
}

} // namespace p0_insert_slot_profile
