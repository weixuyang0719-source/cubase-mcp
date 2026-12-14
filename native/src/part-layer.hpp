#pragma once
// Build 50: MIDI Part layers (event priority) -- pure computation plus a pinned reader. No host call.
//
// Static (Cubase 15 exe, read-only): a MIDI Part's primary (generic - 0x20, vtable MMidiPartEvent 0x5f3f960) keeps its
// event priority at +0x70: vtable slot 0x188 = 0x1bbfe30 `mov eax,[rcx+70h]; ret` ([instruction signature]), slot 0x190 = 0x1bbfe40
// `mov [rcx+70h],edx; ret` ([instruction signature]). Edit > Move to Front / Move to Back builds the same MPriorityCommand for a
// Part as for an Audio event (higher priority = front). Per the Cubase manual, overlapping MIDI Parts on one track ALL
// play (audible:"all"); for Audio events only the front one plays (audible:"front_only").
//
// The layer of a row among the rows of its own track (same parent path): overlap = start < other.end && other.start
// < end; rank = overlapping rows with a higher priority; front = rank 0 and no overlapping row with an equal
// priority; front_at_own_start = no row starting at or before this start, still sounding there, with priority >= this
// one; track_top / track_bottom = strictly highest / lowest priority of the track. The same definition as the Audio
// layer (audio-event-geometry-frame.inc).
//
// R74 shape: rows are bucketed once by track, each bucket sorted by start; per row the candidates are the rows whose
// start lies in [start - longest, end) plus the few rows longer than 8x the bucket median (kept apart), and every
// candidate goes through the exact tests above. compute() and computeScan() (the O(n^2) reference) give the same answer.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
namespace part_layer {
constexpr size_t kPartPrimaryVt = 0x5f3f960, kPriorityGetSlot = 0x188, kPrioritySetSlot = 0x190;
constexpr size_t kPriorityGetter = 0x1bbfe30, kPrioritySetter = 0x1bbfe40, kPriorityOffset = 0x70;
static constexpr const auto& kGetterBytes = ::compat_pins::tokens.k858;
static constexpr const auto& kSetterBytes = ::compat_pins::tokens.k859;
// Pinned read: the primary's vtable is MMidiPartEvent, its slots 0x188/0x190 are the two leaf accessors with exactly
// these bytes, and only then is [primary+0x70] read. `read(address, out, n)` is the bridge's guarded reader.
template <class Read>
static bool readPriority(Read read, uintptr_t generic, uintptr_t image, int& out) {
    if (generic < 0x20 || !image) return false;
    const uintptr_t primary = generic - 0x20;
    uintptr_t vt = 0, get = 0, set = 0;
    unsigned char g[4]{}, s[4]{};
    if (!read(primary, &vt, 8) || vt != image + kPartPrimaryVt) return false;
    if (!read(vt + kPriorityGetSlot, &get, 8) || get != image + kPriorityGetter) return false;
    if (!read(vt + kPrioritySetSlot, &set, 8) || set != image + kPrioritySetter) return false;
    if (!read(get, g, 4) ||  compat_pins::compare(g, kGetterBytes, 4) || !read(set, s, 4) ||  compat_pins::compare(s, kSetterBytes, 4)) return false;
    int v = 0;
    if (!read(primary + kPriorityOffset, &v, 4)) return false;
    out = v;
    return true;
}
// R73 (build 50): the event containers the priority allocators 0x318d700 (MaxPrio+1) / 0x318d850 (MinPrio-1) and
// MPriorityCommand::execute (owner->vt[0xf8] re-sort, vt[0x50]) may be called on. Static, Cubase 15 exe: slot 6 (0x30)
// of each vtable returns its class name. MAudioPart 0x5fa2058 (Audio events) and MPartNode 0x61d82b0 (Parts on a
// track), each with the MDataNode-family slots 0x50 = 0x318d370, 0xf8 = 0x318cb10, 0x100 = 0x318d0d0,
// 0x108 = 0x318d0e0. Any other owner is refused before any host call (event_priority_container_unrecognized).
// Build 52 (live d50: a Part on a plain instrument track is owned by MListNode, vt 0x61d79a0, class name via slot 6
// 0x31ba620): checked statically in the Cubase 15 exe -- the same MDataNode-family slots 0x50/0xf8/0x100/0x108 as the
// two classes above, so the same allocators and execute path apply. The family-slot pin still runs at run time.
// Build 52 (d50 item 4, lanes): MLaneNode vt 0x61d71e0 -- found by a static scan of every .rdata vtable carrying the four
// family slots, named through slot 6 (MArticulationProvider ... MVirtualGroup; 22 classes). A folder track owns TRACKS,
// not Parts: a Part inside a folder is owned by its own track's MListNode / MPartNode (inferred; live check 9).
constexpr size_t kContainerVts[] = {0x5fa2058, 0x61d82b0, 0x61d79a0, 0x61d71e0};
constexpr size_t kFamilySlots[][2] = {{0x50, 0x318d370}, {0xf8, 0x318cb10}, {0x100, 0x318d0d0}, {0x108, 0x318d0e0}};
template <class Read>
static bool containerFamily(Read read, uintptr_t image, uintptr_t vt) {
    for (auto& s : kFamilySlots) { uintptr_t f = 0; if (!read(vt + s[0], &f, 8) || f != image + s[1]) return false; }
    return true;
}
template <class Read>
static bool knownContainer(Read read, uintptr_t image, uintptr_t vt) {
    bool listed = false; for (auto v : kContainerVts) listed |= vt == image + v;
    return listed && containerFamily(read, image, vt);
}
// Class name through slot 6 (`lea rax,[rip+s]; ret`): reporting only, empty when the shape is absent.
template <class Read>
static void containerClass(Read read, uintptr_t image, uintptr_t vt, char* out, size_t n) {
    out[0] = 0; uintptr_t fn = 0; unsigned char code[8]{};
    if (n < 2 || !read(vt + 0x30, &fn, 8) || fn < image || fn - image > 0x6000000 || !read(fn, code, 8) ||
        code[0] != 0x48 || code[1] != 0x8d || code[2] != 0x05 || code[7] != 0xc3) return;
    int32_t d = 0; memcpy(&d, code + 3, 4); const uintptr_t s = fn + 7 + (intptr_t)d; char buf[48]{};
    if (!read(s, buf, sizeof(buf) - 1)) return;
    size_t i = 0; for (; i < n - 1 && buf[i]; ++i) { if (buf[i] < 32 || buf[i] > 126) { out[0] = 0; return; } out[i] = buf[i]; }
    out[i] = 0;
}
// The host command a Part layer request queues: the whole-function pins shared with the Audio layer
// (audio-event-native-plan.inc layer_native::profile; the test compares both copies with the exe), MPriorityCommand vt
// 0x61d2a40 slot 0xc8 = execute 0x3173580, MEditContext vt 0x61d4d78 slot 0xd0 = 0x1b72c50 (owner getter).
struct Pin { size_t rva; const char* hex; };
static const Pin kCommandPins[] = {
        {0x3173460, ::compat_pins::tokens.k1398},
        {0x318d700, ::compat_pins::tokens.k1399},
        {0x318d850, ::compat_pins::tokens.k1400},
        {0x3173580, ::compat_pins::tokens.k1401},
        {0x1b72c50, ::compat_pins::tokens.k1404},
};
template <class Read>
static bool bytesAt(Read read, uintptr_t image, size_t rva, const char* hex) {
    const size_t n = compat_pins::length(hex); unsigned char buf[256]{};
    if (n == 0 || n > sizeof(buf) || !read(image + rva, buf, n)) return false;
    auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    if (!n || compat_pins::compare(buf, hex, n)) return false;
    return true;
}
template <class Read>
static bool slotIs(Read read, uintptr_t image, size_t vt, size_t off, size_t fn) { uintptr_t s = 0; return read(image + vt + off, &s, 8) && s == image + fn; }
template <class Read>
static bool commandProfile(Read read, uintptr_t image) {
    for (auto& p : kCommandPins) if (!bytesAt(read, image, p.rva, p.hex)) return false;
    return slotIs(read, image, 0x61d2a40, 0xc8, 0x3173580) && slotIs(read, image, 0x61d4d78, 0xd0, 0x1b72c50) &&
           slotIs(read, image, kPartPrimaryVt, kPriorityGetSlot, kPriorityGetter) && slotIs(read, image, kPartPrimaryVt, kPrioritySetSlot, kPrioritySetter) &&
           bytesAt(read, image, kPriorityGetter, ::compat_pins::tokens.k1774) && bytesAt(read, image, kPrioritySetter, ::compat_pins::tokens.k1477);
}
struct Row { uintptr_t id = 0; std::string track; double start = 0, end = 0; int priority = 0; bool known = false; };
struct Layer {
    bool known = false; int priority = 0;
    unsigned overlapping = 0, rank = 0, equalPriority = 0, sameStart = 0;
    bool front = false, frontAtStart = false, trackTop = false, trackBottom = false;
    bool operator==(const Layer& o) const {
        return known == o.known && priority == o.priority && overlapping == o.overlapping && rank == o.rank &&
               equalPriority == o.equalPriority && sameStart == o.sameStart && front == o.front &&
               frontAtStart == o.frontAtStart && trackTop == o.trackTop && trackBottom == o.trackBottom;
    }
};
// R76 (build 51): receipts and Undo compare the ORDER among overlapping Parts, not the raw priority value (Cubase may
// renumber priorities on Undo while keeping the stacking). Raw values are reported separately.
static bool sameOrder(const Layer& a, const Layer& b) {
    return a.known == b.known && a.overlapping == b.overlapping && a.rank == b.rank && a.equalPriority == b.equalPriority &&
           a.sameStart == b.sameStart && a.front == b.front && a.frontAtStart == b.frontAtStart;
}
// Track key of a Part path ("2.0" -> "2"; "3.1.4" -> "3.1").
static std::string trackOf(const std::string& path) { auto dot = path.rfind('.'); return dot == std::string::npos ? std::string() : path.substr(0, dot); }
static std::string trackOf(const int* path, int depth) { std::string s; for (int j = 0; j + 1 < depth; ++j) { if (j) s += '.'; s += std::to_string(path[j]); } return s; }
template <class V> static std::string trackOfVec(const V& path) { std::string s; for (size_t j = 0; j + 1 < path.size(); ++j) { if (j) s += '.'; s += std::to_string(path[j]); } return s; }
static void test(const Row& a, const Row& o, Layer& L, bool& covered) {
    if (!(o.start < a.end && a.start < o.end)) return;
    ++L.overlapping; if (o.priority > L.priority) ++L.rank; if (o.priority == L.priority) ++L.equalPriority;
    if (std::fabs(o.start - a.start) <= 1e-9) ++L.sameStart;
    if (o.start <= a.start && a.start < o.end && o.priority >= L.priority) covered = true;
}
// Reference definition: every row against every row of its track.
static std::vector<Layer> computeScan(const std::vector<Row>& rows) {
    std::vector<Layer> out(rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& a = rows[i]; if (!a.known) continue; auto& L = out[i];
        L.known = true; L.priority = a.priority; L.trackTop = L.trackBottom = true; bool covered = false;
        for (size_t k = 0; k < rows.size(); ++k) {
            const auto& o = rows[k]; if (k == i || !o.known || o.track != a.track) continue;
            if (o.priority >= L.priority) L.trackTop = false; if (o.priority <= L.priority) L.trackBottom = false;
            test(a, o, L, covered);
        }
        L.front = L.rank == 0 && L.equalPriority == 0; L.frontAtStart = !covered;
    }
    return out;
}
static std::vector<Layer> compute(const std::vector<Row>& rows) {
    std::vector<Layer> out(rows.size());
    std::map<std::string, std::vector<size_t>> buckets;
    for (size_t i = 0; i < rows.size(); ++i) if (rows[i].known) buckets[rows[i].track].push_back(i);
    for (auto& kv : buckets) {
        auto& v = kv.second;
        int mx = INT_MIN, mx2 = INT_MIN, mn = INT_MAX, mn2 = INT_MAX; unsigned mxN = 0, mnN = 0;
        std::vector<double> len(v.size());
        for (size_t k = 0; k < v.size(); ++k) {
            const auto& o = rows[v[k]]; const double d = o.end - o.start; len[k] = std::isfinite(d) && d > 0 ? d : 0; const int p = o.priority;
            if (p > mx) { mx2 = mx; mx = p; mxN = 1; } else if (p == mx) ++mxN; else if (p > mx2) mx2 = p;
            if (p < mn) { mn2 = mn; mn = p; mnN = 1; } else if (p == mn) ++mnN; else if (p < mn2) mn2 = p;
        }
        std::vector<double> sorted(len); std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
        const double cut = sorted[sorted.size() / 2] * 8;
        std::vector<size_t> byStart, longRows; double window = 0;
        for (size_t k = 0; k < v.size(); ++k) {
            const auto& o = rows[v[k]];
            if (!std::isfinite(o.start) || !std::isfinite(o.end) || len[k] > cut) longRows.push_back(v[k]);
            else { byStart.push_back(v[k]); if (len[k] > window) window = len[k]; }
        }
        std::sort(byStart.begin(), byStart.end(), [&](size_t x, size_t y) { return rows[x].start < rows[y].start; });
        for (size_t i : v) {
            const auto& a = rows[i]; auto& L = out[i]; L.known = true; L.priority = a.priority; bool covered = false;
            const int maxO = a.priority == mx && mxN == 1 ? mx2 : mx, minO = a.priority == mn && mnN == 1 ? mn2 : mn;
            L.trackTop = v.size() < 2 || maxO < a.priority; L.trackBottom = v.size() < 2 || minO > a.priority;
            auto one = [&](size_t k) { if (k != i) test(a, rows[k], L, covered); };
            if (std::isfinite(a.start) && std::isfinite(a.end)) {
                const double lo = a.start - window - (std::fabs(a.start) + window) * 1e-12 - 1e-12;
                auto it = std::lower_bound(byStart.begin(), byStart.end(), lo, [&](size_t k, double x) { return rows[k].start < x; });
                for (; it != byStart.end() && rows[*it].start < a.end; ++it) one(*it);
            } else for (size_t k : byStart) one(k);
            for (size_t k : longRows) one(k);
            L.front = L.rank == 0 && L.equalPriority == 0; L.frontAtStart = !covered;
        }
    }
    return out;
}
template <class F>
static void emit(F* f, const Layer& L, bool includeAudible = true) {
    if (!L.known) { fputs("{\"priority\":null,\"known\":false}", f); return; }
    fprintf(f, "{\"priority\":%d,\"known\":true,\"host_concept\":\"event_priority_Move_to_Front_Back\",\"payload_offset\":\"0x70\",\"higher_is_front\":true,", L.priority);
    if (includeAudible) fputs("\"audible\":\"all\",\"audible_source\":\"Cubase manual: overlapping MIDI Parts on one track all play\",", f);
    fprintf(f, "\"overlapping_parts_same_track\":%u,\"rank_among_overlapping\":%u,\"equal_priority_overlaps\":%u,\"same_start_parts\":%u,\"front_among_overlapping\":%s,\"front_at_own_start\":%s,\"track_top\":%s,\"track_bottom\":%s}",
            L.overlapping, L.rank, L.equalPriority, L.sameStart, L.front ? "true" : "false", L.frontAtStart ? "true" : "false",
            L.trackTop ? "true" : "false", L.trackBottom ? "true" : "false");
}
}  // namespace part_layer
