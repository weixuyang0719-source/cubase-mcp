#pragma once
// Build 39 (Musical Mode, read side): the file tempo as Cubase can see it = the RIFF/WAVE `acid` chunk (Acidized loop).
// Pure parser over a bounded random-access reader; no host call. Live fact (executor): an ACID-chunk loop follows a
// project tempo change (4.80 s -> 3.43 s, end stays at bar 3), a plain WAV does not.
// acid chunk layout (24 bytes, little endian): u32 flags (0x01 one-shot, 0x02 root note set, 0x04 stretch, 0x08 disk-based,
// 0x10 high-octave), u16 root note, u16 reserved, f32 reserved, u32 beats, u16 meter denominator, u16 meter numerator,
// f32 tempo (BPM).
#include <cstdint>
#include <cstring>
#include <cmath>
namespace acid_chunk {
struct Info {
    bool riffWave = false, fmtFound = false, dataFound = false, acidFound = false;
    uint16_t format = 0, channels = 0, bitsPerSample = 0;
    uint32_t sampleRate = 0, blockAlign = 0;
    uint64_t dataBytes = 0, chunksWalked = 0;
    uint32_t acidFlags = 0, beats = 0;
    uint16_t rootNote = 0, meterDenominator = 0, meterNumerator = 0;
    float tempo = 0;
    const char* error = "unread";
    bool oneShot() const { return (acidFlags & 1) != 0; }
    bool stretch() const { return (acidFlags & 4) != 0; }
    double seconds() const { return sampleRate && blockAlign ? double(dataBytes / blockAlign) / double(sampleRate) : 0; }
    // what the file claims: tempo from the chunk, and (when beats are given) the tempo implied by the audio length
    double impliedTempo() const { const double s = seconds(); return beats && s > 0 ? 60.0 * double(beats) / s : 0; }
};
inline uint16_t le16(const unsigned char* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
// read(offset, buffer, n) -> bool (exactly n bytes). size = file size. Walks at most 4096 chunk headers.
template <class Read> Info parse(Read read, uint64_t size) {
    Info r;
    unsigned char h[12]{};
    if (size < 12 || !read(0, h, 12)) { r.error = "file_header_unreadable"; return r; }
    if ( compat_pins::compare(h, "RIFF", 4) ||  compat_pins::compare(h + 8, "WAVE", 4)) { r.error =  compat_pins::compare(h, "RF64", 4) ? "not_RIFF_WAVE" : "RF64_not_parsed"; return r; }
    r.riffWave = true;
    uint64_t at = 12;
    while (at + 8 <= size && r.chunksWalked < 4096) {
        unsigned char c[8]{};
        if (!read(at, c, 8)) { r.error = "chunk_header_unreadable"; return r; }
        ++r.chunksWalked;
        const uint32_t n = le32(c + 4);
        const uint64_t body = at + 8;
        if (! compat_pins::compare(c, "fmt ", 4) && n >= 16 && body + 16 <= size) {
            unsigned char b[16]{};
            if (!read(body, b, 16)) { r.error = "fmt_unreadable"; return r; }
            r.fmtFound = true; r.format = le16(b); r.channels = le16(b + 2); r.sampleRate = le32(b + 4);
            r.blockAlign = le16(b + 12); r.bitsPerSample = le16(b + 14);
        } else if (! compat_pins::compare(c, "data", 4)) {
            r.dataFound = true; r.dataBytes = body + n <= size ? n : size - body;
        } else if (! compat_pins::compare(c, "acid", 4) && n >= 24 && body + 24 <= size) {
            unsigned char b[24]{};
            if (!read(body, b, 24)) { r.error = "acid_unreadable"; return r; }
            r.acidFound = true; r.acidFlags = le32(b); r.rootNote = le16(b + 4); r.beats = le32(b + 12);
            r.meterDenominator = le16(b + 16); r.meterNumerator = le16(b + 18);
            uint32_t t = le32(b + 20); memcpy(&r.tempo, &t, 4);
            if (!std::isfinite(r.tempo)) r.tempo = 0;
        }
        at = body + uint64_t(n) + (n & 1);               // RIFF pad byte
    }
    r.error = r.fmtFound && r.dataFound ? nullptr : "fmt_or_data_chunk_missing";
    return r;
}
}  // namespace acid_chunk
