#include "automation_point_transaction_core.hpp"

// Cubase 15.0.30's ShowParameter notification calls the same native view
// handler with a zero flag, which preserves other parameter lanes. The
// handler accepts one MAutomationTrack.
namespace automation_lane_display {

constexpr uintptr_t revealRva = 0x2232200;
constexpr uintptr_t visibilityGetterRva = 0x225e280;
constexpr uintptr_t lanePrimaryVtableRva = 0x6005740;
constexpr uintptr_t laneGenericVtableRva = 0x6005c08;
constexpr uintptr_t laneGenericOffset = 0x20;
constexpr uintptr_t laneVisibilityViewOffset = 0x1a8;
constexpr uintptr_t visibilityGetterOffset = 0x20;

static constexpr const auto& revealEntry = ::compat_pins::tokens.k126;
static constexpr const auto& nativeNotificationCall = ::compat_pins::tokens.k127;
static constexpr const auto& visibilityGetter = ::compat_pins::tokens.k128;

template<size_t Size> static bool pinned(uintptr_t address, const unsigned char (&expected)[Size]) {
    const auto* code = reinterpret_cast<const void*>(address);
    return readableNative(code, Size) &&  compat_pins::compare(code, expected, Size) == 0;
}

static const char* reveal(BridgeUnknown* project, BridgeUnknown* genericLane) {
    const uintptr_t image = uintptr_t(GetModuleHandleW(nullptr));
    if (!project || !genericLane || !image ||
        !pinned(image + revealRva, revealEntry) ||
        !pinned(image + 0x223d81f, nativeNotificationCall) ||
        !pinned(image + visibilityGetterRva, visibilityGetter))
        return "native_view_unavailable";

    const uintptr_t generic = uintptr_t(genericLane);
    const uintptr_t track = generic - laneGenericOffset;
    const uintptr_t view = track + laneVisibilityViewOffset;
    uintptr_t genericVtable = 0, primaryVtable = 0, viewVtable = 0, getter = 0;
    if (!automationLaneReadWord(generic, genericVtable) ||
        genericVtable != image + laneGenericVtableRva ||
        !automationLaneReadWord(track, primaryVtable) ||
        primaryVtable != image + lanePrimaryVtableRva ||
        !automationLaneReadWord(view, viewVtable) ||
        !automationLaneReadWord(viewVtable + visibilityGetterOffset, getter) ||
        getter != image + visibilityGetterRva)
        return "lane_view_unavailable";

    auto active = currentProjectOwned();
    const bool sameProject = active == project;
    if (active) active->release();
    if (!sameProject) return "project_changed";

    using Visible = bool(*)(void*);
    using Reveal = bool(*)(void*, bool);
    auto visible = reinterpret_cast<Visible>(getter);
    const char* status = "not_visible";
    auto apply = [&] {
        // The lane flag can remain set when its parent automation group is
        // collapsed. Cubase's ShowParameter handler also opens that group.
        const bool changed = reinterpret_cast<Reveal>(image + revealRva)(reinterpret_cast<void*>(track), false);
        if (visible(reinterpret_cast<void*>(view))) status = changed ? "revealed" : "already_visible";
    };
    if (!nativeGuardedWindow(apply, "automation_lane_display")) return "native_view_error";
    return status;
}

static void emit(FILE* out, const ApxResult& result, BridgeUnknown* project, BridgeUnknown* lane) {
    if (result.error || !result.submitted || !result.effect) return;
    fputs(",\"lane_display\":", out);
    jsonString(out, reveal(project, lane));
}

} // namespace automation_lane_display
