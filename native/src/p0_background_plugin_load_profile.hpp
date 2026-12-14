#pragma once
#include <cstddef>
#include <cstdint>

namespace p0_background_plugin_load_profile {

constexpr uintptr_t insertVT = 0x5f77f80;
constexpr uintptr_t synthVT = 0x5f7e2c8;
constexpr uintptr_t slotLoad = 0x1d46f10;
constexpr uintptr_t synthLoad = 0x1d6b6e0;
constexpr uintptr_t registryAcceptsCid = 0x2886990;

template<class UID> struct SetFxParams {
    UID cid;
    // The ordinary selected-load caller initializes this same block at 1d45e9f.
    uint8_t finishFlag = 0;
    uint8_t openEditor = 0;
    uint8_t skipDiscardQuestion = 0;
    uint8_t normalLifecycle = 1;
    uint32_t pad = 0;
    uintptr_t inputLanes = 0;
    uintptr_t outputLanes = 0;
};

struct CodePin { uintptr_t rva; size_t size; uint64_t digest; };
static constexpr CodePin pins[] = {
    {0x1d46f10, 0x9f, 0x8b0e788c83eb589fULL},
    {0x1d46fc0, 0x663, 0x7fa8dcc4941d77fbULL},
    {0x1d4e860, 0x18e, 0xf392ac3646a9a1b2ULL},
    {0x1d496d0, 0x1d1, 0x84625b41afd8e99aULL},
    {0x1d6b6e0, 0xd9, 0x3061d8fc1d0658d8ULL},
    {0x2886990, 0x428, 0x1e291b27b67d4d6eULL},
    {0x3342630, 0x8, 0x985627134b963e85ULL},
    {0x3342650, 0x8, 0x9d7b2d9e32dbd264ULL},
};

template<class Read> bool binary(uintptr_t image, Read& read) {
    if (!image) return false;
    for (const auto& pin : pins) {
        unsigned char data[0x700]{};
        if (!pin.size || pin.size > sizeof(data) || !read(image + pin.rva, data, pin.size)) return false;
        uint64_t digest = 14695981039346656037ULL;
        for (size_t i = 0; i < pin.size; ++i) {
            digest ^= data[i];
            digest *= 1099511628211ULL;
        }
        if (digest != pin.digest) return false;
    }
    return true;
}

template<class Read> bool receiver(uintptr_t image, uintptr_t owner, bool instrument, Read& read) {
    if (!image || !owner) return false;
    uintptr_t vt = 0, action = 0;
    return read(owner, &vt, sizeof(vt)) && vt == image + (instrument ? synthVT : insertVT) &&
           read(vt + 0x450, &action, sizeof(action)) && action == image + (instrument ? synthLoad : slotLoad);
}

} // namespace p0_background_plugin_load_profile
