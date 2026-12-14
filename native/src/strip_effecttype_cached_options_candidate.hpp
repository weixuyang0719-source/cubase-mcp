#pragma once
#include "strip_cached_menu_reader.hpp"
#include "plugin-selector1530-profile.hpp"
#include "p0_insert_slots_profile.hpp"

struct StripCachedOptions {
    RouteOptions options{};
    int32_t role = -1;
    bool roleKnown = false, extraFlagKnown = false;
    uint8_t extraFlag = 0;
    uintptr_t binding = 0, menu = 0;
};

static bool isStockStripMenuSlot(RouteRead& memory, uintptr_t node, uintptr_t parameter, int32_t role) {
    auto read = [&](uintptr_t address, void* out, size_t size) { return rr(memory, address, out, size); };
    uintptr_t owner = 0;
    uint32_t type = 0;
    // APluginSlot's constructor at 1d4aa03 embeds VstEffectTypeValue at +5a8.
    // Its role at binding+68 is the slot category at owner+610.
    return role >= 4 && role <= 9 &&
           p0_insert_slot_profile::owner(memory.imageBase, node, owner, read) &&
           parameter == owner + 0x5b8 &&
           rr(memory, owner + 0x284, &type, sizeof(type)) && type == 2;
}

static bool qualifiedStripMenuObject(RouteRead& memory, uintptr_t menu) {
    // UMenu constructor 46c2840 and collection constructor 46c9cf0.
    // The first prepare action calls UMenu::clear (46c3230), which dereferences all of these.
    uintptr_t primary = 0, secondary = 0, listView = 0, listCount = 0;
    uintptr_t collection = 0, collectionVT = 0, collectionOwner = 0, vector = 0, vectorVT = 0;
    uint8_t locked = 0;
    return menu &&
           rr(memory, menu, &primary, 8) && primary == memory.imageBase + 0x65be218 &&
           rr(memory, menu + 0x10, &secondary, 8) && secondary == memory.imageBase + 0x65be358 &&
           rr(memory, menu + 0xc8, &listView, 8) && listView == memory.imageBase + 0x65be3c0 &&
           rr(memory, listView + 0x40, &listCount, 8) && listCount == memory.imageBase + 0x46c32e0 &&
           rr(memory, menu + 0xd8, &collection, 8) && collection &&
           rr(memory, collection, &collectionVT, 8) && collectionVT == memory.imageBase + 0x65be8a8 &&
           rr(memory, collection + 0x30, &locked, 1) && locked == 0 &&
           rr(memory, collection + 0x38, &collectionOwner, 8) && collectionOwner == menu &&
           rr(memory, collection + 0x28, &vector, 8) && vector &&
           rr(memory, vector, &vectorVT, 8) && vectorVT == memory.imageBase + 0x65be830;
}

// Caller owns the current effectType HostParameter and GUI-thread/owner lease.
static StripCachedOptions readStripEffectTypeCachedOptions(RouteRead& memory, uintptr_t parameter) {
    StripCachedOptions out;
    auto fail = [&](const char* status) {
        out.options.status = status;
        return out;
    };
    if (!memory.versionVerified || parameter < 0x10)
        return fail("requires_verified_PE_and_owned_host_parameter");
    auto read = [&](uintptr_t address, void* dest, size_t size) { return rr(memory, address, dest, size); };
    if (!plugin_selector1530::parameter(read, memory.imageBase, parameter))
        return fail("effect_type_host_parameter_vtable_mismatch");

    const uintptr_t binding = parameter - 0x10;
    std::string kind;
    if (!classKey(memory, binding, &kind) || kind != "VstEffectTypeValue")
        return fail("effect_type_binding_class_unverified");
    out.binding = binding;
    if (!rr(memory, binding + 0x40, &out.options.currentID, 4) ||
        !rr(memory, binding + 0x60, &out.options.listFlags, 4) ||
        !rr(memory, binding + 0x58, &out.menu, 8))
        return fail("effect_type_binding_unreadable");
    out.roleKnown = rr(memory, binding + 0x68, &out.role, 4);
    out.extraFlagKnown = rr(memory, binding + 0x6c, &out.extraFlag, 1);
    if (!(out.options.listFlags & 1))
        return fail("effect_type_item_ID_mode_unverified");
    if (!out.menu)
        return fail("effect_type_menu_unprepared");
    if (!qualifiedStripMenuObject(memory, out.menu))
        return fail("effect_type_menu_object_unverified");
    // Stock preparation at 2c38d10 clears this role's cache and immediately returns.
    if (out.roleKnown && out.role == 4)
        return fail("stock_strip_role_4_options_unavailable");
    out.options.available = walkOptions(memory, out.menu, {}, out.options, 0);
    if (out.options.available) out.options.status = out.options.items.empty() ?
        "effect_type_cache_empty_requires_prepare" :
        "effect_type_slot_filtered_cache_read_selectability_and_CID_pending";
    return out;
}
