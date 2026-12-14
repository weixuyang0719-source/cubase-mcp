#pragma once

#include <cstdint>

namespace p0_audio_event_owner {

struct Join {
    uintptr_t trackEvent = 0;
    uintptr_t trackContent = 0;
    uintptr_t parentContext = 0;
    uintptr_t parentEvent = 0;
    uintptr_t parentContent = 0;
    uintptr_t graphParentContent = 0;
    uintptr_t audioEvent = 0;
    uintptr_t audioClip = 0;
    uintptr_t childEvent = 0;
    uintptr_t childContent = 0;
    uintptr_t graphChildContent = 0;
    uintptr_t childParentContext = 0;
};

static bool matches(const Join& binding) {
    return binding.trackEvent && binding.trackContent && binding.parentContext &&
        binding.audioEvent && binding.audioClip &&
        binding.parentEvent == binding.trackEvent &&
        binding.parentContent == binding.trackContent &&
        binding.parentContent == binding.graphParentContent &&
        binding.childEvent == binding.audioEvent &&
        binding.childContent == binding.audioClip &&
        binding.childContent == binding.graphChildContent &&
        binding.childParentContext == binding.parentContext;
}

}  // namespace p0_audio_event_owner
