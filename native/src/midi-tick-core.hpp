#pragma once
// Build 51: MIDI Part rows in the TICK domain (stored native ticks, read directly from the pinned event layout), one-pass
// before/after comparison, the mixed-edit request, and the host-call-count model. No host calls in this header: the
// native side drives `walk` with a source policy, so the offline test drives the SAME loop with a fake Part.
#include "position-wire-core.hpp"
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <memory>
namespace midi_tick {
enum Kind : uint8_t { None = 0, Note = 1, CC = 2, Program = 3, Pressure = 4, PitchBend = 5, PolyPressure = 6, SysEx = 7, Other = 8 };
static const char* kindName(int k) { static const char* n[] = {"none", "note", "cc", "program", "pressure", "pitch_bend", "poly_pressure", "sysex", "other"}; return k >= 0 && k <= 8 ? n[k] : "other"; }
static int kindFromName(std::string_view s) { for (int k = 1; k <= 8; ++k) if (s == kindName(k)) return k; if (s == "pb") return PitchBend; if (s == "ctrl" || s == "controller") return CC; return 0; }
// One stored event. local = stored native start (ticks, relative to the Part's context origin); length = stored native
// length (Notes only). Seconds are derived (tempo map) and never take part in an equality.
struct Row {
  uintptr_t id = 0; uint8_t kind = None; int8_t channel = -1; uint16_t word = 0; double norm = 0;
  double release = 0; int releaseByte = -1; double local = 0, length = 0; bool hasLength = false; bool expression = false;
  bool muted = false;   // R86 (build 52): main+0x30 bit 1 (pinned getter 0x31a5c10 `mov eax,[rcx+30h]; shr eax,1; and al,1`)
};
static bool bitsEq(double a, double b) { return  compat_pins::compare(&a, &b, sizeof a) == 0; }
static bool sameRow(const Row& a, const Row& b) {
  return a.id == b.id && a.kind == b.kind && a.channel == b.channel && a.word == b.word && bitsEq(a.norm, b.norm) && bitsEq(a.release, b.release) &&
         a.releaseByte == b.releaseByte && bitsEq(a.local, b.local) && bitsEq(a.length, b.length) && a.hasLength == b.hasLength && a.expression == b.expression && a.muted == b.muted;
}
// Host-call counters: what the offline model asserts (host time cannot be measured offline).
struct Calls { long long walks = 0, iterator = 0, query = 0, getter = 0, tempo = 0, stage = 0, resolve = 0, memoryReads = 0;
  void reset() { *this = Calls{}; } long long hostCalls() const { return iterator + query + getter + tempo + stage + resolve; } };
static Calls& calls() { static Calls c; return c; }
struct Frame { uintptr_t part = 0; double origin = 0; bool complete = false; const char* error = nullptr; std::vector<Row> rows; int expressionNotes = 0; };
// One walk. Src: bool end(); void* next(); bool decode(void*, Row&). Each end()/next() is ONE host call.
// D145. The before walk already proves ID uniqueness. Keep those ordinals
// for this request only, never across a new host read or a subsequent edit.
using EditRowIndex = std::unordered_map<uintptr_t,size_t>;
template <class Src> static bool walk(Src& src, Frame& f, EditRowIndex* rowOf=nullptr) {
  auto& c = calls(); ++c.walks; f.rows.clear(); f.complete = false; f.expressionNotes = 0;
  std::unordered_set<uintptr_t> seen;
  if (rowOf) { rowOf->clear(); rowOf->reserve(src.sizeHint()); } else seen.reserve(src.sizeHint());
  try { f.rows.reserve(src.sizeHint()); } catch (...) { f.error = "tick_frame_allocation_failed"; return false; }
  for (;;) {
    ++c.iterator; if (src.end()) break;
    ++c.iterator; void* child = src.next(); if (!child) { f.error = "iterator_returned_null_before_end"; return false; }
    Row r; r.id = (uintptr_t)child;
    if (!src.decode(child, r)) { f.error = src.error ? src.error : "event_layout_unreadable"; return false; }
    if (!(rowOf ? rowOf->emplace(r.id, f.rows.size()).second : seen.insert(r.id).second)) { f.error = "duplicate_event_identity"; return false; }
    if (r.expression) ++f.expressionNotes;
    f.rows.push_back(r);
  }
  f.complete = true; f.error = nullptr; return true;
}
// ---- read filters ----
struct Filter {
  bool hasFrom = false, hasTo = false; double from = 0, to = 0;   // absolute ticks, [from, to)
  unsigned kinds = 0;                                             // bit per Kind; 0 = all
  std::vector<int> controllers;                                    // CC numbers (only for kind cc); empty = all
  int pitchLo = 0, pitchHi = 127; bool hasPitch = false;
  bool accept(const Row& r, double origin) const {
    double abs = origin + r.local; { const double n = std::nearbyint(abs); if (std::fabs(abs - n) <= 1e-6) abs = n; }   // R83: [from,to) on the tick it reads as
    if (hasFrom && abs < from) return false; if (hasTo && abs >= to) return false;
    if (kinds && !(kinds & (1u << r.kind))) return false;
    if (r.kind == CC && !controllers.empty() && std::find(controllers.begin(), controllers.end(), (int)r.word) == controllers.end()) return false;
    if (hasPitch && (r.kind == Note || r.kind == PolyPressure) && ((int)r.word < pitchLo || (int)r.word > pitchHi)) return false;
    if (hasPitch && r.kind != Note && r.kind != PolyPressure && kinds == 0) return false;   // pitch filter alone = notes
    return true;
  }
};
// ---- mixed edit request ----
enum class Op : uint8_t { InsertNote, InsertCC, Delete, Move, Length, Velocity, Value, Number, Channel, Release, InsertFamily };
// build 53: InsertFamily carries `kind` (Program / Pressure / PitchBend / PolyPressure); a = value (Program number,
// pressure 0..127, bend 0..16383) or, for Poly Pressure, the key with b = pressure.
struct Edit { Op op; uintptr_t id = 0; position_wire::Pos pos, len; int a = 0, b = 0, ch = -1, rel = -1; uint8_t kind = None; };
static bool isInsert(Op op) { return op == Op::InsertNote || op == Op::InsertCC || op == Op::InsertFamily; }
// build 53 (live d52: a pure value edit on a family-only Part was refused by the tick-mapping witness): only rows that
// place an event in time (insert, move, length) need the Part's tick->seconds mapping proven; value / number / channel /
// velocity / release / delete rows are compared in the stored payload and never converted.
template <class E> static bool needsTimeMapping(const std::vector<E>& edits) { for (const auto& e : edits) if (isInsert(e.op) || e.op == Op::Move || e.op == Op::Length) return true; return false; }
struct Request { uintptr_t partId = 0; std::vector<int> partPath; std::vector<Edit> edits; const char* error = nullptr; };
static bool parseHex(std::string_view s, uintptr_t& v) { if (s.empty() || s.size() > 16) return false; v = 0; for (char c : s) { int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; if (h < 0) return false; v = (v << 4) | (uintptr_t)h; } return v != 0; }
static bool parseSmall(std::string_view s, int lo, int hi, int& v) { long long x = 0; if (!position_wire::parseInt(s, x) || x < lo || x > hi) return false; v = (int)x; return true; }
static std::vector<std::string_view> split(std::string_view s, char c) { std::vector<std::string_view> o; size_t b = 0; for (size_t i = 0; i <= s.size(); ++i) if (i == s.size() || s[i] == c) { o.push_back(s.substr(b, i - b)); b = i + 1; } return o; }
// part_id=<hex>:rows=<row>|<row>...  rows:
//   ins,note,<start>,<length>,<pitch>,<velocity>[,<channel>[,<release>]]   ins,cc,<start>,<controller>,<value>[,<channel>]
//   del,<id>  move,<id>,<start>  len,<id>,<length>  vel,<id>,<v>  val,<id>,<v>  num,<id>,<pitch|controller|poly key>  ch,<id>,<0..15>  rel,<id>,<v>
//   build 52: val = CC value, Program number, Channel Pressure, Poly Pressure (0..127) or Pitch Bend (0..16383, 8192 = centre)
// Positions/lengths use the shared convention (t:480, b:2.1.0, 480t, s:0.5, plain = seconds).
static bool parseRequest(std::string_view wire, Request& r) {
  auto no = [&](const char* e) { r.error = e; return false; };
  r = Request{};
  const size_t at = wire.find(":rows="); if (at == std::string_view::npos) return no("rows_section_required");
  for (auto sec : split(wire.substr(0, at), ':')) {
    if (sec.substr(0, 8) == "part_id=") { if (!parseHex(sec.substr(8), r.partId)) return no("invalid_part_id"); }
    else if (sec.substr(0, 10) == "part_path=") { for (auto p : split(sec.substr(10), '.')) { int v = 0; if (!parseSmall(p, 0, 1 << 24, v)) return no("invalid_part_path"); r.partPath.push_back(v); } }
    else return no("unknown_section");
  }
  if (!r.partId) return no("part_id_required");
  auto rows = split(wire.substr(at + 6), '|'); if (rows.empty() || (rows.size() == 1 && rows[0].empty())) return no("at_least_one_row_required");
  r.edits.reserve(rows.size());
  std::unordered_map<uintptr_t, unsigned> perId; perId.reserve(rows.size());
  for (auto row : rows) {
    auto c = split(row, ','); Edit e{};
    if (c.empty()) return no("empty_row");
    if (c[0] == "ins") {
      if (c.size() < 2) return no("insert_kind_required");
      if (c[1] == "note") {
        if (c.size() < 6 || c.size() > 8) return no("insert_note_row_shape");
        e.op = Op::InsertNote;
        if (!position_wire::parse(c[2], e.pos) || !position_wire::parse(c[3], e.len) || e.len.unit == position_wire::Unit::BarsBeats) return no("insert_note_time_invalid");
        if (!parseSmall(c[4], 0, 127, e.a) || !parseSmall(c[5], 1, 127, e.b)) return no("insert_note_pitch_velocity_invalid");
        if (c.size() > 6 && !parseSmall(c[6], 0, 15, e.ch)) return no("insert_channel_invalid");
        if (c.size() > 7 && !parseSmall(c[7], 0, 127, e.rel)) return no("insert_release_invalid");
      } else if (c[1] == "cc") {
        if (c.size() < 5 || c.size() > 6) return no("insert_cc_row_shape");
        e.op = Op::InsertCC;
        if (!position_wire::parse(c[2], e.pos)) return no("insert_cc_time_invalid");
        if (!parseSmall(c[3], 0, 127, e.a) || !parseSmall(c[4], 0, 127, e.b)) return no("insert_cc_number_value_invalid");
        if (c.size() > 5 && !parseSmall(c[5], 0, 15, e.ch)) return no("insert_channel_invalid");
      } else if (c[1] == "program" || c[1] == "pressure" || c[1] == "pitch_bend" || c[1] == "poly_pressure") {
        // build 53: ins,program,<start>,<0..127>[,ch]  ins,pressure,<start>,<0..127>[,ch]  ins,pitch_bend,<start>,<0..16383>[,ch]
        //           ins,poly_pressure,<start>,<key 0..127>,<pressure 0..127>[,ch]
        const bool poly = c[1] == "poly_pressure"; const size_t base = poly ? 5 : 4;
        if (c.size() < base || c.size() > base + 1) return no("insert_family_row_shape");
        e.op = Op::InsertFamily; e.kind = (uint8_t)(c[1] == "program" ? Program : c[1] == "pressure" ? Pressure : c[1] == "pitch_bend" ? PitchBend : PolyPressure);
        if (!position_wire::parse(c[2], e.pos)) return no("insert_family_time_invalid");
        if (!parseSmall(c[3], 0, e.kind == PitchBend ? 16383 : 127, e.a)) return no("insert_family_value_invalid");
        if (poly && !parseSmall(c[4], 0, 127, e.b)) return no("insert_poly_pressure_value_invalid");
        if (c.size() > base && !parseSmall(c[base], 0, 15, e.ch)) return no("insert_channel_invalid");
      } else return no("insert_kind_note_cc_program_pressure_pitch_bend_or_poly_pressure");
      r.edits.push_back(e); continue;
    }
    if (c.size() < 2 || !parseHex(c[1], e.id)) return no("row_event_id_invalid");
    unsigned bit = 0;
    if (c[0] == "del") { if (c.size() != 2) return no("delete_row_shape"); e.op = Op::Delete; bit = 1; }
    else {
      if (c.size() != 3) return no("edit_row_shape");
      if (c[0] == "move") { e.op = Op::Move; bit = 2; if (!position_wire::parse(c[2], e.pos)) return no("move_position_invalid"); }
      else if (c[0] == "len") { e.op = Op::Length; bit = 4; if (!position_wire::parse(c[2], e.len) || e.len.unit == position_wire::Unit::BarsBeats) return no("length_invalid"); }
      else if (c[0] == "vel") { e.op = Op::Velocity; bit = 8; if (!parseSmall(c[2], 1, 127, e.a)) return no("velocity_invalid"); }
      else if (c[0] == "val") { e.op = Op::Value; bit = 16; if (!parseSmall(c[2], 0, 16383, e.a)) return no("value_invalid"); }   // build 52: 0..127, pitch bend 0..16383 (kind-checked in expect)
      else if (c[0] == "num") { e.op = Op::Number; bit = 32; if (!parseSmall(c[2], 0, 127, e.a)) return no("number_invalid"); }
      else if (c[0] == "ch") { e.op = Op::Channel; bit = 64; if (!parseSmall(c[2], 0, 15, e.ch)) return no("channel_invalid"); }
      else if (c[0] == "rel") { e.op = Op::Release; bit = 128; if (!parseSmall(c[2], 0, 127, e.rel)) return no("release_invalid"); }
      else return no("unknown_row_operation");
    }
    unsigned& m = perId[e.id];
    if (m & bit) return no("same_field_twice_for_one_event");
    if ((m && bit == 1) || (m & 1)) return no("delete_combined_with_another_row_for_the_same_event");
    m |= bit; r.edits.push_back(e);
  }
  return true;
}
static double encode7(int v) { return v <= 64 ? v * (1.0 / 128.0) : (v - 64) * (1.0 / 126.0) + .5; }
static double encode14(int v) { return v <= 8192 ? v * (1.0 / 16384.0) : (v - 8192) * (1.0 / 16382.0) + 0.5; }   // = midiPitchBend14Normalized
// Expected after-state, built from the before frame and RESOLVED edits (positions already in native ticks).
struct Resolved { Op op; uintptr_t id = 0; double local = 0, length = 0; int a = 0, b = 0, ch = -1, rel = -1; uint8_t kind = None; };
struct Expected { std::unordered_map<uintptr_t, Row> existing; std::unordered_set<uintptr_t> deleted, touched; std::vector<Row> inserted; const char* error = nullptr; };
static bool expect(const Frame& before, const std::vector<Resolved>& edits, Expected& x) {
  auto no = [&](const char* e) { x.error = e; return false; };
  x = Expected{}; x.existing.reserve(before.rows.size());
  for (const auto& r : before.rows) x.existing.emplace(r.id, r);
  for (const auto& e : edits) {
    if (e.op == Op::InsertNote || e.op == Op::InsertCC) {
      Row n; n.kind = e.op == Op::InsertNote ? Note : CC; n.local = e.local; n.word = (uint16_t)e.a; n.norm = encode7(e.b); n.channel = (int8_t)(e.ch < 0 ? 0 : e.ch);
      if (n.kind == Note) { n.length = e.length; n.hasLength = true; n.releaseByte = e.rel < 0 ? 64 : e.rel; n.release = encode7(n.releaseByte); }
      x.inserted.push_back(n); continue;
    }
    if (e.op == Op::InsertFamily) {   // build 53: the native stage replaces this with the decoded detached event
      Row n; n.kind = e.kind; n.local = e.local; n.channel = (int8_t)(e.ch < 0 ? 0 : e.ch);
      if (e.kind == Program) n.word = (uint16_t)e.a; else if (e.kind == PitchBend) n.norm = encode14(e.a);
      else if (e.kind == Pressure) n.norm = encode7(e.a); else if (e.kind == PolyPressure) { n.word = (uint16_t)e.a; n.norm = encode7(e.b); }
      else return no("insert_family_kind_invalid");
      x.inserted.push_back(n); continue;
    }
    auto it = x.existing.find(e.id); if (it == x.existing.end()) return no("row_event_not_in_fresh_part");
    Row& r = it->second; x.touched.insert(e.id);   // R86: rows without a requested change are compared bit-exactly
    switch (e.op) {
      case Op::Delete: x.deleted.insert(e.id); x.existing.erase(it); break;
      case Op::Move: if (r.kind == Other) return no("move_supports_stored_note_cc_family_sysex"); r.local = e.local; break;   // build 52: family + SysEx moves
      case Op::Length: if (r.kind != Note) return no("length_requires_note"); r.length = e.length; break;
      case Op::Velocity: if (r.kind != Note) return no("velocity_requires_note"); r.norm = encode7(e.a); break;
      case Op::Value:   // build 52 (d50 item 5): family values
        if (r.kind == PitchBend) { r.norm = encode14(e.a); break; }
        if (e.a > 127) return no("value_0_to_127_for_this_kind");
        if (r.kind == CC || r.kind == Pressure || r.kind == PolyPressure) { r.norm = encode7(e.a); break; }
        if (r.kind == Program) { r.word = (uint16_t)e.a; break; }
        return no("value_requires_cc_program_pressure_poly_or_pitch_bend");
      case Op::Number: if (r.kind != Note && r.kind != CC && r.kind != PolyPressure) return no("number_requires_note_cc_or_poly_pressure"); r.word = (uint16_t)e.a; break;
      case Op::Channel: if (r.kind == SysEx || r.kind == Other) return no("channel_requires_channel_voice_event"); r.channel = (int8_t)e.ch; break;   // build 52: family channel
      case Op::Release: if (r.kind != Note) return no("release_requires_note"); r.releaseByte = e.rel; r.release = encode7(e.rel); break;
      default: return no("unexpected_row_operation");
    }
  }
  return true;
}
// Tick comparison: stored native vs requested native. The host's seconds setter can land a few ULPs off an integral tick;
// that is reported (`stored_tick_exact:false`), never silently accepted beyond kTickNoise.
constexpr double kTickNoise = 1e-6;
static bool tickEq(double stored, double wanted) { return bitsEq(stored, wanted) || std::fabs(stored - wanted) <= kTickNoise; }
static bool rowMatches(const Row& want, const Row& got, bool* exact) {
  bool ex = bitsEq(want.local, got.local) && (!want.hasLength || bitsEq(want.length, got.length));
  bool ok = want.kind == got.kind && want.channel == got.channel && want.word == got.word && bitsEq(want.norm, got.norm) && tickEq(got.local, want.local) &&
            want.hasLength == got.hasLength && (!want.hasLength || tickEq(got.length, want.length)) && (want.kind != Note || (want.releaseByte == got.releaseByte && bitsEq(want.release, got.release))) &&
            want.muted == got.muted;
  if (exact && ok && !ex) *exact = false; return ok;
}
struct Verdict { bool ok = false; const char* error = nullptr; int changed = 0, inserted = 0, deleted = 0; bool ticksExact = true; std::vector<uintptr_t> newIds; };
// ONE pass over the after array (hash lookups), O(n + k).
// Pure inserts leave old rows bit-exact. Refer to the immutable preimage
// and its duplicate-checked ordinals rather than cloning every existing row.
// Mixed edits still compare the fully projected mutable Expected.
static Verdict verify(const Frame& after, const Expected& x, const Frame* pristine=nullptr, const EditRowIndex* ordinal=nullptr) {
  Verdict v; auto no = [&](const char* e) { v.error = e; v.ok = false; return v; };
  if (!after.complete) return no("after_frame_incomplete");
  if (pristine && (!ordinal || !pristine->complete || ordinal->size()!=pristine->rows.size() ||
      !x.existing.empty() || !x.deleted.empty() || !x.touched.empty())) return no("insert_preimage_incomplete");
  const auto retained = pristine ? pristine->rows.size() : x.existing.size();
  if (after.rows.size() != retained + x.inserted.size()) return no("event_count_differs_from_expected");
  std::vector<char> used(x.inserted.size(), 0); size_t seenExisting = 0;
  auto bucketKey = [](const Row& r) { return ((unsigned long long)r.kind << 56) ^ ((unsigned long long)r.word << 40) ^ ((unsigned long long)(uint8_t)r.channel << 32) ^ (unsigned long long)(long long)std::llround(r.local); };
  std::unordered_multimap<unsigned long long, size_t> buckets; buckets.reserve(x.inserted.size());
  for (size_t k = 0; k < x.inserted.size(); ++k) buckets.emplace(bucketKey(x.inserted[k]), k);
  for (const auto& g : after.rows) {
    if (pristine) {
      const auto k = ordinal->find(g.id);
      if (k!=ordinal->end()) {
        if (k->second>=retained || !sameRow(pristine->rows[k->second],g)) return no("untouched_event_changed");
        ++seenExisting; continue;
      }
    } else {
    auto it = x.existing.find(g.id);
    if (it != x.existing.end()) { ++seenExisting;
      if (!x.touched.count(g.id)) { if (!sameRow(it->second, g)) return no("untouched_event_changed"); continue; }   // R86: bit-exact
      if (!rowMatches(it->second, g, &v.ticksExact)) return no("event_differs_from_expected_state");
      if (g.local < 0 && it->second.local >= 0) return no("stored_tick_before_part_origin");   // R83
      continue; }
    if (x.deleted.count(g.id)) return no("deleted_event_still_present");
    }
    bool found = false;
    auto range = buckets.equal_range(bucketKey(g));
    for (auto b = range.first; b != range.second; ++b) { size_t k = b->second; if (used[k]) continue; bool ex = true; Row w = x.inserted[k]; w.id = g.id; w.expression = g.expression; if (rowMatches(w, g, &ex)) { used[k] = 1; found = true; if (!ex) v.ticksExact = false; break; } }
    if (!found) return no("unexpected_new_event");
    if (g.local < 0) return no("stored_tick_before_part_origin");   // R83: an insert never lands before the Part start
    v.newIds.push_back(g.id);
  }
  if (seenExisting != retained) return no("expected_event_missing");
  v.inserted = (int)x.inserted.size(); v.deleted = (int)x.deleted.size(); v.ok = true; return v;
}
// Equality for Undo receipts: same ids, same tick-domain fields.
static bool framesEqual(const Frame& a, const Frame& b) {
  if (!a.complete || !b.complete || a.rows.size() != b.rows.size() || !bitsEq(a.origin, b.origin)) return false;
  std::unordered_map<uintptr_t, const Row*> m; m.reserve(a.rows.size()); for (const auto& r : a.rows) m.emplace(r.id, &r);
  for (const auto& r : b.rows) { auto it = m.find(r.id); if (it == m.end() || !sameRow(*it->second, r)) return false; } return true;
}
// Undo of an insert gives back objects with NEW ids would not happen (Undo removes the inserted ones); Undo of a delete
// re-attaches the SAME objects (host keeps them in the command). Content equality ignoring ids for re-created events:
static bool framesEqualContent(const Frame& a, const Frame& b) {
  if (!a.complete || !b.complete || a.rows.size() != b.rows.size()) return false;
  auto key = [](const Row& r) { Row k = r; k.id = 0; return k; };
  std::vector<Row> x, y; x.reserve(a.rows.size()); y.reserve(b.rows.size()); for (auto& r : a.rows) x.push_back(key(r)); for (auto& r : b.rows) y.push_back(key(r));
  auto less = [](const Row& p, const Row& q) { if (p.kind != q.kind) return p.kind < q.kind; if (p.local != q.local) return p.local < q.local; if (p.word != q.word) return p.word < q.word;
    if (p.channel != q.channel) return p.channel < q.channel; if (p.norm != q.norm) return p.norm < q.norm; if (p.length != q.length) return p.length < q.length; return p.releaseByte < q.releaseByte; };
  std::sort(x.begin(), x.end(), less); std::sort(y.begin(), y.end(), less);
  for (size_t i = 0; i < x.size(); ++i) if (!sameRow(x[i], y[i])) return false; return true;
}
// Host-call budget model of edit_midi_part_events (mirrors the counters the native stage functions increment):
// 2 whole-Part walks + per row (upper bound): insert Note 6 stage calls (factory, number, value, start, length, Add; +1
// channel), insert CC 5 (+1 channel), every other row 1 (a move and a length on the same Note share one call; value,
// number and move of one CC share one call, so the native count can be lower).
struct Budget { long long walks = 2, stageCalls = 0; };
static Budget plannedBudget(const Request& r) {
  Budget b; std::unordered_set<uintptr_t> timed;
  for (const auto& e : r.edits) {
    if (e.op == Op::InsertNote) b.stageCalls += 6 + (e.ch >= 0 ? 1 : 0);
    else if (e.op == Op::InsertCC) b.stageCalls += 5 + (e.ch >= 0 ? 1 : 0);
    else if (e.op == Op::InsertFamily) b.stageCalls += 5 + (e.kind == PolyPressure ? 1 : 0);   // factory, channel, value (poly: key + value), start, Add

    else if (e.op == Op::Move || e.op == Op::Length) { if (timed.insert(e.id).second) b.stageCalls += 1; }
    else b.stageCalls += 1;
  }
  return b;
}
// R80 rule (build 51): a start-only Note move keeps its TICK length; seconds duration is not compared.
static bool movedNoteLengthKept(double beforeNativeLength, double afterNativeLength) { return bitsEq(beforeNativeLength, afterNativeLength); }
}  // namespace midi_tick
