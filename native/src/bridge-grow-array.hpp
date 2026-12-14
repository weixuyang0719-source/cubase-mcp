#pragma once
// Build 45 (owner rule "the bridge's limits must not exceed Cubase's own"): the MIDI snapshots used to be fixed
// arrays of 512 rows that lived inside structs on the stack, so a Part with more than 512 events (one dense CC lane)
// refused every MIDI edit. GrowArray keeps the array syntax those 24 files use (a[i], a[n++]) but stores the rows
// on the heap and grows on demand. The only bound left is the named memory-safety ceiling in
// bridge-collection-ceiling.hpp (kMidiEventsPerPart).
//
// Backed by std::deque on purpose: growing at the end never invalidates REFERENCES to rows already stored, so a
// `Row& r=a[i]` taken before another a[j] grows the array stays valid (std::vector would reallocate under it).
// Reading past what was stored through a const object returns a default row, exactly what the old zero/default
// initialised array returned. Growth that cannot be allocated throws std::bad_alloc before anything was written
// to the host; every caller of these snapshots captures before it stages, so an allocation failure is a refusal,
// never a partial write.
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <cstddef>
#include <cstdint>
#include <new>
#include "bridge-collection-ceiling.hpp"
// Build 46a (L7): content generation. Process-unique and bumped by every non-const access (and by copies), so a
// GrowIdIndex built at generation g is exact while generation()==g. UI-thread use only, like the snapshots.
inline unsigned long long growNextGeneration() { static unsigned long long g = 0; return ++g; }
template<class T> struct GrowArray {
    std::deque<T> v;
    unsigned long long gen = growNextGeneration();
    GrowArray() = default;
    GrowArray(const GrowArray& o) : v(o.v), gen(growNextGeneration()) {}
    GrowArray(GrowArray&& o) noexcept : v(std::move(o.v)), gen(growNextGeneration()) { o.gen = growNextGeneration(); }
    GrowArray& operator=(const GrowArray& o) { if (this != &o) v = o.v; gen = growNextGeneration(); return *this; }
    GrowArray& operator=(GrowArray&& o) noexcept { if (this != &o) { v = std::move(o.v); o.gen = growNextGeneration(); } gen = growNextGeneration(); return *this; }
    unsigned long long generation() const { return gen; }
    T& operator[](size_t i) { gen = growNextGeneration(); if (i >= v.size()) v.resize(i + 1); return v[i]; }
    const T& operator[](size_t i) const { if (i < v.size()) return v[i]; static const T zero{}; return zero; }
    // Ensure rows [0,n) exist, then hand out an iterator to the first one (for std::sort / std::copy ranges).
    typename std::deque<T>::iterator upto(size_t n) { gen = growNextGeneration(); if (v.size() < n) v.resize(n); return v.begin(); }
    size_t stored() const { return v.size(); }
    // R63 (build 48): a row written through a reference taken before an index build must call touch() (new generation).
    void touch() { gen = growNextGeneration(); }
    void clear() { gen = growNextGeneration(); v.clear(); }
    typename std::deque<T>::iterator begin() { gen = growNextGeneration(); return v.begin(); }
    typename std::deque<T>::iterator end() { gen = growNextGeneration(); return v.end(); }
    typename std::deque<T>::const_iterator begin() const { return v.begin(); }
    typename std::deque<T>::const_iterator end() const { return v.end(); }
};
// Build 45: request items (note batch, inserts...) are passed on as `const T* items, int count` to stagers that need
// CONTIGUOUS storage, so they use GrowVec (std::vector). Its operator[] is a template so `items[i]` picks it (exact
// match) over the pointer conversion; the conversion hands out data() for the existing pointer parameters. Code that
// keeps a reference across a growth must not exist: every writer fills index `count` only after reading [0,count).
#include <vector>
template<class T> struct GrowVec {
    std::vector<T> v;
    template<class I> T& operator[](I i) { const size_t k = size_t(i); if (k >= v.size()) v.resize(k + 1); return v[k]; }
    template<class I> const T& operator[](I i) const { const size_t k = size_t(i); if (k < v.size()) return v[k]; static const T zero{}; return zero; }
    operator T*() { return v.empty() ? nullptr : v.data(); }
    operator const T*() const { return v.empty() ? nullptr : v.data(); }
    void resize(size_t n) { v.resize(n); }
    void clear() { v.clear(); }
    size_t stored() const { return v.size(); }
    T* upto(size_t n) { if (v.size() < n) v.resize(n); return v.data(); }
    typename std::vector<T>::iterator begin() { return v.begin(); }
    typename std::vector<T>::iterator end() { return v.end(); }
    typename std::vector<T>::const_iterator begin() const { return v.begin(); }
    typename std::vector<T>::const_iterator end() const { return v.end(); }
};
// Element-wise compare of the first n rows (replaces memcmp on the old fixed arrays; T must be trivially comparable
// by bytes, as the old memcmp assumed). A row that was never stored compares as a default row.
#include <cstring>
template<class T> static bool growBytesEqual(const GrowArray<T>& a, const GrowArray<T>& b, size_t n) {
    for (size_t i = 0; i < n; ++i) if ( compat_pins::compare(&a[i], &b[i], sizeof(T))) return false;
    return true;
}
// "Does this storage hold rows [0,n)?" for the fixed (C array), heap (GrowArray) and dynamic (std::vector) frames.
#include <vector>
template<class T> static bool growHolds(const GrowArray<T>& a, size_t n) { return n <= a.stored(); }
template<class T, class A> static bool growHolds(const std::vector<T, A>& a, size_t n) { return n <= a.size(); }
template<class T, size_t N> static bool growHolds(const T (&)[N], size_t n) { return n <= N; }
// Identity lookup cache for "find the row whose event id is X" (was a linear scan per lookup: O(n^2) for a
// before/after compare of a large Part, which on the UI thread is the cost that matters). Safe by construction:
// a hit is re-verified against the row itself. Build 46a (L7): when the caller passes the rows' generation and the
// index was built at that generation for the same count, a MISS is trusted (O(1)); otherwise a miss falls back to
// the exact old linear scan (first match) and the cache is rebuilt.
// R55/R63: build 47 removed the trusted miss; build 48 restores it under the generation + touch() contract (see find). The map keeps the FIRST row of a duplicated id,
// as the linear scan does. Copies start with an empty cache.
struct GrowIdIndex {
    mutable std::unordered_map<uintptr_t, int> map;
    mutable int built = -1;
    static constexpr unsigned long long kNoGeneration = ~0ULL;
    mutable unsigned long long builtGeneration = kNoGeneration;
    GrowIdIndex() = default;
    GrowIdIndex(const GrowIdIndex&) {}
    GrowIdIndex& operator=(const GrowIdIndex&) { map.clear(); built = -1; builtGeneration = kNoGeneration; return *this; }
    template<class IdAt> void rebuild(int count, IdAt idAt, unsigned long long generation = kNoGeneration) const {
        try { map.clear(); map.reserve(size_t(count)); for (int i = 0; i < count; ++i) map.emplace(idAt(i), i); built = count; builtGeneration = generation; }
        catch (...) { map.clear(); built = -1; builtGeneration = kNoGeneration; }
    }
    // R63 (build 48): the index is AUTHORITATIVE again, with no linear fallback on a miss (build 47 made every miss an
    // O(n) scan: a requested-but-absent id inside a loop was O(n^2) on the UI thread). The contract that makes a trusted
    // miss exact is the generation API: every non-const access of the GrowArray bumps its generation, and a row changed
    // through a reference taken BEFORE an index build must be followed by rows.touch() (R55). Inside the bridge no such
    // write exists (rows are filled index-by-index before any lookup; the source gate in fortyeighth_midi_perf_test
    // checks that no MIDI file writes rows after a lookup without touch()). A hit is still verified against the row;
    // a stale hit (contract broken) rebuilds once and answers from the rebuilt map. Without a generation (legacy call
    // form) there is no cache: the exact first-match scan.
    template<class IdAt> int find(uintptr_t id, int count, IdAt idAt, unsigned long long generation = kNoGeneration) const {
        if (generation == kNoGeneration) { for (int i = 0; i < count; ++i) if (idAt(i) == id) return i; return -1; }
        if (built != count || builtGeneration != generation) rebuild(count, idAt, generation);
        if (built != count) { for (int i = 0; i < count; ++i) if (idAt(i) == id) return i; return -1; }   // allocation failed: exact scan
        auto it = map.find(id);
        if (it == map.end()) return -1;                                   // authoritative miss, O(1)
        if (it->second < count && idAt(it->second) == id) return it->second;
        rebuild(count, idAt, generation);                                 // stale hit: rebuild once
        it = map.find(id);
        return it != map.end() && it->second < count && idAt(it->second) == id ? it->second : -1;
    }
};
