#pragma once
// Build 51 uses native ticks for efficient MIDI Part reads and edits.
//   read_midi_parts:<...>        ONE walk per Part, every event kind, stored native ticks read from the pinned layout
//   edit_midi_part_events:<...>  any number of mixed rows on one Part -> ONE host edit, ONE History entry, ONE after-read
//   undo_midi_part_events / retain_midi_part_events
// Per event the walk makes 2 host calls (iterator end + next). Fields are memory reads behind the read-stretch cache:
//   start  = main+0x58  (getter 0x1baea10 `movsd xmm0,[rcx+58h]; ret`, slot 27 of every Note/CC/family main vtable)
//   length = main+0xb8  (getter 0x1bb29d0 `movsd xmm0,[rcx+0B8h]; ret`, slot 29 of the Note main vtable)
//   expression contents = main+0x90 (note-expression census pin)
// Seconds are derived from the Part context's origin and the verified tempo map; a witness compares them bit-exactly
// with the host's own getters on the first and last event of every walk.
#include "midi-tick-core.hpp"
namespace midi_part_tick {
using namespace midi_tick;
struct ClassPin { size_t main, iter, typed; uint8_t kind; };
static const ClassPin kClasses[] = {{0x5f3b8f8, 0x5f3bcc8, 0x5f3bdd0, Note}, {0x5f3d078, 0x5f3d448, 0x5f3d550, CC}, {0x5f3bf38, 0x5f3c308, 0x5f3c410, PolyPressure},
                                    {0x5f3cab8, 0x5f3ce88, 0x5f3cf90, Program}, {0x5f3c4f8, 0x5f3c8c8, 0x5f3c9d0, Pressure}, {0x5f3d638, 0x5f3da08, 0x5f3db10, PitchBend}};
constexpr size_t kSysexMain = 0x5f3dbf8, kSysexIter = 0x5f3dfc8;
// Build 53: object extents from the registered creators in Cubase 15.0.6 (static): Note `mov ecx,0x108`; CC, Poly
// Pressure, Aftertouch, Program, Pitch Bend, SysEx `mov ecx,0xa8`. Reads stay inside the object.
constexpr size_t kEventHeadBytes = 0x70, kNoteBlockBytes = 0xf0, kNoteObjectBytes = 0x108, kSmallEventObjectBytes = 0xa8;
static_assert(kEventHeadBytes <= kSmallEventObjectBytes && kNoteBlockBytes <= kNoteObjectBytes, "decode windows must stay inside the objects");
static bool codeIs(const unsigned char* h, size_t rva, const unsigned char* b, size_t n) { return readableNative(h + rva, n) && ! compat_pins::compare(h + rva, b, n); }
// Getter bytes and vtable slots, once per read stretch (NativePinMemo).
static bool layoutPins(const unsigned char* h) {
  static NativePinMemo memo;
  return memo.get(h, [&] {
    static constexpr const auto& start = ::compat_pins::tokens.k202; static constexpr const auto& length = ::compat_pins::tokens.k203;
    if (!codeIs(h, 0x1baea10, start, sizeof start) || !codeIs(h, 0x1bb29d0, length, sizeof length)) return false;
    for (const auto& c : kClasses) {
      void *s = nullptr, *l = nullptr; if (!nativePointerAt((void*)(h + c.main), 27 * 8, &s) || s != h + 0x1baea10) return false;
      if (c.kind == Note && (!nativePointerAt((void*)(h + c.main), 29 * 8, &l) || l != h + 0x1bb29d0)) return false;
    }
    // Build 52: SysEx main vtable 0x5f3dbf8 slot 27 is the same stored-start getter 0x1baea10 (movsd xmm0,[rcx+58h]) --
    // checked statically against the Cubase 15 exe and here at run time; its payload comes from the pinned SysEx reader.
    { void* s = nullptr; if (!nativePointerAt((void*)(h + kSysexMain), 27 * 8, &s) || s != h + 0x1baea10) return false; }
    // Build 52 (round 17 note): PPQ 480 pinned at run time, not only at compile time -- the host's signature mapper
    // loads 0x780 (= 4 * 480) at three sites (`mov eax,0x780`; same sites as tempo_map.inc).
    static constexpr const auto& ppq = ::compat_pins::tokens.k393;
    static_assert(position_wire::kWholeNote == 0x780, "PPQ pin and position_wire disagree");
    if (!codeIs(h, 0x31cf7a3, ppq, sizeof ppq) || !codeIs(h, 0x31cfdad, ppq, sizeof ppq) || !codeIs(h, 0x31cfdef, ppq, sizeof ppq)) return false;
    // R86 (build 52): mute flag = main+0x30 bit 1. Getter 0x31a5c10 `mov eax,[rcx+30h]; shr eax,1; and al,1; ret` is slot
    // 43 (+0x158) of every pinned main vtable; the Note main reaches it through `jmp 0x31a5c10` at 0x1ba91e0.
    static constexpr const auto& mute = ::compat_pins::tokens.k384; static constexpr const auto& noteJmp = ::compat_pins::tokens.k394;
    if (!codeIs(h, 0x31a5c10, mute, sizeof mute) || !codeIs(h, 0x1ba91e0, noteJmp, sizeof noteJmp)) return false;
    for (const auto& c : kClasses) { void* m = nullptr; if (!nativePointerAt((void*)(h + c.main), 0x158, &m) || m != h + (c.kind == Note ? 0x1ba91e0 : 0x31a5c10)) return false; }
    { void* m = nullptr; if (!nativePointerAt((void*)(h + kSysexMain), 0x158, &m) || m != h + 0x31a5c10) return false; }
    return midiNoteRawLayout(h) && midiControllerRawLayout(h) && midiEventChannelBinary(h);
  });
}
struct Source {
  BridgeUnknown* it = nullptr; const unsigned char* h = nullptr; size_t hint = 256; const char* error = nullptr; MidiEventChannelReadProfile profile;
  bool end() { using End = bool (*)(void*); return slot<End>(it, 4)(it); }
  void* next() { using Next = BridgeUnknown* (*)(void*); return slot<Next>(it, 3)(it); }
  size_t sizeHint() const { return hint; }
  bool decode(void* child, Row& r) {
    auto& c = calls(); uintptr_t a = (uintptr_t)child; if (a < 0x20 || a > UINTPTR_MAX - 0x100) { error = "event_pointer_out_of_range"; return false; }
    // Build 53 (live d52: event_block_unreadable on a Part with 2,000 notes + 2,000 CC; detached CC readback failed): the
    // CC / family / SysEx objects are 0xa8 bytes (their registered creators allocate 0xa8; Note 0x108), so a 0xf0 window
    // read past the object and failed when it ended at the edge of committed memory. Read the common head (vtables,
    // +0x30 flags, +0x58 start, +0x60 channel, +0x62/+0x68 payload: 0x70 bytes, inside every class) first and the Note
    // tail (+0x70 release byte, +0x90 expression, +0xb8 length, +0xe8 release) only for Notes.
    auto main = (unsigned char*)(a - 0x20); ++c.memoryReads; if (!readableNative(main, kEventHeadBytes)) { error = "event_block_unreadable"; return false; }
    void *mv = nullptr, *iv = nullptr, *tv = nullptr; memcpy(&mv, main, 8); memcpy(&iv, main + 0x20, 8); memcpy(&tv, main + 0x40, 8);
    const ClassPin* cls = nullptr; for (const auto& k : kClasses) if (mv == h + k.main && iv == h + k.iter && tv == h + k.typed) { cls = &k; break; }
    if (!cls && mv == h + kSysexMain && iv == h + kSysexIter) {   // build 52: SysEx rows (stored start + byte count)
      r.kind = SysEx; memcpy(&r.local, main + 0x58, 8); if (!std::isfinite(r.local)) { error = "stored_tick_not_finite"; return false; }
      { uint32_t fl = 0; memcpy(&fl, main + 0x30, 4); r.muted = ((fl >> 1) & 1) != 0; }
      auto s = sysexNativeCapture(a, h); ++c.memoryReads; if (!s.available) { error = s.error ? s.error : "sysex_payload_unreadable"; return false; }
      r.word = (uint16_t)(s.bytes.size() > 0xffff ? 0xffff : s.bytes.size()); r.norm = 0; r.channel = -1; return true;
    }
    if (!cls) { r.kind = Other; error = "event_class_without_pinned_tick_layout"; return false; }
    r.kind = cls->kind; memcpy(&r.local, main + 0x58, 8); if (!std::isfinite(r.local)) { error = "stored_tick_not_finite"; return false; }
    { uint32_t fl = 0; memcpy(&fl, main + 0x30, 4); r.muted = ((fl >> 1) & 1) != 0; }   // R86
    if (r.kind == Note) {
      if (!readableNative(main, kNoteBlockBytes)) { error = "note_block_unreadable"; return false; }
      memcpy(&r.length, main + 0xb8, 8); r.hasLength = true; if (!std::isfinite(r.length)) { error = "stored_length_not_finite"; return false; }
      int pitch = 0, vel = 0; double norm = 0; if (!midiNoteRawFields(child, h, true, &pitch, &vel, &norm)) { error = "note_fields_unreadable"; return false; }
      r.word = (uint16_t)pitch; r.norm = norm; uintptr_t ex = 0; memcpy(&ex, main + 0x90, 8); r.expression = ex != 0;
      unsigned char rb = 0; memcpy(&rb, main + 0x70, 1); r.releaseByte = rb;
    } else if (r.kind == CC) {
      int num = 0, val = 0; double norm = 0; if (!midiControllerRawFields(child, h, true, &num, &val, &norm)) { error = "cc_fields_unreadable"; return false; }
      r.word = (uint16_t)num; r.norm = norm;
    } else {
      MidiFamilyReadFields fam; if (!midiFamilyReadCandidate(child, h, fam)) { error = fam.error ? fam.error : "family_fields_unreadable"; return false; }
      r.word = fam.typedWord; r.norm = fam.typedNormalized; r.channel = (int8_t)fam.channel; return true;
    }
    MidiEventChannelFields ch; if (!midiEventChannelFieldsQualified(child, h, ch, profile)) { error = "channel_fields_unreadable"; return false; }
    r.channel = (int8_t)ch.channel; if (r.kind == Note) r.release = ch.releaseNormalized; return true;
  }
};
// Part context timeline: origin (native ticks) and the context's tempo map, read once per Part.
struct PartTime { bool ok = false; double origin = 0; uintptr_t map = 0; const char* error = "not_read"; };
static PartTime partTime(BridgeUnknown* partContext, const unsigned char* h) {
  PartTime p; auto probe = probeMidiTimeContext(partContext, h);
  if (probe.error || !probe.time_snapshot.legacy.available || !probe.time_snapshot.origin.observed) { p.error = probe.error ? probe.error : "part_context_time_snapshot_unavailable"; return p; }
  p.origin = probe.time_snapshot.origin.coordinate; p.map = (uintptr_t)probe.time_snapshot.legacy.descriptor58.payload8;
  if (!std::isfinite(p.origin) || !p.map) { p.error = "part_origin_or_map_unreadable"; return p; }
  p.ok = true; p.error = nullptr; return p;
}
static double mapSeconds(const unsigned char* h, uintptr_t map, double absTick) { ++calls().tempo; return nativeTimeVerifiedCalls((uintptr_t)h).toScalar((void*)map, absTick); }
static double mapTick(const unsigned char* h, uintptr_t map, double seconds) { ++calls().tempo; return nativeTimeVerifiedCalls((uintptr_t)h).fromScalar((void*)map, seconds); }
// Witness: host getPosition/getDuration on one event vs stored ticks through the map, bit-exact.
static bool witness(BridgeUnknown* partContext, const unsigned char* h, const PartTime& t, const Row& r) {
  using Get = double (*)(void*, void*); BridgeUnknown* g = nullptr; auto& c = calls(); ++c.query;
  if (((BridgeUnknown*)r.id)->query(genericEventID, (void**)&g) != OK || !g) { if (g) g->release(); return false; }
  auto image = midiCensusImage(); bool ok = midiCensusCallable(image, g, 20, nullptr) && midiCensusCallable(image, g, 22, nullptr);
  if (ok) {
    c.getter += 2; const double s = slot<Get>(g, 20)(g, partContext), d = slot<Get>(g, 22)(g, partContext);
    const double fs = mapSeconds(h, t.map, t.origin + r.local);
    ok = bitsEq(s, fs) && (!r.hasLength || bitsEq(d, mapSeconds(h, t.map, t.origin + r.local + r.length) - fs));
  }
  g->release(); return ok;
}
struct Read { Frame frame; PartTime time; bool witnessed = false; const char* error = nullptr; };
// ONE walk. The caller holds the resolved Part (find) for the whole request.
// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool readPartUnguarded(const MidiCensusFind& find, const unsigned char* h, Read& out, midi_tick::EditRowIndex* ordinal);
static bool readPart(const MidiCensusFind& find, const unsigned char* h, Read& out, midi_tick::EditRowIndex* ordinal=nullptr){bool r=false;auto body=[&]{r=readPartUnguarded(find,h,out,ordinal);};if(!nativeGuardedWindow(body,"readPart")){out.error="host_fault_during_cached_read_window_nothing_submitted";return false;}return r;}
static bool readPartUnguarded(const MidiCensusFind& find, const unsigned char* h, Read& out, midi_tick::EditRowIndex* ordinal) {
  NativeRegionCacheScope regions;
  out = Read{}; using Iterator = BridgeUnknown* (*)(void*);
  if (!find.event || !find.partContext) { out.error = "part_not_resolved"; return false; }
  if (!layoutPins(h) || !nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)h)) { out.error = "unsupported_event_tick_layout_binary"; return false; }
  out.time = partTime(find.partContext, h); if (!out.time.ok) { out.error = out.time.error; return false; }
  Source src; src.h = h; src.hint = 256; ++calls().iterator; src.it = slot<Iterator>(find.event, 28)(find.event); if (!src.it) { out.error = "part_iterator_unavailable"; return false; }
  bool ok = walk(src, out.frame, ordinal); src.it->release();
  if (!ok) { out.error = src.error ? src.error : out.frame.error; return false; }
  if (!src.profile.revalidate()) { out.error = "MIDI_channel_binary_changed_during_read"; return false; }
  out.frame.part = (uintptr_t)find.event; out.frame.origin = out.time.origin;
  // Witness: the first Note (start AND end, so a non-identity local transform cannot pass), plus the first and last
  // Note/CC rows. An empty Part, or one without any witnessable row at a nonzero position, is not witnessed.
  out.witnessed = out.frame.rows.empty();
  const Row* firstNote = nullptr; for (const auto& r : out.frame.rows) if (r.kind == Note && r.length > 0) { firstNote = &r; break; }
  if (!out.frame.rows.empty()) {
    bool pass = true, strong = firstNote != nullptr;
    if (firstNote) pass = witness(find.partContext, h, out.time, *firstNote);
    // Build 53 (live d52: tick_mapping_witness_failed on a Part holding only Program / Pressure / Pitch Bend / Poly
    // events): the first and last rows witness whatever pinned kind they are -- family and SysEx starts come from the
    // same generic start getter (slot 20) the legacy family insert reads back; only Notes carry a length to compare.
    for (const Row* r : {&out.frame.rows.front(), &out.frame.rows.back()}) if (pass && r->kind != Other) { pass = witness(find.partContext, h, out.time, *r); if (r->local != 0) strong = true; }
    out.witnessed = pass && strong;
  }
  return true;
}
}  // namespace midi_part_tick
// ---- build 51 hooks used by the legacy reader (midi_notes_read.inc) ----
static bool midiNoteNativeLayout(const unsigned char* h) {
  static NativePinMemo memo;
  return memo.get(h, [&] {
    static constexpr const auto& start = ::compat_pins::tokens.k202; static constexpr const auto& length = ::compat_pins::tokens.k203;
    void *s = nullptr, *l = nullptr;
    return midi_part_tick::codeIs(h, 0x1baea10, start, sizeof start) && midi_part_tick::codeIs(h, 0x1bb29d0, length, sizeof length) &&
           nativePointerAt((void*)(h + 0x5f3b8f8), 27 * 8, &s) && s == h + 0x1baea10 && nativePointerAt((void*)(h + 0x5f3b8f8), 29 * 8, &l) && l == h + 0x1bb29d0;
  });
}
#include "track-time-base.inc"   // build 55 (Round 22 item 2): track time base of a Part
static bool midiNoteFastTimeBegin(BridgeUnknown* partContext, const unsigned char* h, double& origin, uintptr_t& map) {
  if (!midiNoteNativeLayout(h) || !nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)h)) return false;
  auto t = midi_part_tick::partTime(partContext, h); if (!t.ok) return false; origin = t.origin; map = t.map; return true;
}
static double midiNoteFastSeconds(const unsigned char* h, uintptr_t map, double absoluteTick) { return midi_part_tick::mapSeconds(h, map, absoluteTick); }
namespace midi_part_tick {
static bool resolvePart(BridgeUnknown* project, uintptr_t partId, const std::vector<int>& path, MidiCensusFind& find) {
  ++calls().resolve; MidiNoteReadArgument o; o.partId = partId; o.hasPartId = partId != 0;
  if (!path.empty()) { if (path.size() > (size_t)midiPartResolveMaxDepth) return false; o.hasPartPath = true; o.partPathLength = (int)path.size(); for (size_t i = 0; i < path.size(); ++i) o.partPath[i] = path[i]; }
  return midiNoteTimeResolve(project, o, find);
}
static void emitCalls(FILE* f, const Calls& c) {
  fprintf(f, "\"host_calls\":{\"whole_part_walks\":%lld,\"iterator\":%lld,\"query\":%lld,\"getter\":%lld,\"tempo_map\":%lld,\"stage\":%lld,\"part_resolutions\":%lld,\"total\":%lld}",
          c.walks, c.iterator, c.query, c.getter, c.tempo, c.stage, c.resolve, c.hostCalls());
}
// ---------------- read_midi_parts ----------------
// read_midi_parts:parts=<hex>[,<hex>...][:from=<pos>][:to=<pos>][:kinds=note,cc,program,pressure,pitch_bend,poly_pressure]
//                 [:cc=<n>[,<n>...]][:pitch=<lo>-<hi>][:seconds=0]
struct ReadRequest { std::vector<uintptr_t> parts; position_wire::Pos from, to; Filter filter; bool seconds = true, cohort = false;   /* 52.1 item 7: the shared-copy track-tree walk runs only when asked (cohort=1) */ const char* error = nullptr; };
// Sections split on ':' except the unit colon of a value (`=t:`, `=b:`, `=s:`).
static std::vector<std::string_view> sections(std::string_view w) {
  std::vector<std::string_view> o; size_t b = 0;
  for (size_t i = 0; i <= w.size(); ++i) {
    if (i < w.size() && w[i] != ':') continue;
    if (i < w.size() && i >= 2 && w[i - 2] == '=' && (w[i - 1] == 't' || w[i - 1] == 'b' || w[i - 1] == 's')) continue;
    o.push_back(w.substr(b, i - b)); b = i + 1;
  }
  return o;
}
static bool parseRead(std::string_view w, ReadRequest& r) {
  auto no = [&](const char* e) { r.error = e; return false; };
  for (auto sec : sections(w)) {
    auto eq = sec.find('='); if (sec.empty() || eq == std::string_view::npos) return no("section_without_value");
    auto k = sec.substr(0, eq), v = sec.substr(eq + 1);
    if (k == "parts" || k == "part_id") { for (auto x : split(v, ',')) { uintptr_t id = 0; if (!parseHex(x, id)) return no("invalid_part_id"); r.parts.push_back(id); } }
    else if (k == "kinds") { for (auto x : split(v, ',')) { int kd = kindFromName(x); if (!kd || kd > PolyPressure) return no("unknown_kind"); r.filter.kinds |= 1u << kd; } }
    else if (k == "cc") { for (auto x : split(v, ',')) { int n = 0; if (!parseSmall(x, 0, 127, n)) return no("invalid_cc_number"); r.filter.controllers.push_back(n); } }
    else if (k == "pitch") { auto d = v.find('-'); if (d == std::string_view::npos || !parseSmall(v.substr(0, d), 0, 127, r.filter.pitchLo) || !parseSmall(v.substr(d + 1), 0, 127, r.filter.pitchHi) || r.filter.pitchLo > r.filter.pitchHi) return no("invalid_pitch_range"); r.filter.hasPitch = true; }
    else if (k == "seconds") { if (v != "0" && v != "1") return no("seconds_0_or_1"); r.seconds = v == "1"; }
    else if (k == "cohort") { if (v != "0" && v != "1") return no("cohort_0_or_1"); r.cohort = v == "1"; }
    else if (k == "from" || k == "to") { position_wire::Pos& p = k == "from" ? r.from : r.to; if (!position_wire::parse(v, p)) return no("invalid_range_position"); }
    else return no("unknown_section");
  }
  if (r.parts.empty()) return no("parts_required");
  return true;
}
// ---- build 52 (d50 item 5): Part bounds and the shared-copy (linked) cohort, read beside the events -----------------
// Bounds: the MIDI Part primary's stored start (+0x48) and length (+0x50) behind the pinned getters (vt 0x5f3f960 slot 27
// = 0x31baa00, slot 29 = 0x31baa20; the same pins as part-start-operation). Backing: the formal Part data token
// (primary +0x58 behind getter 0x1bc0400 / leaf `mov rax,[rcx+58h]; ret` at 0x31baef0, as project_part_repeat::census).
// Parts with the same token are Shared Copies of one another (Cubase: editing one edits all); the cohort is found with
// ONE track-tree walk per request and NO event snapshots, only with cohort=1 (52.1: default 0, plain reads pay no walk).
struct PartFacts { bool boundsRead = false, dataRead = false; double start = 0, length = 0; uintptr_t data = 0; };
static PartFacts partFacts(uintptr_t part, const unsigned char* h) {
  PartFacts x; if (part < 0x20) return x; const uintptr_t primary = part - 0x20, b = (uintptr_t)h; uintptr_t pvt = 0, g27 = 0, g29 = 0, gvt = 0, method = 0;
  if (!nativeWindowContextRead(primary, &pvt, 8) || pvt != b + 0x5f3f960) return x;
  if (nativeWindowContextRead(pvt + 27 * 8, &g27, 8) && g27 == b + 0x31baa00 && nativeWindowContextRead(pvt + 29 * 8, &g29, 8) && g29 == b + 0x31baa20 &&
      nativeWindowContextRead(primary + 0x48, &x.start, 8) && nativeWindowContextRead(primary + 0x50, &x.length, 8) && std::isfinite(x.start) && std::isfinite(x.length)) x.boundsRead = true;
  static constexpr const auto& leaf = ::compat_pins::tokens.k253; unsigned char bytes[5]{};
  if (nativeWindowContextRead(part, &gvt, 8) && gvt == b + 0x5f3fd10 && nativeWindowContextRead(pvt + 0x230, &method, 8) && method == b + 0x1bc0400 &&
      nativeWindowContextRead(b + 0x31baef0, bytes, 5) && ! compat_pins::compare(bytes, leaf, 5) && nativeWindowContextRead(primary + 0x58, &x.data, 8) && x.data) x.dataRead = true;
  return x;
}
struct CohortScan { bool complete = false; const char* error = nullptr; std::vector<std::pair<uintptr_t, uintptr_t>> parts; };   // (part id, data token)
static CohortScan scanCohorts(BridgeUnknown* project, const unsigned char* h) {
  CohortScan s; auto tree = project_track_tree::capture(project); if (!tree.complete) { s.error = tree.error ? tree.error : "complete_native_Part_tree_unavailable"; return s; }
  for (const auto& node : tree.nodes) { if (!midiPartConcreteRole((BridgeUnknown*)node.id, h)) continue; auto x = partFacts(node.id, h); if (!x.dataRead) { s.error = "formal_Part_data_getter_profile_or_data_unreadable"; return s; } s.parts.emplace_back(node.id, x.data); }
  s.complete = true; return s;
}
static void inspectReadParts(FILE* f, const char* arg) {
  calls().reset(); ReadRequest req;
  if (!parseRead(arg ? arg : "", req)) { fputs("\"ok\":false,\"error\":", f); jsonString(f, req.error ? req.error : "invalid_request"); fputs(",\"grammar\":\"read_midi_parts:parts=<hex>[,<hex>]:from=t:<tick>|b:<bar.beat.tick>|<seconds>:to=...:kinds=note,cc,program,pressure,pitch_bend,poly_pressure:cc=1,7:pitch=36-60:seconds=0|1:cohort=0|1\",\"project_touched\":false}", f); return; }
  auto h = (const unsigned char*)GetModuleHandleW(nullptr); BridgeUnknown* project = currentProjectOwned(); if (!project) { controlError(f, "no_current_project"); return; }
  auto timeline = positionTimelineRead(); const position_wire::Meter* meter = timeline.meterOk ? &timeline.meter : nullptr;
  const char* why = nullptr; double fromTick = 0, toTick = 0;
  if (req.from.unit != position_wire::Unit::None) { if (!positionToTick(timeline, req.from, fromTick, &why)) { project->release(); controlError(f, why); return; } req.filter.hasFrom = true; req.filter.from = fromTick; }
  if (req.to.unit != position_wire::Unit::None) { if (!positionToTick(timeline, req.to, toTick, &why)) { project->release(); controlError(f, why); return; } req.filter.hasTo = true; req.filter.to = toTick; }
  fprintf(f, "\"ok\":true,\"read_only\":true,\"ppq\":%lld,\"time_signature_list_read\":%s,\"columns\":[\"event_id\",\"kind\",\"channel\",\"data1\",\"data2_normalized\",\"tick\",\"length_tick\",\"bbt\",\"seconds\",\"length_seconds\",\"release_byte\",\"note_expression\",\"muted\"],\"parts\":[",
          position_wire::kPPQ, meter ? "true" : "false");
  bool first = true; std::vector<Read> reads; reads.resize(req.parts.size());
  CohortScan cohort; if (req.cohort) cohort = scanCohorts(project, h);
  for (size_t i = 0; i < req.parts.size(); ++i) {
    MidiCensusFind find; Read& rd = reads[i]; if (!first) fputc(',', f); first = false;
    fprintf(f, "{\"part_id\":\"%llx\",", (unsigned long long)req.parts[i]);
    if (!resolvePart(project, req.parts[i], {}, find) || !readPart(find, h, rd)) { fputs("\"ok\":false,\"error\":", f); jsonString(f, rd.error ? rd.error : find.targetError ? find.targetError : "part_resolution_failed"); fputc('}', f); releaseMidiCensusFind(find); continue; }
    const bool secondsFromMap = req.seconds && rd.witnessed;
    fputs("\"ok\":true,\"time_base\":", f); track_time_base::emit(f, track_time_base::ofContext(find.parentContext)); fputc(',', f);   // build 55
    position_wire::emit(f, "origin", rd.time.origin, meter, secondsFromMap ? mapSeconds(h, rd.time.map, rd.time.origin) : 0, secondsFromMap);
    { const auto x = partFacts(req.parts[i], h); fputs(",\"bounds\":", f);
      if (x.boundsRead) { fputc('{', f); position_wire::emit(f, "start", x.start, meter, secondsFromMap ? mapSeconds(h, rd.time.map, x.start) : 0, secondsFromMap); fputc(',', f);
        position_wire::emit(f, "end", x.start + x.length, meter, secondsFromMap ? mapSeconds(h, rd.time.map, x.start + x.length) : 0, secondsFromMap); fputc(',', f);
        position_wire::emitLength(f, "length", x.length, secondsFromMap ? mapSeconds(h, rd.time.map, x.start + x.length) - mapSeconds(h, rd.time.map, x.start) : 0, secondsFromMap);
        fprintf(f, ",\"start_equals_origin\":%s,\"source\":\"stored_Part_primary_start_length_pinned_getters\"}", x.start == rd.time.origin ? "true" : "false"); }
      else fputs("null", f);
      fputs(",\"shared_copy\":", f);
      if (!req.cohort) fputs("{\"scanned\":false,\"enable\":\"cohort=1\"}", f);
      else if (!x.dataRead) fputs("{\"scanned\":false,\"error\":\"formal_Part_data_getter_profile_or_data_unreadable\"}", f);
      else if (!cohort.complete) { fputs("{\"scanned\":false,\"error\":", f); jsonString(f, cohort.error ? cohort.error : "cohort_scan_failed"); fputc('}', f); }
      else { size_t n = 0; fprintf(f, "{\"scanned\":true,\"data_token\":\"%llx\",\"cohort_part_ids\":[", (unsigned long long)x.data);
        for (auto& c : cohort.parts) if (c.second == x.data) fprintf(f, "%s\"%llx\"", n++ ? "," : "", (unsigned long long)c.first);
        fprintf(f, "],\"cohort_size\":%zu,\"is_shared\":%s,\"semantics\":\"same_formal_Part_data_token = Shared Copies (one event list; an edit in one Part is an edit in all)\"}", n, n > 1 ? "true" : "false"); } }
    size_t returned = 0; fputs(",\"rows\":[", f);
    for (const auto& r : rd.frame.rows) {
      if (!req.filter.accept(r, rd.time.origin)) continue; if (returned++) fputc(',', f);
      const double abs = rd.time.origin + r.local; auto bbt = meter ? position_wire::tickToBarsBeats(*meter, abs) : position_wire::Bbt{};
      fprintf(f, "[\"%llx\",\"%s\",%d,%u,%.17g,", (unsigned long long)r.id, kindName(r.kind), (int)r.channel, (unsigned)r.word, r.norm);
      if (position_wire::integralTick(abs)) fprintf(f, "%lld,", (long long)abs); else fprintf(f, "%.17g,", abs);
      if (r.hasLength) { if (position_wire::integralTick(r.length)) fprintf(f, "%lld,", (long long)r.length); else fprintf(f, "%.17g,", r.length); } else fputs("null,", f);
      if (bbt.ok) { if (position_wire::integralTick(bbt.sub)) fprintf(f, "\"%lld.%lld.%lld\",", bbt.bar, bbt.beat, (long long)bbt.sub); else fprintf(f, "\"%lld.%lld.%.6f\",", bbt.bar, bbt.beat, bbt.sub); } else fputs("null,", f);
      if (secondsFromMap) { const double s = mapSeconds(h, rd.time.map, abs); fprintf(f, "%.17g,", s); if (r.hasLength) fprintf(f, "%.17g,", mapSeconds(h, rd.time.map, abs + r.length) - s); else fputs("null,", f); } else fputs("null,null,", f);
      if (r.kind == Note) fprintf(f, "%d,%s,", r.releaseByte, r.expression ? "true" : "false"); else fputs("null,null,", f);
      fputs(r.muted ? "true]" : "false]", f);
    }
    fprintf(f, "],\"event_count\":%zu,\"returned\":%zu,\"note_expression_notes\":%d,\"time_source\":\"stored_native_ticks\",\"seconds_source\":\"%s\"}", rd.frame.rows.size(), returned, rd.frame.expressionNotes,
            !req.seconds ? "omitted" : rd.witnessed ? "tempo_map_witnessed_against_host_getters" : "omitted_witness_mismatch");
    releaseMidiCensusFind(find);
  }
  fputs("],", f); emitCalls(f, calls()); fputs(",\"note_expression_summary\":\"per_note_has_expression_flag; points via inspect_note_expression_census\",\"project_touched\":false}", f); project->release();
}
}  // namespace midi_part_tick
// Build 55: declared in position-wire-native.inc for the reply tick read-back -- the time base of a MIDI Part by id.
static bool positionPartTimeBase(uintptr_t partId, int& type, const char** why) {
    type = -1; BridgeUnknown* project = liveBroker ? currentProjectOwned() : nullptr; if (!project) { *why = "project_unavailable"; return false; }
    MidiCensusFind find; bool ok = false;
    if (!midi_part_tick::resolvePart(project, partId, {}, find)) *why = find.targetError ? find.targetError : "part_not_resolved";
    else { const auto r = track_time_base::ofContext(find.parentContext); if (r.ok) { type = r.type; ok = true; } else *why = r.error; }
    releaseMidiCensusFind(find); project->release(); return ok;
}
