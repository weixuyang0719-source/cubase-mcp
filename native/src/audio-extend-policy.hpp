#pragma once
// Deploy 25: outward Normal Sizing of an Audio event (reveal more of its clip), Cubase 15.0.30.287.
//
// Why the bridge must bound this itself (static RE, on-disk Cubase15.exe):
// - The original Trim constructors (left 0x3172a00 / right 0x3172c90) compute start/length/offset from the
//   requested boundary with no clip-end clamp (right: length = target - start; left: offset += delta).
// - The Trim command's do/undo (0x3172680) only swaps values through the AudioEvent setters, refusing only a
//   negative length; the AudioEvent setters are raw stores (start +0x60 at 0x1e28da0, length +0x68 at
//   0x1e28dc0, offset +0x70 at 0x1e28de0). So the UI tool clamps before it builds the command; a writer that
//   skips that clamp could point the event past the end (or before the start) of its clip.
// - PAudioClip (vt 0x5f97c08) slot 67 (+0x218, 0x1e3d240) returns the clip length in frames (int64): slot 66
//   (+0x210, 0x235b870) builds the clip's kind-10 duration from exactly (slot67 frames, slot68 sample rate).
//   Slot 68 is the rate getter the Audio planner already calls.
// This header is pure (no host calls) so the bound is unit-tested; the native planner feeds it the values
// the ORIGINAL constructor produced and the clip's own frame count.
#include <cmath>
#include <cstdint>
#include <cstring>

namespace audio_extend_policy {

constexpr uintptr_t clipVT = 0x5f97c08;          // PAudioClip primary vtable (same pin as audio_source_file)
constexpr uintptr_t clipFramesSlotOffset = 0x218; // slot 67
constexpr uintptr_t clipFramesFn = 0x1e3d240;
constexpr int64_t maxFrames = int64_t(1) << 40;   // ~290 days at 44.1 kHz: anything larger is not a clip length

// mov rcx,[rcx+1a8]; test rcx,rcx; je +c; mov rax,[rcx+10]; add rcx,10; jmp [rax+48]; xor eax,eax; ret
static constexpr const auto& clipFramesBytes = ::compat_pins::tokens.k68;

// `read(address, out, size)` over the running image (or a mapped copy at preferred base in tests).
template<class Read> bool clipFramesBinary(Read& read, uintptr_t image, uintptr_t clip) {
    if (!image || !clip) return false;
    uintptr_t vt = 0, fn = 0;
    unsigned char got[sizeof(clipFramesBytes)]{};
    return read(clip, &vt, sizeof(vt)) && vt == image + clipVT &&
           read(vt + clipFramesSlotOffset, &fn, sizeof(fn)) && fn == image + clipFramesFn &&
           read(fn, got, sizeof(got)) && ! compat_pins::compare(got, clipFramesBytes, sizeof(got));
}
// Same check for the image alone (vtable slot + code bytes), used by the offline PE test.
template<class Read> bool clipFramesImage(Read& read, uintptr_t image) {
    uintptr_t fn = 0;
    unsigned char got[sizeof(clipFramesBytes)]{};
    return image && read(image + clipVT + clipFramesSlotOffset, &fn, sizeof(fn)) && fn == image + clipFramesFn &&
           read(fn, got, sizeof(got)) && ! compat_pins::compare(got, clipFramesBytes, sizeof(got));
}

inline bool framesUsable(int64_t frames) { return frames > 0 && frames < maxFrames; }

struct Values { double start = 0, length = 0, offset = 0; };

// The constructor's result for an outward trim is acceptable only if:
//  - every value is finite, the event gets strictly longer, and stays inside the clip:
//    0 <= offset and offset + length <= frames (source sample units; caller guarantees the sample domain);
//  - right: start and offset unchanged (only the length grows);
//  - left : start moves earlier, offset decreases by exactly the length gained (same raw arithmetic the
//           constructor uses, compared bit-for-bit after the subtraction it performs).
inline bool outward(bool left, const Values& before, const Values& actual, int64_t frames) {
    for (double v : {before.start, before.length, before.offset, actual.start, actual.length, actual.offset})
        if (!std::isfinite(v)) return false;
    if (!framesUsable(frames) || before.length <= 0 || before.offset < 0 || actual.length <= before.length ||
        actual.offset < 0 || actual.offset + actual.length > double(frames)) return false;
    if (!left) return ! compat_pins::compare(&actual.start, &before.start, 8) && ! compat_pins::compare(&actual.offset, &before.offset, 8);
    const double gained = actual.length - before.length;
    return actual.start < before.start && actual.offset < before.offset &&
           std::fabs((before.offset - actual.offset) - gained) <= 1e-6 * (1.0 + std::fabs(gained));
}

// Informational bounds for a refusal (seconds, linear Audio in the sample domain): how far the event can
// grow. secondsPerUnit = formal span / raw length of the current event.
struct Reach { bool known = false; double maxEndSeconds = 0, minStartSeconds = 0; };
inline Reach reach(double formalStart, double formalEnd, const Values& before, int64_t frames) {
    Reach r;
    if (!framesUsable(frames) || !std::isfinite(formalStart) || !std::isfinite(formalEnd) || formalEnd <= formalStart ||
        !(before.length > 0) || before.offset < 0 || before.offset + before.length > double(frames)) return r;
    const double perUnit = (formalEnd - formalStart) / before.length;
    r.maxEndSeconds = formalEnd + (double(frames) - before.offset - before.length) * perUnit;
    r.minStartSeconds = formalStart - before.offset * perUnit;
    r.known = std::isfinite(r.maxEndSeconds) && std::isfinite(r.minStartSeconds);
    return r;
}

} // namespace audio_extend_policy
