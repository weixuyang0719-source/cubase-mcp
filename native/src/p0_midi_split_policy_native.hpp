#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "p0_midi_split_policy_profiles.hpp"

namespace p0_midi_split_policy {
enum class CrossingNotePolicy { Split, KeepLeft };

static bool parseCrossingNotePolicy(const char* value, CrossingNotePolicy& policy) {
    if (!value) return false;
    if (!strcmp(value, "split")) policy = CrossingNotePolicy::Split;
    else if (!strcmp(value, "keep_left")) policy = CrossingNotePolicy::KeepLeft;
    else return false;
    return true;
}

static bool profile(const unsigned char* image) {
    if (!image) return false;
    for (const auto& pin : codePins) {
        const auto bytes = image + pin.rva;
        if (!readableNative(bytes, pin.size)) return false;
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = 0; i < pin.size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
        if (hash != pin.fnv1a) return false;
    }
    for (const auto& pin : vtablePins) {
        void* target = nullptr;
        if (!nativePointerAt((void*)image, pin.table + pin.offset, &target) ||
                target != image + pin.target) return false;
    }
    return true;
}

struct PredicateVtable {
    void* (*destroy)(void*, unsigned);
    bool (*test)(void*, void*);
};

struct StockPredicate {
    const PredicateVtable* vtable;
};

struct NotePolicySelector {
    const PredicateVtable* vtable;
    const unsigned char* image;
    CrossingNotePolicy policy;
    StockPredicate stock;
};

static_assert(sizeof(void*) == 8);
static_assert(sizeof(StockPredicate) == sizeof(void*));
static_assert(offsetof(PredicateVtable, test) == sizeof(void*));
static_assert(std::is_standard_layout_v<NotePolicySelector> && offsetof(NotePolicySelector, vtable) == 0);

static bool ordinaryNotePrimary(const unsigned char* image, void* event) {
    // Match the three concrete interfaces already used by the Note channel reader.
    void* primary = nullptr;
    void* generic = nullptr;
    void* typed = nullptr;
    return nativePointerAt(event, 0, &primary) && primary == image + 0x5f3b8f8
        && nativePointerAt(event, 0x20, &generic) && generic == image + 0x5f3bcc8
        && nativePointerAt(event, 0x40, &typed) && typed == image + 0x5f3bdd0;
}

static void* borrowedLifetime(void* object, unsigned) {
    // The original caller places the predicate on its stack and never transfers it.
    return object;
}

static bool splitCrossingEvent(void* object, void* event) {
    auto& selector = *static_cast<NotePolicySelector*>(object);
    if (ordinaryNotePrimary(selector.image, event)) return selector.policy == CrossingNotePolicy::Split;
    return selector.stock.vtable->test(&selector.stock, event);
}

static constexpr PredicateVtable selectorVtable{borrowedLifetime, splitCrossingEvent};

// Bind one private synchronous selector. Callers retain the exact source Part
// and parent time context separately before considering the detached builder.
static bool bindCrossingNoteSelector(const unsigned char* image, CrossingNotePolicy policy,
                                     NotePolicySelector& selector) {
    selector = {};
    if ((policy != CrossingNotePolicy::Split && policy != CrossingNotePolicy::KeepLeft) || !profile(image))
        return false;
    selector = {&selectorVtable, image, policy,
                {reinterpret_cast<const PredicateVtable*>(image + 0x5f40018)}};
    return true;
}

// The original MMidiPart wrapper calls this builder with a stack predicate.
// Outputs are detached native candidates. This component does not call it.
static constexpr uintptr_t detachedPartBuilderRva = 0x31bb510;
using DetachedPartBuilder = bool(*)(void* sourcePrimary, void* parentTimeContext, double cut,
                                    const NotePolicySelector* selector, void** left, void** right);
}
