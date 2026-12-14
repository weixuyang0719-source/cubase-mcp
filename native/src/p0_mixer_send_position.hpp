#pragma once
#include <cstdint>
#include <cstring>

namespace mixer_send_position {

// Live Audio Send 0 in ab8dfc4785021fcf binds this exact ASendSlot and
// parameter interface. The Cubase 15.0.30 native menu reads the same member.
// A false member offers Move to Pre-Fader, a true member Move to Post-Fader.
// Legacy sendPre masks and unqualified host layouts are outside this binding.
// See actual-provider-semantic-next/actual-provider-proof.json.
constexpr uintptr_t sendNodeVTable = 0x5f794f0;
constexpr uintptr_t sendOwnerVTable = 0x5f79048;
constexpr uintptr_t parameterVTable = 0x6596860;
constexpr uintptr_t sendNodeOffset = 0x48;
constexpr uintptr_t parameterOffset = 0x398;
struct Method { unsigned slot; uintptr_t rva; };
static constexpr Method methods[] = {{15, 0x455a8d0}, {17, 0x455a920}, {28, 0x4559210}, {29, 0x455aa20}};

static constexpr const auto& owner_constructor = ::compat_pins::tokens.k757;
static constexpr const auto& member_constructor_call = ::compat_pins::tokens.k758;
static constexpr const auto& member_registration = ::compat_pins::tokens.k759;
static constexpr const auto& parameter_constructor = ::compat_pins::tokens.k760;
static constexpr const auto& boolean_representation = ::compat_pins::tokens.k761;
static constexpr const auto& raw_getter = ::compat_pins::tokens.k762;
static constexpr const auto& context_action_select = ::compat_pins::tokens.k763;
static constexpr const auto& post_action_label_init = ::compat_pins::tokens.k764;
static constexpr const auto& pre_action_label_init = ::compat_pins::tokens.k765;
static constexpr const auto& owner_class_name = ::compat_pins::tokens.k766;
static constexpr const auto& member_resource_key = ::compat_pins::tokens.k767;
static constexpr const auto& move_to_post_text = ::compat_pins::tokens.k768;
static constexpr const auto& move_to_pre_text = ::compat_pins::tokens.k769;
static constexpr const auto& edit_bracket = ::compat_pins::tokens.k753;
static constexpr const auto& formatter_entry = ::compat_pins::tokens.k770;
static constexpr const auto& raw_setter_entry = ::compat_pins::tokens.k771;

struct Pin { uintptr_t rva; const unsigned char* bytes; size_t length; };
static constexpr Pin pins[] = {
    {0x1d4fb10, owner_constructor, sizeof(owner_constructor)},
    {0x1d4fba2, member_constructor_call, sizeof(member_constructor_call)},
    {0x1d4fe69, member_registration, sizeof(member_registration)},
    {0x4558d80, parameter_constructor, sizeof(parameter_constructor)},
    {0x4559080, boolean_representation, sizeof(boolean_representation)},
    {0x4559210, raw_getter, sizeof(raw_getter)},
    {0x1d512dd, context_action_select, sizeof(context_action_select)},
    {0x15a7512, post_action_label_init, sizeof(post_action_label_init)},
    {0x15a7602, pre_action_label_init, sizeof(pre_action_label_init)},
    {0x5f79648, owner_class_name, sizeof(owner_class_name)},
    {0x5f7a680, member_resource_key, sizeof(member_resource_key)},
    {0x5f79d38, move_to_post_text, sizeof(move_to_post_text)},
    {0x5f79d60, move_to_pre_text, sizeof(move_to_pre_text)},
    {0x455a8d0, edit_bracket, sizeof(edit_bracket)},
    {0x455a920, formatter_entry, sizeof(formatter_entry)},
    {0x455aa20, raw_setter_entry, sizeof(raw_setter_entry)},
};

template<class Read>bool qualified(uintptr_t base, uintptr_t parameter, uintptr_t node, Read read) {
    if (!base || !parameter || node < sendNodeOffset ||
        node > UINTPTR_MAX - parameterOffset || parameter != node - sendNodeOffset + parameterOffset) return false;
    uintptr_t pvt = 0, nvt = 0, owner = 0;
    if (!read(parameter, &pvt, sizeof(pvt)) || pvt != base + parameterVTable ||
        !read(node, &nvt, sizeof(nvt)) || nvt != base + sendNodeVTable ||
        !read(node - sendNodeOffset, &owner, sizeof(owner)) || owner != base + sendOwnerVTable) return false;
    for (const auto& method : methods) {
        uintptr_t actual = 0;
        if (!read(pvt + method.slot * sizeof(actual), &actual, sizeof(actual)) || actual != base + method.rva)
            return false;
    }
    for (const auto& pin : pins) {
        unsigned char actual[256]{};
        if (pin.length > sizeof(actual) || !read(base + pin.rva, actual, pin.length) ||
             compat_pins::compare(actual, pin.bytes, pin.length)) return false;
    }
    return true;
}

} // namespace mixer_send_position
