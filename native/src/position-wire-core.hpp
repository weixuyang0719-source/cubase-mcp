#pragma once
// Build 51: ONE position convention for the whole bridge (project ticks).
// Shared parser/formatter, no host calls; the native side supplies the tempo map and the signature list.
//   tick      t:<int> | <int>t           project PPQ ticks (PPQ 480, measured: tempo_map.inc timeSigNativeUnitsPerFourQuarters)
//   bars      b:<bar>.<beat>[.<tick>]    1-based bar and beat, tick inside the beat (0-based); no ruler bar offset
//   seconds   s:<seconds> | <plain number> (plain numbers keep their old meaning: seconds)
// Sub-tick positions: Cubase stores musical positions as DOUBLE native ticks. Tick INPUT is integral; a stored value that
// is not integral is reported with "sub_tick":true and its exact double, and is never rounded in a comparison.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <climits>
#include <string>
#include <string_view>
#include <vector>
namespace position_wire {
constexpr long long kPPQ = 480;
constexpr long long kWholeNote = 4 * kPPQ;   // host idiv constant 0x780
enum class Unit { None, Tick, BarsBeats, Seconds };
struct Pos { Unit unit = Unit::None; long long tick = 0, bar = 0, beat = 0, sub = 0; double seconds = 0; };
// Time signature list as the host keeps it: bar index 0-based, numerator/denominator, native start tick.
struct Sig { long long bar = 0; int num = 4, den = 4; long long start = 0; };
struct Meter { std::vector<Sig> sigs; bool ok() const { return !sigs.empty() && sigs[0].bar == 0 && sigs[0].start == 0; } };

static bool parseInt(std::string_view s, long long& out) {
  if (s.empty() || s.size() > 18) return false;
  size_t i = 0; bool neg = false; if (s[0] == '-') { neg = true; i = 1; if (s.size() == 1) return false; }
  long long v = 0; for (; i < s.size(); ++i) { if (s[i] < '0' || s[i] > '9') return false; v = v * 10 + (s[i] - '0'); }
  out = neg ? -v : v; return true;
}
// Parses one value. allowNegative is for deltas and offsets only.
static bool parse(std::string_view v, Pos& out, bool allowNegative = false) {
  out = Pos{};
  if (v.size() > 2 && v[1] == ':' && (v[0] == 't' || v[0] == 'b' || v[0] == 's')) {
    const char k = v[0]; v.remove_prefix(2);
    if (k == 't') { if (!parseInt(v, out.tick) || (!allowNegative && out.tick < 0)) return false; out.unit = Unit::Tick; return true; }
    if (k == 'b') {
      long long p[3] = {0, 0, 0}; int n = 0; size_t start = 0;
      for (size_t i = 0; i <= v.size(); ++i) if (i == v.size() || v[i] == '.') { if (n >= 3 || !parseInt(v.substr(start, i - start), p[n])) return false; ++n; start = i + 1; }
      if (n < 2 || p[0] < 1 || p[1] < 1 || p[2] < 0) return false;
      out.bar = p[0]; out.beat = p[1]; out.sub = p[2]; out.unit = Unit::BarsBeats; return true;
    }
  }
  if (!v.empty() && v.back() == 't') { if (!parseInt(v.substr(0, v.size() - 1), out.tick) || (!allowNegative && out.tick < 0)) return false; out.unit = Unit::Tick; return true; }
  std::string text(v.size() > 2 && v[0] == 's' && v[1] == ':' ? v.substr(2) : v);
  if (text.empty() || text.size() > 64) return false;
  char* end = nullptr; double d = strtod(text.c_str(), &end);
  if (!end || *end || !std::isfinite(d) || (!allowNegative && d < 0)) return false;
  out.seconds = d; out.unit = Unit::Seconds; return true;
}
static long long unitsPerBar(int num, int den) { return den > 0 ? (long long)num * (kWholeNote / den) : kWholeNote; }
static size_t segmentForTick(const Meter& m, double tick) { size_t s = 0; for (size_t i = 1; i < m.sigs.size(); ++i) if ((double)m.sigs[i].start <= tick) s = i; return s; }
static bool barsBeatsToTick(const Meter& m, long long bar1, long long beat1, long long sub, long long& tick, const char** why) {
  auto no = [&](const char* w) { if (why) *why = w; return false; };
  if (!m.ok()) return no("complete_time_signature_list_required");
  if (bar1 < 1 || beat1 < 1 || sub < 0 || bar1 > 100000000) return no("bars_beats_outside_bridge_budget");
  size_t s = 0; for (size_t i = 1; i < m.sigs.size(); ++i) if (m.sigs[i].bar <= bar1 - 1) s = i;
  const Sig& e = m.sigs[s]; const long long beatSpan = kWholeNote / e.den, barSpan = unitsPerBar(e.num, e.den);
  if (beat1 > e.num) return no("beat_exceeds_meter_of_that_bar");
  if (sub >= beatSpan) return no("tick_exceeds_beat_length");
  tick = e.start + (bar1 - 1 - e.bar) * barSpan + (beat1 - 1) * beatSpan + sub; return true;
}
// Floor decomposition of a (possibly sub-tick) native tick into 1-based bar/beat and the tick inside the beat.
struct Bbt { long long bar = 1, beat = 1; double sub = 0; bool ok = false; };
static Bbt tickToBarsBeats(const Meter& m, double tick) {
  Bbt r; if (!std::isfinite(tick)) return r;
  { const double n = std::nearbyint(tick); if (std::fabs(tick - n) <= 1e-6) tick = n; }   // R83: a stored tick within 1e-6 of an integer reads as that tick
  if (!m.ok() || tick < 0) return r;
  const Sig& e = m.sigs[segmentForTick(m, tick)]; const long long barSpan = unitsPerBar(e.num, e.den), beatSpan = kWholeNote / e.den;
  const double into = tick - (double)e.start; const long long bars = (long long)std::floor(into / (double)barSpan);
  const double inBar = into - (double)bars * (double)barSpan; const long long beats = (long long)std::floor(inBar / (double)beatSpan);
  r.bar = e.bar + bars + 1; r.beat = beats + 1; r.sub = inBar - (double)beats * (double)beatSpan; r.ok = true; return r;
}
// Build 54 (item 2): Cubase's own Bars+Beats DISPLAY (bars.beats.sixteenths.ticks), mirrored from the host formatter
// TTimeValue mode 0 (Cubase15.exe 0x3435ca0, static read): k = displayPpq/480; the position is nudged by 0.001/k internal
// ticks away from zero; bar/beat/remainder come from the signature segment (the host asks its signature provider,
// vslot 0x40); sixteenth = trunc(floor(rem)/120) (internal 480-PPQ sixteenths, 0-based); tick = trunc(fmod(rem*k,
// displayPpq/4)) (display ticks inside the sixteenth). The displayed sixteenth is 1-based, the tick 0-based ("1.1.1.0").
// displayPpq is the MIDI Display Resolution preference times 4 (preference "1/16 = 120" -> 480). Negative positions
// (before the project origin) are not formatted here.
struct DisplayBbt { long long bar = 1, beat = 1, sixteenth = 1, tick = 0; bool ok = false; };
static bool displayPpqUsable(double displayPpq) {
  return std::isfinite(displayPpq) && displayPpq >= 240.0 && displayPpq <= 4000.0 && std::floor(displayPpq / 4.0) == displayPpq / 4.0;
}
static DisplayBbt tickToDisplay(const Meter& m, double tick, double displayPpq) {
  DisplayBbt r; if (!std::isfinite(tick) || tick < 0 || !m.ok() || !displayPpqUsable(displayPpq)) return r;
  const double k = displayPpq / (double)kPPQ; const double t = tick + 0.001 / k;
  const Sig& e = m.sigs[segmentForTick(m, t)]; const long long barSpan = unitsPerBar(e.num, e.den), beatSpan = kWholeNote / e.den;
  const double into = t - (double)e.start; const long long bars = (long long)std::floor(into / (double)barSpan);
  const double inBar = into - (double)bars * (double)barSpan; const long long beats = (long long)std::floor(inBar / (double)beatSpan);
  const double rem = inBar - (double)beats * (double)beatSpan;
  r.bar = e.bar + bars + 1; r.beat = beats + 1;
  r.sixteenth = (long long)(std::floor(rem) / 120.0) + 1;
  r.tick = (long long)std::fmod(rem * k, displayPpq * 0.25);
  r.ok = true; return r;
}
static void emitDisplay(FILE* f, const DisplayBbt& d) {
  if (d.ok) fprintf(f, "\"%lld.%lld.%lld.%lld\"", d.bar, d.beat, d.sixteenth, d.tick); else fputs("null", f);
}
// Build 54 (item 3): tick read-back of a finished reply. A small JSON scanner finds numeric members whose key names a
// PROJECT-TIMELINE POSITION in seconds (whitelist below; lengths, offsets and relative times are not in it) and
// reports each with its path. Pure; the native side maps the seconds through the verified tempo mapper.
// build 55: tick = the member is a native tick (tempo / signature nodes), not seconds; ref = the nearest enclosing object's
// Part reference ("part_id" / "part" / "part_ref" / "id" string member), used for the track time base.
struct ReplyField { std::string path, key; double value = 0; bool tick = false; std::string ref; };
// Build 55 (Round 22 item 2): members that carry a NATIVE TICK position in the tempo / signature families.
static bool replyTickPositionKey(std::string_view family, std::string_view k) {
  if (family == "tempo") return k == "position_native_coordinate" || k == "position_native" || k == "project_tick";
  if (family == "signatures") return k == "position_native" || k == "bar_start_native" || k == "project_tick";
  return false;
}
static bool replyRefKey(std::string_view family, std::string_view k) {
  if (family == "audio_events" || family == "markers") return k == "event_id" || k == "event_ref" || k == "id";
  return k == "part_id" || k == "part" || k == "part_ref" || k == "id";
}
// Build 54.1 (Round 21 LOW): keyed by (op family, key), not by the key name alone: a member is converted only when its
// name is a project-timeline position in SECONDS in that family's replies (e.g. "cursor" only for transport, the range
// members only for transport / export ranges). An unknown family converts nothing.
static bool replySecondsPositionKey(std::string_view family, std::string_view k) {
  struct K { const char* family; const char* const* keys; size_t n; };
  static const char* const parts[] = {"start", "end", "position", "new_start", "start_seconds", "end_seconds", "start_time", "end_time",
                                      "accepted_position_seconds", "accepted_start_seconds", "accepted_boundary_project_seconds", "accepted_content_origin_seconds"};
  static const char* const audio[] = {"start", "end", "position", "new_start", "start_seconds", "end_seconds", "start_time", "end_time",
                                      "project_start_seconds", "project_end_seconds"};   // build 55 (Round 22 LOW): restored
  static const char* const markers[] = {"start", "end", "position", "start_seconds", "end_seconds", "cycle_start", "cycle_end",
                                        "position_seconds", "cursor_seconds"};   // build 55 (Round 22 LOW): restored
  static const char* const transport[] = {"position", "cursor", "position_seconds", "cursor_seconds", "locator_left", "locator_right", "left_locator",
                                          "right_locator", "left_seconds", "right_seconds", "selection_start", "selection_end", "range_start", "range_end"};
  static const char* const exports[] = {"start", "end", "range_start", "range_end", "range_start_seconds", "range_end_seconds", "start_seconds",
                                        "end_seconds", "project_start_seconds", "project_end_seconds", "current_start_seconds", "current_end_seconds",
                                        "left_seconds", "right_seconds"};
  static const K table[] = {{"parts", parts, sizeof parts / sizeof *parts}, {"audio_events", audio, sizeof audio / sizeof *audio},
                            {"markers", markers, sizeof markers / sizeof *markers}, {"transport", transport, sizeof transport / sizeof *transport},
                            {"export_ranges", exports, sizeof exports / sizeof *exports}};
  for (const auto& t : table) {
    if (family != t.family) continue;
    for (size_t i = 0; i < t.n && i < 32; ++i) if (k == t.keys[i]) return true;
    return false;
  }
  return false;
}
// Returns false on malformed JSON (nothing is reported then). topOk: the top-level "ok" member is literally true.
static bool scanReplyPositions(std::string_view s, std::vector<ReplyField>& out, size_t cap, bool& truncated, bool& topOk, std::string_view family) {
  out.clear(); truncated = false; topOk = false;
  struct Frame { bool object; std::string key; long long index; size_t firstField = 0; std::string ref; };
  std::vector<Frame> st; std::string pendingKey; bool haveKey = false; size_t i = 0;
  auto path = [&](const std::string& leaf) { std::string p; for (auto& fr : st) { if (!fr.key.empty()) { if (!p.empty()) p += '.'; p += fr.key; } if (!fr.object) { p += '['; p += std::to_string(fr.index); p += ']'; } } if (!leaf.empty()) { if (!p.empty()) p += '.'; p += leaf; } return p; };
  auto ws = [&] { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; };
  auto str = [&](std::string* into) { if (i >= s.size() || s[i] != '"') return false; ++i; while (i < s.size() && s[i] != '"') { if (s[i] == '\\') { if (++i >= s.size()) return false; } if (into) into->push_back(s[i]); ++i; } if (i >= s.size()) return false; ++i; return true; };
  ws(); if (i >= s.size() || s[i] != '{') return false;
  while (i < s.size()) {
    ws(); if (i >= s.size()) break; const char c = s[i];
    const bool inObject = !st.empty() && st.back().object;
    if (c == '{' || c == '[') {
      if (st.size() >= 256) return false;
      Frame fr{c == '{', haveKey ? pendingKey : std::string(), 0, out.size(), std::string()};   // an array element has no key
      st.push_back(std::move(fr)); haveKey = false; ++i; continue;
    }
    if (c == '}' || c == ']') { if (st.empty()) return false; st.pop_back(); ++i; if (st.empty()) { ws(); return i == s.size(); } continue; }
    if (c == ',') { if (!st.empty() && !st.back().object) ++st.back().index; haveKey = false; ++i; continue; }
    if (inObject && !haveKey) { pendingKey.clear(); if (!str(&pendingKey)) return false; ws(); if (i >= s.size() || s[i] != ':') return false; ++i; haveKey = true; continue; }
    // a scalar value
    if (c == '"') {
      std::string sv; if (!str(&sv)) return false;
      if (inObject && replyRefKey(family, pendingKey) && st.back().ref.empty() && !sv.empty() && sv.size() <= 32) {   // build 55/57: back-fill this object's fields
        st.back().ref = sv; for (size_t k = st.back().firstField; k < out.size(); ++k) if (out[k].ref.empty()) out[k].ref = sv;
      }
      haveKey = false; continue;
    }
    const size_t b = i; while (i < s.size() && !strchr(",}] \n\r\t", s[i])) ++i;
    const std::string_view lit = s.substr(b, i - b);
    if (lit.empty()) return false;
    if (inObject && st.size() == 1 && pendingKey == "ok" && lit == "true") topOk = true;
    const bool tickKey = inObject && replyTickPositionKey(family, pendingKey);
    if (inObject && (lit[0] == '-' || (lit[0] >= '0' && lit[0] <= '9')) && (tickKey || replySecondsPositionKey(family, pendingKey))) {
      std::string num(lit); char* e = nullptr; const double v = strtod(num.c_str(), &e);
      if (e && !*e && std::isfinite(v)) {
        if (out.size() >= cap) truncated = true;
        else { std::string ref; for (size_t k = st.size(); k-- > 0;) if (!st[k].ref.empty()) { ref = st[k].ref; break; } out.push_back({path(pendingKey), pendingKey, v, tickKey, ref}); }
      }
    }
    haveKey = false;
  }
  return st.empty();
}
// Build 55 (Round 22 item 2): post-write verification IN TICKS. Every absolute tick / bars position of the request is
// compared with the tick (tempo-map image) of the reply member that names the same position -- its own key, the key with
// "_seconds", or a listed alias -- closest one wins (a reply may also carry the "before" value). exact = within 1e-6 tick
// (stored musical positions are doubles; integral input ticks are stored exactly when the write is exact).
struct RequestedTick { std::string key; double tick = 0; std::string ref; };   // build 56 (R96): ref = the item the request names
struct TickCheck { std::string key; double requested = 0; bool matched = false; std::string path; double readback = NAN; bool exact = false; const char* basis = "single_item"; };
static bool replyNamesPosition(std::string_view want, std::string_view got) {
  if (got == want) return true;
  if (got.size() == want.size() + 8 && got.substr(0, want.size()) == want && got.substr(want.size()) == "_seconds") return true;
  struct A { const char* want; const char* got; };
  static const A aliases[] = {
    {"start", "new_start"}, {"start", "start_time"}, {"start", "range_start"}, {"start", "project_start_seconds"},
    {"start", "accepted_position_seconds"}, {"start", "accepted_start_seconds"}, {"start", "accepted_boundary_project_seconds"}, {"start", "accepted_content_origin_seconds"},
    {"start_seconds", "start"}, {"start_seconds", "project_start_seconds"}, {"start_seconds", "range_start_seconds"},
    {"new_start", "start"}, {"new_start", "start_seconds"},
    {"end", "end_time"}, {"end", "range_end"}, {"end", "project_end_seconds"},
    {"end_seconds", "end"}, {"end_seconds", "project_end_seconds"}, {"end_seconds", "range_end_seconds"},
    {"position", "cursor"}, {"position", "cursor_seconds"}, {"position", "start"}, {"position", "project_start_seconds"}, {"position", "project_end_seconds"},
    {"position_seconds", "project_start_seconds"}, {"position_seconds", "start_seconds"},
    {"cursor", "position"}, {"cursor", "position_seconds"}, {"seconds", "position_seconds"},
    {"left", "locator_left"}, {"left", "left_locator"}, {"left", "left_seconds"}, {"right", "locator_right"}, {"right", "right_locator"},
    {"right", "right_seconds"}, {"locator_left", "left_locator"}, {"locator_left", "left_seconds"}, {"locator_right", "right_locator"},
    {"locator_right", "right_seconds"}, {"range_start", "start"}, {"range_start", "range_start_seconds"}, {"range_end", "end"},
    {"range_end", "range_end_seconds"}, {"cycle_start", "start"}, {"cycle_end", "end"}, {"at", "position"}, {"time", "position"},
    {"split", "end"}, {"split", "start"}, {"target", "start"}, {"to", "start"}, {"to", "position"},
    {"project_tick", "position_native_coordinate"}, {"project_tick", "position_native"}, {"seconds", "position_native_coordinate"},
    {"seconds", "position_native"},
  };
  for (const auto& a : aliases) if (want == a.want && got == a.got) return true;
  return false;
}
// Build 55: ops that take a NATIVE tick (tempo nodes: project_tick=N) are not rewritten; their requested tick is read here.
static std::vector<RequestedTick> requestedNativeTicks(std::string_view op) {
  std::vector<RequestedTick> out; static const std::string_view key = ":project_tick=";
  for (size_t at = op.find(key); at != std::string_view::npos && out.size() < 64; at = op.find(key, at + 1)) {
    const size_t b = at + key.size(); size_t e = b; while (e < op.size() && op[e] != ':') ++e;
    const std::string v(op.substr(b, e - b)); if (v.empty() || v.size() > 32 || v.find_first_not_of("0123456789.+-Ee") != std::string::npos) continue;
    char* end = nullptr; const double t = strtod(v.c_str(), &end); if (end && !*end && std::isfinite(t)) out.push_back({"project_tick", t});
  }
  return out;
}
// Build 56 (R96): matched PER ITEM, never "closest anywhere in the reply".
//  * item_ref: the requested tick's item names an object (part=/id=/part_id=/event=... in the same request item) and the
//    reply carries object references -> only members of that object are candidates;
//  * item_order: several requests of the same key and no references -> the k-th request is matched with the k-th
//    candidate member in reply order;
//  * single_item: one request of that key -> any candidate.
// Candidates never include members under "before" / "original" / "previous" / "old" / "requested" (the pre-write value).
// Among a single item's candidates the closest wins (a reply may repeat the same position, e.g. "after" + summary).
static std::string refFold(std::string_view r) {
  std::string o; for (char c : r) o += char(tolower((unsigned char)c));
  const size_t nz = o.find_first_not_of('0'); return nz == std::string::npos ? std::string("0") : o.substr(nz);
}
static bool preWritePath(std::string_view path) {
  static const char* const segs[] = {"before", "original", "previous", "old", "requested"};
  size_t b = 0;
  while (b <= path.size()) {
    size_t e = path.find_first_of(".[", b); if (e == std::string_view::npos) e = path.size();
    std::string_view seg = path.substr(b, e - b);
    if (!seg.empty() && seg.back() == ']') seg = std::string_view();
    for (auto* x : segs) if (seg == x || (seg.size() > strlen(x) && seg.substr(0, strlen(x) + 1) == std::string(x) + "_")) return true;
    if (e >= path.size()) break; b = e + 1;
  }
  return false;
}
template <class TickOf>
static std::vector<TickCheck> verifyTicks(const std::vector<RequestedTick>& requested, const std::vector<ReplyField>& fields, TickOf tickOf) {
  std::vector<TickCheck> out; out.reserve(requested.size());
  bool replyHasRefs = false; for (const auto& f : fields) replyHasRefs = replyHasRefs || !f.ref.empty();
  for (size_t i = 0; i < requested.size(); ++i) {
    const auto& r = requested[i];
    TickCheck c; c.key = r.key; c.requested = r.tick;
    size_t sameKey = 0, ordinal = 0;
    for (size_t j = 0; j < requested.size(); ++j) if (requested[j].key == r.key) { if (j < i) ++ordinal; ++sameKey; }
    std::vector<size_t> cand;
    for (size_t k = 0; k < fields.size(); ++k) {
      const auto& f = fields[k];
      if (!replyNamesPosition(r.key, f.key) || preWritePath(f.path)) continue;
      if (!r.ref.empty() && replyHasRefs && refFold(f.ref) != refFold(r.ref)) continue;
      cand.push_back(k);
    }
    if (!r.ref.empty() && replyHasRefs) c.basis = "item_ref";
    else if (sameKey > 1) { c.basis = "item_order"; if (ordinal < cand.size()) cand = {cand[ordinal]}; else cand.clear(); }
    double best = INFINITY;
    for (size_t k : cand) {
      const double t = tickOf(fields[k]); if (!std::isfinite(t)) continue;
      const double d = std::fabs(t - r.tick); if (d < best) { best = d; c.matched = true; c.path = fields[k].path; c.readback = t; }
    }
    c.exact = c.matched && best <= 1e-6; out.push_back(std::move(c));
  }
  return out;
}
// The item reference a request token belongs to: the value of the nearest part=/part_id=/id=/event=/event_id=/ref= key in
// the same request item (items are separated by '|' or ';'), hex digits only; empty when none.
static std::string requestItemRef(std::string_view op, size_t at) {
  size_t b = op.find_last_of("|;", at); b = b == std::string_view::npos ? 0 : b + 1;
  size_t e = op.find_first_of("|;", at); if (e == std::string_view::npos) e = op.size();
  const std::string_view item = op.substr(b, e - b);
  static const char* const keys[] = {"part=", "part_id=", "part_ref=", "id=", "event=", "event_id=", "event_ref=", "ref="};
  for (auto* k : keys) {
    size_t p = 0;
    while ((p = item.find(k, p)) != std::string_view::npos) {
      if (p && item[p - 1] != ':' && item[p - 1] != ',' && item[p - 1] != '&') { p += 1; continue; }
      size_t v = p + strlen(k), w = v; while (w < item.size() && isxdigit((unsigned char)item[w])) ++w;
      if (w > v && w - v <= 16 && (w == item.size() || strchr(":,&", item[w]))) return std::string(item.substr(v, w - v));
      p = w;
    }
  }
  return std::string();
}
static bool integralTick(double t) { return std::isfinite(t) && std::floor(t) == t && std::fabs(t) < 9007199254740992.0; }
// Formatter used by every row: "<key>":{"tick":..,"bbt":"b.b.t","seconds":..} (+"sub_tick":true when not integral).
static void emit(FILE* f, const char* key, double tick, const Meter* m, double seconds, bool secondsKnown) {
  fprintf(f, "\"%s\":{\"tick\":", key);
  if (integralTick(tick)) fprintf(f, "%lld", (long long)tick); else if (std::isfinite(tick)) fprintf(f, "%.17g", tick); else fputs("null", f);
  if (!integralTick(tick) && std::isfinite(tick)) fputs(",\"sub_tick\":true", f);
  fputs(",\"bbt\":", f);
  Bbt b = m ? tickToBarsBeats(*m, tick) : Bbt{};
  if (b.ok) { if (integralTick(b.sub)) fprintf(f, "\"%lld.%lld.%lld\"", b.bar, b.beat, (long long)b.sub); else fprintf(f, "\"%lld.%lld.%.6f\"", b.bar, b.beat, b.sub); }
  else fputs("null", f);
  fputs(",\"seconds\":", f); if (secondsKnown && std::isfinite(seconds)) fprintf(f, "%.17g", seconds); else fputs("null", f); fputc('}', f);
}
// Length formatter: ticks and seconds (a length has no bar position).
static void emitLength(FILE* f, const char* key, double ticks, double seconds, bool secondsKnown) {
  fprintf(f, "\"%s\":{\"tick\":", key);
  if (integralTick(ticks)) fprintf(f, "%lld", (long long)ticks); else if (std::isfinite(ticks)) fprintf(f, "%.17g,\"sub_tick\":true", ticks); else fputs("null", f);
  fputs(",\"seconds\":", f); if (secondsKnown && std::isfinite(seconds)) fprintf(f, "%.17g", seconds); else fputs("null", f); fputc('}', f);
}
// ---- bridge-wide wire normalizer (pure part) ----
// Keys whose value is a POSITION or a LENGTH. Any op may carry them; a tick/bars value is rewritten to canonical seconds
// before the op parses (so every existing seconds parser accepts ticks). Plain numbers pass through unchanged.
static bool positionKey(std::string_view k) {
  static const char* const keys[] = {"start", "end", "position", "time", "at", "from", "to", "left", "right", "locator_left", "locator_right",
                                     "cursor", "split", "snap", "snap_point", "range_start", "range_end", "cycle_start", "cycle_end", "new_start", "target", "boundary",
                                     "left_seconds", "right_seconds", "seconds", "start_seconds", "end_seconds", "position_seconds", "cursor_seconds", "range_start_seconds", "range_end_seconds"};
  for (auto* x : keys) if (k == x) return true; return false;
}
static bool lengthKey(std::string_view k) {
  static const char* const keys[] = {"duration", "length", "len", "fade_in", "fade_out", "crossfade", "offset", "delta", "grid", "step",
                                     "length_seconds", "fade_in_seconds", "fade_out_seconds", "delta_seconds"};
  for (auto* x : keys) if (k == x) return true; return false;
}
static bool signedKey(std::string_view k) { return k == "offset" || k == "delta" || k == "delta_seconds"; }
struct Token { size_t begin = 0, end = 0; std::string key; Pos pos; bool length = false; };
// Finds key=<t:|b:|...t> tokens separated by ':' '|' ',' or ';'. Returns false only for a malformed tick/bars value.
static bool scan(std::string_view wire, std::vector<Token>& out, const char** why) {
  out.clear();
  auto sep = [](char c) { return c == ':' || c == '|' || c == ',' || c == ';' || c == '&'; };
  for (size_t i = 0; i < wire.size(); ++i) {
    if (i && !sep(wire[i - 1])) continue;
    size_t eq = i; while (eq < wire.size() && wire[eq] != '=' && !sep(wire[eq])) ++eq;
    if (eq >= wire.size() || wire[eq] != '=' || eq == i) continue;
    std::string_view key = wire.substr(i, eq - i);
    const bool len = lengthKey(key); if (!len && !positionKey(key)) continue;
    size_t vb = eq + 1, ve = vb;
    if (ve + 1 < wire.size() && (wire[ve] == 't' || wire[ve] == 'b') && wire[ve + 1] == ':') ve += 2;   // the unit's own ':'
    while (ve < wire.size() && !sep(wire[ve])) ++ve;
    std::string_view value = wire.substr(vb, ve - vb);
    auto numeric = [](std::string_view s, bool dots) { if (s.empty()) return false; for (size_t k = 0; k < s.size(); ++k) { char c = s[k]; if (!((c >= '0' && c <= '9') || (c == '-' && k == 0) || (dots && c == '.'))) return false; } return true; };
    const bool tickish = (value.size() > 2 && (value[0] == 't' || value[0] == 'b') && value[1] == ':' && numeric(value.substr(2), value[0] == 'b')) ||
                         (value.size() > 1 && value.back() == 't' && numeric(value.substr(0, value.size() - 1), false));
    if (!tickish) { i = ve; continue; }
    Token t; t.begin = vb; t.end = ve; t.key = std::string(key); t.length = len;
    if (!parse(value, t.pos, signedKey(key)) || t.pos.unit == Unit::Seconds) { if (why) *why = "malformed_tick_or_bars_beats_value"; return false; }
    if (len && t.pos.unit == Unit::BarsBeats) { if (why) *why = "length_in_bars_beats_not_accepted_use_ticks"; return false; }
    out.push_back(std::move(t)); i = ve;
  }
  return true;
}
// Rewrites the tokens; `toSeconds(absTick, &seconds)` and `lengthSeconds(anchorTick, lengthTicks, &seconds)` come from the
// native side (verified tempo map). A length is anchored at the nearest preceding position token of the same request.
template <class ToSeconds, class LengthSeconds>
static bool rewrite(std::string_view wire, const std::vector<Token>& tokens, const Meter& meter, ToSeconds toSeconds, LengthSeconds lengthSeconds,
                    std::string& out, const char** why, bool* endLengthAtStart = nullptr) {
  out.clear(); out.reserve(wire.size() + tokens.size() * 8); size_t at = 0; bool haveAnchor = false; long long anchor = 0;
  if (endLengthAtStart) *endLengthAtStart = false;
  // R87 (build 52): fade_out / crossfade lengths sit at the event END. When the request carries an end position, such a
  // length is converted over [end - len, end]; without one it falls back to the preceding position and says so.
  // fade_in sits at the event START: with a start position in the request it is converted there.
  bool haveEnd = false, haveStart = false; long long endTick = 0, startTick = 0;
  for (const auto& t : tokens) if (!t.length && (t.key == "end" || t.key == "end_seconds" || t.key == "range_end" || t.key == "range_end_seconds" || t.key == "right" || t.key == "right_seconds" || t.key == "cycle_end")) {
    long long e = t.pos.tick; if (t.pos.unit == Unit::BarsBeats && !barsBeatsToTick(meter, t.pos.bar, t.pos.beat, t.pos.sub, e, why)) return false; haveEnd = true; endTick = e; break; }
  for (const auto& t : tokens) if (!t.length && (t.key == "start" || t.key == "start_seconds" || t.key == "range_start" || t.key == "range_start_seconds" || t.key == "left" || t.key == "left_seconds" || t.key == "cycle_start" || t.key == "new_start")) {
    long long e = t.pos.tick; if (t.pos.unit == Unit::BarsBeats && !barsBeatsToTick(meter, t.pos.bar, t.pos.beat, t.pos.sub, e, why)) return false; haveStart = true; startTick = e; break; }
  for (const auto& t : tokens) {
    long long tick = t.pos.tick;
    if (t.pos.unit == Unit::BarsBeats && !barsBeatsToTick(meter, t.pos.bar, t.pos.beat, t.pos.sub, tick, why)) return false;
    double seconds = 0;
    if (t.length) {
      const bool atEnd = t.key == "fade_out" || t.key == "fade_out_seconds" || t.key == "crossfade";
      if (atEnd && haveEnd) { if (!lengthSeconds((double)(endTick - tick), (double)tick, &seconds)) { if (why) *why = "tick_length_to_seconds_failed"; return false; } }
      else if ((t.key == "fade_in" || t.key == "fade_in_seconds") && haveStart) { if (!lengthSeconds((double)startTick, (double)tick, &seconds)) { if (why) *why = "tick_length_to_seconds_failed"; return false; } }
      else {
        if (!haveAnchor) { if (why) *why = "tick_length_needs_a_tick_or_bars_position_in_the_same_request"; return false; }
        if (!lengthSeconds((double)anchor, (double)tick, &seconds)) { if (why) *why = "tick_length_to_seconds_failed"; return false; }
        if (atEnd && endLengthAtStart) *endLengthAtStart = true;
      }
    } else {
      if (!toSeconds((double)tick, &seconds)) { if (why) *why = "tick_position_to_seconds_failed"; return false; }
      anchor = tick; haveAnchor = true;
    }
    char buf[64]; snprintf(buf, sizeof buf, "%.17g", seconds);
    out.append(wire.substr(at, t.begin - at)); out.append(buf); at = t.end;
  }
  out.append(wire.substr(at)); return true;
}
// Pre-write search for the seconds value whose host inverse mapping lands EXACTLY on the integral native tick, so the
// stored position is the requested tick (no float tolerance afterwards). toSeconds/toNative are the verified tempo map.
// Some ticks have NO such seconds value: where one seconds ULP moves the inverse by more than one tick ULP the inverse
// skips doubles (about 2% of ticks at 1000.3 ticks/s). canonicalSeconds returns false for those; nearestSeconds returns
// the seconds whose inverse is closest to the tick (|error| is then about one tick ULP, ~1e-12 tick) and says exact=false.
template <class ToSeconds, class ToNative>
static bool nearestSeconds(double tick, ToSeconds toSeconds, ToNative toNative, double& seconds, int& probes, bool& exact) {
  probes = 0; exact = false; double s = toSeconds(tick); ++probes; if (!std::isfinite(s)) return false;
  // R83 (build 52): an unreachable tick must never be stored BELOW the requested one (a floor-based view would show the
  // previous tick/beat, a [from,to) filter would miss it, an insert at Part-local 0 would sit before the Part). Among the
  // probed neighbours the closest one whose stored native is >= tick wins; only if none is found does the closest overall.
  const double n0 = toNative(s); ++probes;
  double best = s, bestErr = std::fabs(n0 - tick), above = 0, aboveErr = INFINITY;
  if (bestErr == 0) { seconds = s; exact = true; return true; }
  if (n0 >= tick) { above = s; aboveErr = n0 - tick; }
  double up = s, down = s;
  for (int k = 0; k < 16; ++k) {
    up = std::nextafter(up, INFINITY); down = std::nextafter(down, -INFINITY);
    ++probes; double nu = toNative(up), e = std::fabs(nu - tick); if (e < bestErr) { best = up; bestErr = e; } if (e == 0) { seconds = up; exact = true; return true; }
    if (nu >= tick && nu - tick < aboveErr) { above = up; aboveErr = nu - tick; }
    if (down >= 0) { ++probes; double nd = toNative(down); e = std::fabs(nd - tick); if (e < bestErr) { best = down; bestErr = e; } if (e == 0) { seconds = down; exact = true; return true; }
      if (nd >= tick && nd - tick < aboveErr) { above = down; aboveErr = nd - tick; } }
  }
  if (std::isfinite(aboveErr)) { seconds = above; return true; }
  if (!std::isfinite(bestErr)) return false;
  seconds = best; return true;
}
template <class ToSeconds, class ToNative>
static bool canonicalSeconds(double tick, ToSeconds toSeconds, ToNative toNative, double& seconds, int& probes) {
  bool exact = false; double s = 0; if (!nearestSeconds(tick, toSeconds, toNative, s, probes, exact) || !exact) return false;
  seconds = s; return true;
}
}  // namespace position_wire
