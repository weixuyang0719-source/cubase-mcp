#pragma once
#include "p0_native_pin_verify.hpp"
#include <cstdint>

// The empty stock model is created by AAudioEvent on first clip attachment.
// This reader accepts the observed VolumeCurveDataNode layout only. It never
// calls model code, reads curve points, or grants a fallback for custom state.
namespace p0_audio_volume_model {

static constexpr uintptr_t modelVtable = 0x5f97008;
static constexpr uintptr_t clipVtable = 0x5f97c08;

template<class Read>bool profile(uintptr_t image, Read& read) {
    static constexpr p0_native_pin_verify::Pin pins[] = {
        {0x1e28333, ::compat_pins::tokens.k1405},
        {0x1e28399, ::compat_pins::tokens.k1406},
        {0x1e28538, ::compat_pins::tokens.k1407},
        {0x1e2932b, ::compat_pins::tokens.k1408},
        {0x1e29365, ::compat_pins::tokens.k1409},
        {0x1e303e4, ::compat_pins::tokens.k1410},
        // The stock model clone starts with no owner. Kind 10 copies kind/scale;
        // descriptor +0x10 is only copied by the separate kinds 0 and 17 path.
        {0x318c651, ::compat_pins::tokens.k1411},
        // The base preserves bits 2 and 3. The derived clone preserves bit 10
        // and sets bit 9, so the exact 0x408 source becomes a 0x608 clone.
        {0x318c6a0, ::compat_pins::tokens.k1412},
        {0x31b869b, ::compat_pins::tokens.k1413},
        {0x31b88c4, ::compat_pins::tokens.k1414},
        {0x318c827, ::compat_pins::tokens.k1415},
        {0x3433bf6, ::compat_pins::tokens.k1416},
        {0x4553b19, ::compat_pins::tokens.k1417},
        {0x4550a13, ::compat_pins::tokens.k1418},
        // Split explicitly rebinds both clones to the clip owner through the
        // event's owned-model accessor before submit.
        {0x31a6154, ::compat_pins::tokens.k1419},
        {0x1e2953b, ::compat_pins::tokens.k1420},
        {0x1e29600, ::compat_pins::tokens.k1421},
        {0x31a7d5d, ::compat_pins::tokens.k1422},
        {0x31a7dc3, ::compat_pins::tokens.k1423},
        // A copied model skips first-clip initialization. Split's empty-model
        // reassignment writes the project owner and leaves its clone flags intact.
        {0x1e292e3, ::compat_pins::tokens.k1424},
        {0x318d268, ::compat_pins::tokens.k1425},
        {0x318d3f2, ::compat_pins::tokens.k1426},
    };
    static constexpr p0_native_pin_verify::SlotPin slots[] = {
        {modelVtable, 0x30, 0x1e2fd90}, {modelVtable, 0x60, 0x318d3e0},
        {modelVtable, 0xc0, 0x1e303c0}, {modelVtable, 0xd8, 0x31b8970}, {modelVtable, 0x138, 0x31b8f50},
        {0x5f968e8, 0x1f8, 0x1e293e0}, {0x5f968e8, 0x228, 0x1e291e0},
        {0x5f968e8, 0x388, 0x1e29520}, {0x5f968e8, 0x398, 0x1e29600},
        {0x5ede808, 0xe0, 0x4553ae0}, {0x5f48e68, 0xd0, 0x19b73d0}, {0x6595b28, 0xd0, 0x19b73c0},
    };
    return p0_native_pin_verify::verifyTables(image, read, pins, slots, nullptr);
}

enum class Phase { ImportedSource, DetachedClone, ProjectBoundClone };

struct Scope {
    uintptr_t image = 0, projectObject = 0;
    uint64_t sampleScale = 0;
    // The qualified state of the SOURCE event's model. Duplicate/Split re-check the
    // source with this phase after queueing, so it must be the phase that qualified it.
    Phase source = Phase::ImportedSource;
};
static constexpr uint32_t importedModelFlags = 0x408;
static constexpr uint32_t clonedModelFlags = 0x608;

template<class Read>bool empty(Read& read, const Scope& scope, uintptr_t primary, uintptr_t clip,
                               uintptr_t model, Phase phase, const char** failure = nullptr) {
    if (failure) *failure = nullptr;
    const auto fail = [&](const char* field) {
        if (failure) *failure = field;
        return false;
    };
    if (!scope.image || !scope.projectObject || !scope.sampleScale || !primary || !clip || !model ||
        primary == model || primary == clip || clip == model) return fail("scope_or_identity");
    auto field = [&](uintptr_t address, size_t offset, auto value) {
        decltype(value) actual = {};
        return address && address <= UINTPTR_MAX - offset && read(address + offset, &actual, sizeof(actual)) &&
               actual == value;
    };
    const auto ptr = [&](uintptr_t address, size_t offset, uintptr_t value) {
        return field(address, offset, value);
    };
    const auto nativeClass = [&](uintptr_t address, size_t offset, uintptr_t rva) {
        return ptr(address, offset, scope.image + rva);
    };
    const auto expectedOwner = phase == Phase::DetachedClone ? uintptr_t{0} : scope.projectObject;
    const auto expectedFlags = phase == Phase::ImportedSource ? importedModelFlags : clonedModelFlags;
    if (!nativeClass(primary, 0, 0x5f968e8) || !ptr(primary, 0x48, clip) || !ptr(primary, 0x50, model))
        return fail("event_clip_or_model_binding");
    if (!nativeClass(clip, 0, clipVtable) || !ptr(clip, 0x30, scope.projectObject))
        return fail("clip_class_or_project_owner");
    if (!nativeClass(model, 0, modelVtable) || !ptr(model, 0x10, 0))
        return fail("model_class_or_base_attributes");
    if (!ptr(model, 0x30, expectedOwner)) return fail("model_owner");

    uint32_t nameFlags = 0;
    if (!nativeClass(model, 0x18, 0x5ec8c78) || model > UINTPTR_MAX - 0x110 ||
        !read(model + 0x28, &nameFlags, sizeof(nameFlags)) || (nameFlags & 0x3fffffff))
        return fail("model_name");
    if (!field(model, 0x38, uint32_t{10}) || !field(model, 0x40, scope.sampleScale))
        return fail("model_sample_descriptor");
    if (!field(model, 0x50, expectedFlags)) return fail("model_flags");
    if (!ptr(model, 0x80, 0) || !ptr(model, 0x88, 0) || !field(model, 0x90, uint32_t{0}))
        return fail("model_runtime_state");

    uintptr_t observer = 0;
    if (!nativeClass(model, 0x58, 0x5ede808) || !field(model, 0x68, uint32_t{1}) ||
        !read(model + 0x70, &observer, sizeof(observer)) || !observer || !ptr(model, 0x78, observer) ||
        !ptr(observer, 0, 0) || !ptr(observer, 8, primary)) return fail("model_observer_list");
    if (!nativeClass(model, 0x98, 0x5f48e68) || !field(model, 0xa8, uint32_t{0}) ||
        !ptr(model, 0xb0, 0) || !ptr(model, 0xb8, 0)) return fail("model_point_list");

    static constexpr size_t memberLists[] = {0xc0, 0xe8};
    for (size_t list : memberLists)
        if (!nativeClass(model, list, 0x6595b28) || !field(model, list + 0x1c, uint32_t{0}) ||
            !ptr(model, list + 0x20, 0)) return fail("model_member_attributes");

    if (!ptr(primary, 0x48, clip) || !ptr(primary, 0x50, model) || !ptr(model, 0x70, observer))
        return fail("model_identity_changed_during_read");
    return true;
}

// A source event qualifies in either empty, project-owned state observed live on
// 15.0.30 (b1103d99 probe): 0x408 for headless imports and Render-in-Place
// products, 0x608 for Split and Duplicate products (pinned clone sets bit 9 and
// keeps bits 2/3/10, so a 0x608 source clones to 0x608 again). Every other layout
// predicate stays exact; any other flags value is refused before submit.
template<class Read>bool qualifiedSource(Read& read, Scope& scope, uintptr_t primary, uintptr_t clip,
                                         uintptr_t model, const char** failure = nullptr,
                                         uint32_t* observedFlags = nullptr) {
    uint32_t flags = 0;
    const bool flagsRead = model && model <= UINTPTR_MAX - 0x54 && read(model + 0x50, &flags, sizeof(flags));
    if (observedFlags) *observedFlags = flagsRead ? flags : 0;
    const Phase phase = flagsRead && flags == clonedModelFlags ? Phase::ProjectBoundClone : Phase::ImportedSource;
    if (!empty(read, scope, primary, clip, model, phase, failure)) return false;
    scope.source = phase;
    return true;
}

}  // namespace p0_audio_volume_model
