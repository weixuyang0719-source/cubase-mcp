#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace neon_riff {
struct Wave {
    uint32_t sample_rate{};
    uint64_t frames{}, data_offset{}, data_size{};
    uint16_t channels{}, bits{}, block_align{};
};

inline uint16_t u16(const unsigned char* b) {
    return uint16_t(b[0]) | uint16_t(b[1]) << 8;
}
inline uint32_t u32(const unsigned char* b) {
    return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}

// Read(offset, destination, length) must fill the full requested span or return false.
// Read only, seeks past unknown chunks/media, and only commits metadata for a complete file.
template<class Read>
bool read_pcm(uint64_t file_size, Read read, Wave& result) {
    result = {};
    unsigned char riff[12], chunk[8], fmt[16];
    if (file_size < 44 || !read(0, riff, sizeof riff) ||
         compat_pins::compare(riff, "RIFF", 4) ||  compat_pins::compare(riff + 8, "WAVE", 4) ||
        8ull + u32(riff + 4) != file_size)
        return false;

    Wave parsed{};
    bool have_fmt = false, have_data = false;
    for (uint64_t pos = 12; pos < file_size;) {
        if (file_size - pos < sizeof chunk || !read(pos, chunk, sizeof chunk)) return false;
        const uint64_t size = u32(chunk + 4), body = pos + sizeof chunk;
        const uint64_t padded = size + (size & 1);
        if (padded > file_size - body) return false;
        if (size & 1) {
            unsigned char padding;
            if (!read(body + size, &padding, 1) || padding != 0) return false;
        }
        if (! compat_pins::compare(chunk, "fmt ", 4)) {
            if (have_fmt || size != sizeof fmt || !read(body, fmt, sizeof fmt) || u16(fmt) != 1)
                return false;
            parsed.channels = u16(fmt + 2);
            parsed.sample_rate = u32(fmt + 4);
            parsed.block_align = u16(fmt + 12);
            parsed.bits = u16(fmt + 14);
            if (!parsed.channels || !parsed.sample_rate || (parsed.bits != 16 && parsed.bits != 24) ||
                uint32_t(parsed.channels) * (parsed.bits / 8) != parsed.block_align ||
                uint64_t(parsed.sample_rate) * parsed.block_align != u32(fmt + 8))
                return false;
            have_fmt = true;
        } else if (! compat_pins::compare(chunk, "data", 4)) {
            if (!have_fmt || have_data || !size || size % parsed.block_align) return false;
            parsed.data_offset = body;
            parsed.data_size = size;
            parsed.frames = size / parsed.block_align;
            have_data = true;
        }
        pos = body + padded;
    }
    if (!have_fmt || !have_data) return false;
    result = parsed;
    return true;
}
}
