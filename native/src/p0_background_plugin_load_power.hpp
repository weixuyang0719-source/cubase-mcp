#pragma once
#include <cstdint>

// Post-SetFx slot power contract for the scoped background plug-in load (twelfth deploy).
// SetFx leaves the slot's "on" parameter (APluginSlot +0x348; parameter object at +0x358) at 0,
// so the device, its VST3 adapter and IComponent::setActive stay off: a silent Instrument or a
// non-processing Insert, saved that way with the project. Cubase's own selected-load handler
// (0x1d45760) switches "on" to 1 right after its SetFx. These are the pure decisions the native
// path takes around that step, kept here so a contract test can pin them.
namespace p0_background_plugin_load_power {

constexpr uintptr_t onMemberOffset = 0x348;
constexpr uintptr_t parameterInMember = 0x10;

struct Observation {
    bool known = false;            // the "on" parameter qualified and read exactly 0 or 1
    bool on = false;
    bool activationKnown = false;  // the device/adapter/component binding qualified
    bool active = false;           // source, device, adapter and component all on
};

constexpr uintptr_t parameterFor(uintptr_t slotOwner) {
    return slotOwner ? slotOwner + onMemberOffset + parameterInMember : 0;
}

constexpr bool needsSwitchOn(bool loading, bool verified, const Observation& o) {
    return loading && verified && o.known && !o.on;
}

// An unqualified observation is reported as unknown (null), never as a failure.
constexpr bool settled(bool loading, bool verified, const Observation& o) {
    return !loading || !verified || !o.known || (o.on && (!o.activationKnown || o.active));
}

constexpr const char* failure(bool loading, const Observation& o) {
    return !loading || !o.known ? nullptr :
           !o.on ? "plugin_loaded_but_slot_power_stayed_off" :
           o.activationKnown && !o.active ? "plugin_loaded_but_processor_not_activated" : nullptr;
}

} // namespace p0_background_plugin_load_power
