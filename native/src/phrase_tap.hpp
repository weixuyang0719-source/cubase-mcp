#pragma once
// D72 Listen telemetry v1. One Reader per phrase pass on the bridge UI thread.
// Opens just the supplied control and ring metadata with FILE_MAP_READ. No PCM,
// discovery, transport dispatch, pumping, waiting, persistent host pointers or ownership transfer.
// A valid sample clock is evidence of continuity, not authorization to stop a new playback.
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <limits>

namespace phrase_tap {
struct Source {
    char uid[40]{};
    uint32_t host = 0, owner = 0, generation = 0;
    uint64_t label = 0, armed = 0;
    double rate = 0;
};
struct Head {
    uint64_t serial = 0;
    int64_t end = 0;                // project sample, exclusive
    uint32_t epoch = 0, frames = 0; // last block, not whole pass
    double age = 0;                 // QPC seconds since last block
};

namespace detail {
constexpr size_t page = 4096, slots = 65536;
#pragma pack(push, 8)
struct Control {
    uint64_t request, ack;
    uint32_t host, owner, generation, error;
    double rate;
    uint64_t label;
};
struct Header {
    uint64_t capacity, reserved, published, status, discontinuity, alive, label, version;
    uint64_t callbacks, delivered, captured, stopped, offline, noContext, oversize, prefetch;
    uint64_t starts, stops, stamp, silent;
};
struct Block {
    uint64_t id, offset;
    int64_t project, continuous, stamp;
    double music[5];
    int32_t num, den, frames, channels;
    uint32_t flags, epoch;
};
#pragma pack(pop)
static_assert(sizeof(void*) == 8 && sizeof(Control) == 48 && offsetof(Control, label) == 40);
static_assert(sizeof(Header) == 160 && offsetof(Header, starts) == 128 && offsetof(Header, label) == 48);
static_assert(sizeof(Block) == 104 && offsetof(Block, frames) == 88 && offsetof(Block, flags) == 96);
constexpr size_t metadata = page + slots * sizeof(Block);
inline bool validId(const char (&id)[40]) noexcept {
    if (id[0] != '{' || id[37] != '}' || id[38] != '\0') return false;
    for (size_t i = 1; i < 37; ++i) {
        const char x = id[i];
        if (i == 9 || i == 14 || i == 19 || i == 24) {
            if (x != '-') return false;
        } else if (!(('0' <= x && x <= '9') || ('a' <= x && x <= 'f') || ('A' <= x && x <= 'F'))) return false;
    }
    return true;
}
// Each mapping remains valid until UnmapViewOfFile even when the producer exits.
// D72 publishes through InterlockedExchange64. The reader only performs aligned
// volatile loads bracketed by fences (a locked RMW is illegal on a read-only view).
inline void barrier() noexcept { std::atomic_thread_fence(std::memory_order_acquire); }
inline const void* view(const wchar_t* name, size_t bytes) noexcept {
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!h) return nullptr;
    const void* p = MapViewOfFile(h, FILE_MAP_READ, 0, 0, bytes);
    CloseHandle(h);
    return p;
}
}

class Reader {
public:
    Reader() noexcept = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader() { close(); }
    void close() noexcept {
        if (ring_) UnmapViewOfFile(ring_);
        if (control_) UnmapViewOfFile(control_);
        ring_ = control_ = nullptr;
        src_ = {};
        cur_ = {};
        first_ = firstStamp_ = stamp_ = frequency_ = nextClock_ = 0;
        nextOffset_ = starts_ = stops_ = discontinuity_ = 0;
        width_ = flags_ = 0;
        firstPrefetch_ = false;
        firstFrames_=0;
    }
    uint32_t firstFrames() const noexcept { return firstFrames_; }
    int64_t first() const noexcept { return first_; } // meaningful only for serial > armed
    int64_t firstStamp() const noexcept { return firstStamp_; }
    bool firstPrefetch() const noexcept { return firstPrefetch_; } // flag of the same initial block
    bool arm(const Source& s) noexcept {
        close();
        if (!detail::validId(s.uid) || s.host != GetCurrentProcessId() || !s.owner || !s.generation ||
            (s.label & 1u) || !std::isfinite(s.rate) || s.rate < 1 || s.armed == UINT64_MAX) return false;
        LARGE_INTEGER f{};
        if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return false;
        frequency_ = f.QuadPart;
        src_ = s;
        wchar_t uid[39]{}, base[80]{}, name[96]{};
        for (size_t i = 0; i < 38; ++i) uid[i] = static_cast<wchar_t>(s.uid[i]);
        if (swprintf_s(base, L"Local\\CubaseListen-%ls", uid) < 0 ||
            swprintf_s(name, L"%ls-%u", base, static_cast<unsigned>(s.generation)) < 0) return fail();
        control_ = detail::view(base, detail::page);
        if (!control_ || !identity()) return fail();
        ring_ = detail::view(name, detail::metadata);
        if (!ring_) return fail();
        const auto& h = header();
        if (h.version != 1 || h.alive != 1 || h.published != s.armed ||
            static_cast<double>(h.capacity) != std::ceil(32.0 * s.rate)) return fail();
        detail::barrier();
        starts_ = h.starts;
        stops_ = h.stops;
        discontinuity_ = h.discontinuity;
        if (s.armed) {
            const auto& old = block(s.armed);
            const int32_t n = old.frames;
            const uint64_t off = old.offset;
            if (old.id != s.armed || n <= 0 || static_cast<uint64_t>(n) > h.capacity ||
                off > UINT64_MAX - static_cast<uint64_t>(n)) return fail();
            nextOffset_ = off + static_cast<uint64_t>(n);
        }
        cur_.serial = s.armed;
        detail::barrier();
        // A reservation without publication at arm could belong to playback
        // already started by the operator. Don't claim that in-flight block.
        if (!live() || h.reserved != nextOffset_ || h.published != s.armed) return fail();
        return true;
    }
    bool poll(Head& out) noexcept {
        out = {};
        if (!ring_) return false;
        const auto& h = header();
        // At most one metadata ring per tick. Producers reserve a slot *before*
        // updating published, hence a complete ring of unseen blocks is ambiguous.
        const uint64_t base = cur_.serial;
        LARGE_INTEGER now{};
        for (;;) {
            const uint64_t latest = h.published;
            detail::barrier();
            if (latest < cur_.serial || latest - base >= detail::slots || latest == UINT64_MAX) return fail();
            // On a newly enabled ring setProcessing(true) may precede the first
            // audio callback. A stop, second start or later transition still fails.
            if (cur_.serial == 0 && !starts_ && !stops_ && h.starts == 1) starts_ = 1;
            if (!live()) return fail();
            while (cur_.serial < latest) {
                if (!append(cur_.serial + 1)) return fail();
            }
            if (cur_.serial != src_.armed &&
                (!QueryPerformanceCounter(&now) || now.QuadPart < stamp_)) return fail();
            detail::barrier();
            if (!live()) return fail();
            const auto published = h.published;
            if (published < latest || published - base >= detail::slots) return fail();
            if (published == latest) break;
        }
        if (cur_.serial != src_.armed) {
            cur_.age = static_cast<double>(now.QuadPart - stamp_) / static_cast<double>(frequency_);
        }
        out = cur_;
        return true;
    }
private:
    const void* control_ = nullptr;
    const void* ring_ = nullptr;
    Source src_{};
    Head cur_{};
    int64_t first_ = 0, firstStamp_ = 0, stamp_ = 0, frequency_ = 0, nextClock_ = 0;
    uint64_t nextOffset_ = 0, starts_ = 0, stops_ = 0, discontinuity_ = 0;
    uint32_t width_ = 0, flags_ = 0;
    bool firstPrefetch_ = false;
    uint32_t firstFrames_=0;

    bool fail() noexcept { close(); return false; }
    bool identity() const noexcept {
        const auto& c = *static_cast<const volatile detail::Control*>(control_);
        if (c.label != src_.label || c.request != c.ack) return false;
        detail::barrier();
        if (c.host != src_.host || c.owner != src_.owner || c.generation != src_.generation ||
            c.rate != src_.rate) return false;
        detail::barrier();
        return c.label == src_.label && c.request == c.ack && c.host == src_.host &&
               c.owner == src_.owner && c.generation == src_.generation;
    }
    const volatile detail::Header& header() const noexcept {
        return *static_cast<const volatile detail::Header*>(ring_);
    }
    const volatile detail::Block& block(uint64_t id) const noexcept {
        const auto* start = static_cast<const unsigned char*>(ring_) + detail::page;
        return reinterpret_cast<const volatile detail::Block*>(start)[(id-1) % detail::slots];
    }
    bool live() const noexcept {
        const auto& h = header();
        const uint64_t state = h.status;
        if (state > 2 || h.alive != 1 || h.version != 1 || h.discontinuity != discontinuity_ ||
            h.stops != stops_ || h.starts != starts_) return false;
        if (cur_.serial > src_.armed && (state != 1 || h.label != src_.label)) return false;
        return identity();
    }
    bool append(uint64_t id) noexcept {
        const auto& b = block(id);
        const int32_t n = b.frames, ch = b.channels;
        const uint32_t flags = b.flags, epoch = b.epoch;
        const int64_t project = b.project, continuous = b.continuous, stamp = b.stamp;
        const uint64_t offset = b.offset;
        constexpr int64_t maxSample = (std::numeric_limits<int64_t>::max)();
        constexpr uint32_t clock = 1u << 17;
        if (b.id != id || n <= 0 || static_cast<uint64_t>(n) > header().capacity ||
            (ch != 1 && ch != 2) || offset != nextOffset_ || offset > UINT64_MAX - static_cast<uint64_t>(n) ||
            project > maxSample - n || ((flags & clock) && continuous > maxSample - n) ||
            stamp < stamp_ || (flags & (2u | 4u | 8u)) != 2u) return false;
        if (cur_.serial == src_.armed) {
            first_ = project; firstStamp_ = stamp; firstFrames_ = static_cast<uint32_t>(n);
            firstPrefetch_ = (flags & 0x80000000u) != 0;
        } else if (epoch != cur_.epoch || project != cur_.end || width_ != static_cast<uint32_t>(ch) ||
                   ((flags & flags_ & clock) && continuous != nextClock_)) return false;
        nextOffset_ = offset + static_cast<uint64_t>(n);
        nextClock_ = (flags & clock) ? continuous + n : 0;
        flags_ = flags;
        width_ = static_cast<uint32_t>(ch);
        stamp_ = stamp;
        cur_.serial = id;
        cur_.end = project + n;
        cur_.epoch = epoch;
        cur_.frames = static_cast<uint32_t>(n);
        return true;
    }
};
} // namespace phrase_tap
