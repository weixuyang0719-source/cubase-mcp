#pragma once
// Build 51: native side of the ONE position convention (position-wire-core.hpp). Include after time_grid.inc,
// tempo_map.inc and project-native-coordinate-query.inc. Read only: the project tempo mapper with its pinned slots
// (the same pins as inspect_project_native_coordinates) and the project's own time-signature list.
#include "position-wire-core.hpp"
#include <map>
#include <algorithm>
#include <cctype>
struct PositionTimeline {
  bool ok = false; const char* error = "not_read"; uintptr_t map = 0; NativeTimeCall forward = nullptr, inverse = nullptr;
  position_wire::Meter meter; bool meterOk = false;
  double toSeconds(double tick) const { return forward((void*)map, tick); }
  double toTick(double seconds) const { return inverse((void*)map, seconds); }
};
// One read per request. The meter is optional for tick/seconds work and required for bars.beats.
// Build 55 test seam: an offline test supplies the timeline (the live bridge reads the pinned tempo owner). Null in the bridge.
static bool (*&positionTimelineTestHook())(PositionTimeline&) { static bool (*h)(PositionTimeline&) = nullptr; return h; }
static PositionTimeline positionTimelineRead() {
  if (positionTimelineTestHook()) { PositionTimeline t; if (!positionTimelineTestHook()(t)) { t.ok = false; if (!t.error) t.error = "test_timeline_refused"; } return t; }
  PositionTimeline t; auto h = (const unsigned char*)GetModuleHandleW(nullptr); auto owner = tempoMapFindOwner(h);
  struct Finish { TempoMapOwnerFind& o; ~Finish() { releaseTempoMapOwnerFind(o); } } finish{owner};
  if (!owner.ok || !nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)h)) { t.error = "pinned_tempo_owner_required"; return t; }
  void *vt = nullptr, *forward = nullptr, *inverse = nullptr;
  if (!nativePointerAt((void*)owner.map, 0, &vt) || vt != h + tempoOwnerMapVtableRva || !nativePointerAt(vt, 0x30, &forward) || forward != h + 0x31dc850 ||
      !nativePointerAt(vt, 0x28, &inverse) || inverse != h + 0x31dc430) { t.error = "verified_tempo_mapper_slots_required"; return t; }
  t.map = owner.map; t.forward = (NativeTimeCall)forward; t.inverse = (NativeTimeCall)inverse; t.ok = true; t.error = nullptr;
  if (owner.projectClass) {
    static TimeGridSignature sig; timeGridReadSignature(h, owner.projectClass, 0, sig); TimeSigStarts starts;
    if (sig.ok && !sig.truncated && timeGridSignatureNativeAnchors(sig, starts)) {
      try { for (int i = 0; i < sig.count; ++i) t.meter.sigs.push_back({sig.events[i].position, sig.events[i].numerator, sig.events[i].denominator, starts[i]}); t.meterOk = t.meter.ok(); }
      catch (...) { t.meter.sigs.clear(); t.meterOk = false; }
    }
  }
  return t;
}
// Resolves one parsed position to an absolute native tick (double). Seconds go through the verified inverse mapper.
static bool positionToTick(const PositionTimeline& t, const position_wire::Pos& p, double& tick, const char** why) {
  using position_wire::Unit;
  if (p.unit == Unit::Tick) { tick = (double)p.tick; return true; }
  if (p.unit == Unit::BarsBeats) { if (!t.meterOk) { if (why) *why = "bars_beats_needs_complete_time_signature_list"; return false; } long long n = 0; if (!position_wire::barsBeatsToTick(t.meter, p.bar, p.beat, p.sub, n, why)) return false; tick = (double)n; return true; }
  if (p.unit == Unit::Seconds) { if (!t.ok) { if (why) *why = t.error; return false; } tick = t.toTick(p.seconds); if (!std::isfinite(tick)) { if (why) *why = "seconds_to_tick_unrepresentable"; return false; } return true; }
  if (why) *why = "position_required"; return false;
}
// ---- bridge-wide normalizer, called once per top-level request by writeSnapshot (generated wrapper) ----
struct PositionWireState { const char* error = nullptr; bool rewritten = false; int tokens = 0; bool endLengthAtStart = false;
                           std::vector<position_wire::RequestedTick> requested; };   // build 55: absolute tick/bars positions, for the tick verification
static PositionWireState& positionWireState() { static PositionWireState s; return s; }
// Build 53 (B8): automation point times in ticks. The three point writers take positional rows `action,id,time,value`
// (not key=value), so the key-based rewrite never saw them. A time field written `<n>t` (absolute project tick) is now
// rewritten to the canonical project seconds of that tick (nearestSeconds: the double that reads back as exactly that
// tick) before the op parses -- decimal for gain/channel rows, 16-hex double bits for plug-in rows. The gain wire needs
// its seconds-context field (project-seconds lane time) for a tick row; without it the request is refused.
// Returns 1 rewritten, 0 nothing to do, -1 refused (why set).
static int positionPointRowsRewrite(const char* op, std::string& out, const char** why) {
  enum Kind { None, Gain, Channel, Plugin } kind = None;
  if (!strncmp(op, "edit_existing_automation_points:", 32)) kind = Gain;
  else if (!strncmp(op, "edit_channel_automation_points:", 31)) kind = Channel;
  else if (!strncmp(op, "edit_plugin_automation_points:", 30)) kind = Plugin;
  if (kind == None) return 0;
  const std::string_view w(op); size_t begin = 0, end = w.size();
  if (kind == Gain) {
    const size_t at = w.find(":wire="); if (at == std::string_view::npos) return 0;
    size_t p = at + 6; for (int k = 0; k < 3; ++k) { p = w.find(';', p); if (p == std::string_view::npos) return 0; ++p; }
    begin = p; const size_t semi = w.find(';', p); end = semi == std::string_view::npos ? w.size() : semi;
    const bool secondsField = semi != std::string_view::npos && w.compare(semi + 1, 8, "seconds=") == 0;
    bool anyTick = false; for (size_t i = begin; i < end; ++i) if (w[i] == 't') { anyTick = true; break; }
    if (!anyTick) return 0;
    if (!secondsField) { *why = "automation_point_tick_time_needs_seconds_context_field"; return -1; }
  } else { const size_t at = w.find(":edits="); if (at == std::string_view::npos) return 0; begin = at + 7; }
  bool anyTick = false;
  for (size_t i = begin; i < end; ++i) if (w[i] == 't') { anyTick = true; break; }
  if (!anyTick) return 0;
  auto t = positionTimelineRead(); if (!t.ok) { *why = "tick_input_needs_verified_project_tempo_map"; return -1; }
  out.assign(w.substr(0, begin)); size_t row = begin;
  while (row <= end) {
    size_t rowEnd = w.find('|', row); if (rowEnd == std::string_view::npos || rowEnd > end) rowEnd = end;
    const std::string_view r = w.substr(row, rowEnd - row);
    size_t c1 = r.find(','), c2 = c1 == std::string_view::npos ? c1 : r.find(',', c1 + 1), c3 = c2 == std::string_view::npos ? c2 : r.find(',', c2 + 1);
    if (c3 == std::string_view::npos) { out.append(r); }   // malformed row: the op's own parser refuses it
    else {
      const std::string_view time = r.substr(c2 + 1, c3 - c2 - 1);
      if (time.size() >= 2 && time.back() == 't') {
        long long tick = 0; for (size_t k = 0; k + 1 < time.size(); ++k) { const char ch = time[k]; if (ch < '0' || ch > '9' || tick > 4000000000000LL) { *why = "malformed_automation_point_tick"; return -1; } tick = tick * 10 + (ch - '0'); }
        int probes = 0; bool exact = false; double seconds = 0;
        if (!position_wire::nearestSeconds((double)tick, [&](double n) { return t.toSeconds(n); }, [&](double x) { return t.toTick(x); }, seconds, probes, exact) || !std::isfinite(seconds) || seconds < 0) { *why = "automation_point_tick_to_seconds_failed"; return -1; }
        char buf[64];
        if (kind == Plugin) { unsigned long long bits = 0; memcpy(&bits, &seconds, 8); snprintf(buf, sizeof buf, "%016llx", bits); } else snprintf(buf, sizeof buf, "%.17g", seconds);
        out.append(r.substr(0, c2 + 1)); out.append(buf); out.append(r.substr(c3));
      } else out.append(r);
    }
    if (rowEnd >= end) break; out.push_back('|'); row = rowEnd + 1;
  }
  out.append(w.substr(end)); return 1;
}
// Build 53 (B8): read-back of point times as project ticks -- one tempo-map read for a whole frame.
static bool positionSecondsToTicks(const std::vector<double>& seconds, std::vector<double>& ticks) {
  ticks.clear(); auto t = positionTimelineRead(); if (!t.ok) return false;
  try { ticks.reserve(seconds.size()); for (double s : seconds) ticks.push_back(std::isfinite(s) ? t.toTick(s) : NAN); } catch (...) { ticks.clear(); return false; }
  return true;
}
static void positionWireNormalizeOp(const char* op, std::string& out) {
  auto& s = positionWireState(); s = PositionWireState{};
  if (!op || !strchr(op, '=')) return;
  { const char* why = nullptr; int r = 0;
    try { r = positionPointRowsRewrite(op, out, &why); } catch (...) { r = -1; why = "position_wire_allocation_failed"; }
    if (r < 0) { s.error = why; return; } if (r > 0) { s.rewritten = true; s.tokens = 1; return; } }
  // ops that take ticks natively (no conversion to seconds, compared in ticks)
  static const char* const native[] = {"read_midi_parts:", "edit_midi_part_events:", "inspect_project_native_coordinates:", "inspect_midi_native_coordinates:", "query_positions_bars_beats:"};
  for (auto* n : native) if (!strncmp(op, n, strlen(n))) return;
  // read-only fast reject: no "=t:" / "=b:" / "<digit>t" value in the request -> nothing to do
  const char* p = op; bool candidate = false;
  for (; *p; ++p) if (p[0] == '=' && (p[1] == 't' || p[1] == 'b') && p[2] == ':') { candidate = true; break; } else if (p[0] == 't' && p != op && p[-1] >= '0' && p[-1] <= '9' && (!p[1] || strchr(":|,;&", p[1]))) { candidate = true; break; }
  if (!candidate) return;
  std::vector<position_wire::Token> tokens; const char* why = nullptr;
  try {
    if (!position_wire::scan(op, tokens, &why)) { s.error = why; return; }
    if (tokens.empty()) return;
    auto t = positionTimelineRead(); if (!t.ok) { s.error = "tick_input_needs_verified_project_tempo_map"; return; }
    auto toSeconds = [&](double tick, double* out) { int probes = 0; bool exact = false; return position_wire::nearestSeconds(tick, [&](double n) { return t.toSeconds(n); }, [&](double x) { return t.toTick(x); }, *out, probes, exact); };
    auto lengthSeconds = [&](double anchor, double len, double* out) { double a = 0, b = 0; if (!toSeconds(anchor, &a) || !toSeconds(anchor + len, &b)) return false; *out = b - a; return std::isfinite(*out); };
    if (!position_wire::rewrite(op, tokens, t.meter, toSeconds, lengthSeconds, out, &why, &s.endLengthAtStart)) { s.error = why; return; }
    s.rewritten = true; s.tokens = (int)tokens.size();
    for (const auto& k : tokens) {   // build 55: what the write must read back, in ticks
      if (k.length) continue; long long tick = k.pos.tick;
      if (k.pos.unit == position_wire::Unit::BarsBeats && !position_wire::barsBeatsToTick(t.meter, k.pos.bar, k.pos.beat, k.pos.sub, tick, nullptr)) continue;
      if (s.requested.size() < (size_t)bridge_ceiling::kRequestItems) s.requested.push_back({k.key, (double)tick, position_wire::requestItemRef(op, k.begin)});   // build 56 (R96): its item
    }
  } catch (...) { s.error = "position_wire_allocation_failed"; }
}
// ---------------------------------------------------------------------------------------------------------------------
// Build 54 (item 2): MIDI Display Resolution and Cubase's Bars+Beats display, read live; tick read-back of replies (item 3).
// The preference "MIDI Display Resolution: 1/16 = N" (UserPreferences.xml group MIDI, key TicksPerBeat) lives in ONE
// host double, the display PPQ (ticks per quarter, default 480.0), at image RVA 0x75eefe0. Static evidence (Cubase15.exe
// 15.0.30.287): the getter 0x3434ce0 is `movsd xmm0,[rip->0x75eefe0]; ret`; the preference page callback 0x343ed41 shows
// getter*0.25 as the 1/16 value; the Bars+Beats formatter (TTimeValue mode 0, 0x3435ca0) reads the same double at 0x3435d27
// and divides it by 480. The internal tick base (PPQ 480, time_grid.inc) is a separate constant: changing the display
// resolution changes only the 4th field of the display, never a stored position.
#include "p0_native_pin_verify.hpp"
static constexpr uintptr_t kPositionDisplayPpqRva = 0x75eefe0;
struct PositionDisplayPin { uintptr_t rva; const unsigned char (&bytes)[16]; size_t n; };
static const PositionDisplayPin kPositionDisplayPins[] = {
  {0x3434ce0, ::compat_pins::tokens.k1045, 9},                                   // getter -> 0x75eefe0
  {0x3435d27, ::compat_pins::tokens.k1046, 16}, // formatter: global / 480.0
  {0x343ed4f, ::compat_pins::tokens.k1047, 13},               // preference: getter * 0.25
};
struct PositionDisplayResolution { bool ok = false; const char* error = "not_read"; double displayPpq = 0; };
static PositionDisplayResolution positionDisplayResolutionRead() {
  PositionDisplayResolution r; auto h = (const unsigned char*)GetModuleHandleW(nullptr);
  if (!h || !readableNative(h, 0x40)) { r.error = "main_module_unreadable"; return r; }
  uint32_t nt = 0, stamp = 0, size = 0; memcpy(&nt, h + 0x3c, 4);
  if (nt < 0x40 || nt > 0x1000 || !readableNative(h + nt, 0x58)) { r.error = "pe_identity_mismatch"; return r; }
  memcpy(&stamp, h + nt + 8, 4); memcpy(&size, h + nt + 0x50, 4);
  if (stamp != p0_native_pin_verify::ntTimestamp || size != p0_native_pin_verify::imageSize) { r.error = "pe_identity_mismatch"; return r; }
  for (const auto& p : kPositionDisplayPins)
    if (!readableNative(h + p.rva, p.n) ||  compat_pins::compare(h + p.rva, p.bytes, p.n)) { r.error = "display_resolution_pin_mismatch"; return r; }
  if (!readableNative(h + kPositionDisplayPpqRva, sizeof(double))) { r.error = "display_resolution_unreadable"; return r; }
  double v = 0; memcpy(&v, h + kPositionDisplayPpqRva, sizeof(v));
  if (!position_wire::displayPpqUsable(v)) { r.error = "display_resolution_value_outside_preference_range"; r.displayPpq = v; return r; }
  r.ok = true; r.error = nullptr; r.displayPpq = v; return r;
}
// The last SAVED preference (Cubase writes UserPreferences.xml on preference apply / quit); a cross-check only.
static int positionDisplayStoredPreference() {
  wchar_t path[MAX_PATH]{}; const DWORD n = GetEnvironmentVariableW(L"APPDATA", path, MAX_PATH);
  if (!n || n >= MAX_PATH - 64) return -1;
  wcscat_s(path, L"\\Steinberg\\Cubase 15_64\\UserPreferences.xml");
  FILE* x = nullptr; if (_wfopen_s(&x, path, L"rb") || !x) return -1;
  std::string text; char buf[4096]; size_t got = 0;
  while ((got = fread(buf, 1, sizeof(buf), x)) > 0 && text.size() < (1u << 22)) text.append(buf, got);
  fclose(x);
  const size_t at = text.find("name=\"TicksPerBeat\" value=\""); if (at == std::string::npos) return -1;
  return atoi(text.c_str() + at + 27);
}
static void positionEmitDisplayResolution(FILE* f, const PositionDisplayResolution& d) {
  fputs("\"display_resolution\":{\"ok\":", f); fputs(d.ok ? "true" : "false", f);
  if (d.ok) fprintf(f, ",\"ticks_per_sixteenth\":%.17g,\"display_ppq\":%.17g", d.displayPpq / 4.0, d.displayPpq);
  else fprintf(f, ",\"ticks_per_sixteenth\":null,\"display_ppq\":null,\"error\":\"%s\"", d.error ? d.error : "unknown");
  const int stored = positionDisplayStoredPreference();
  if (stored > 0) fprintf(f, ",\"stored_preference_ticks_per_sixteenth\":%d", stored); else fputs(",\"stored_preference_ticks_per_sixteenth\":null", f);
  fputs(",\"source\":\"host global RVA 0x75eefe0 (display PPQ), pinned getter 0x3434ce0 + formatter 0x3435d27 + preference page 0x343ed4f\","
        "\"preference\":\"Preferences > MIDI > MIDI Display Resolution (UserPreferences.xml group MIDI, key TicksPerBeat = ticks per 1/16)\","
        "\"internal_ppq\":480,\"internal_ppq_independent_of_display_resolution\":true}", f);
}
// inspect_midi_display_resolution (bare): read only, no project needed.
static void inspectMidiDisplayResolution(FILE* f) {
  const auto d = positionDisplayResolutionRead();
  fputs("\"ok\":true,\"read_only\":true,\"operation\":\"inspect_midi_display_resolution\",", f);
  positionEmitDisplayResolution(f, d);
  fputs(",\"display_format\":\"bars.beats.sixteenths.ticks (Cubase Bars+Beats); sixteenths 1-based, ticks 0-based in display ticks\","
        "\"project_touched\":false}", f);   // build 55 (54.1 live bug): the reply object is closed
}
static void positionEmitSigFor(FILE* f, const position_wire::Meter& m, double tick) {
  if (!m.ok() || !std::isfinite(tick) || tick < 0) { fputs("null", f); return; }
  const auto& e = m.sigs[position_wire::segmentForTick(m, tick)]; fprintf(f, "\"%d/%d\"", e.num, e.den);
}
// Build 55 (Round 22 item 3): Project Setup's Bar Offset, READ LIVE. Static path (Cubase15.exe 15.0.30, read only):
//   MProject (vtable 0x61d8c80) +0x180 -> PArrangement (vtable 0x60f1288, +0x108 back to the MProject; same checks as
//   project-path-native) +0x110 -> "Arrangement Setup" object (0x170 bytes, final vtable 0x60f2930 installed by its ctor
//   0x28e1b00; the arrangement ctor stores it at 0x28d3985; getter 0x28d51f0 = `mov rax,[rcx+0x110]; ret`) +0xa8 -> int32
//   Bar Offset (the serializer 0x28e2ab0 writes [rdi+0xa8] under the key "Bar Offset" at 0x28e2b5b; the ruler copies
//   [setup+0xa8] at 0x28283a2). Every pin is compared before the read; any mismatch answers "unknown" with the reason.
//   Meaning (inferred, not compared with a live ruler): the ruler shows bar b + Bar Offset for the bridge's 1-based bar b.
//   The host Bars+Beats formatter (0x3435ca0) does not add it itself (static): the offset is applied by its callers.
struct PositionBarOffset { bool ok = false; const char* error = "not_read"; long long value = 0; };
struct PositionBarOffsetPin { uintptr_t rva; const unsigned char (&bytes)[14]; size_t n; };
static const PositionBarOffsetPin kPositionBarOffsetPins[] = {
  {0x28d51f0, ::compat_pins::tokens.k1048, 8},                                     // getter: [arrangement+0x110]
  {0x28d3985, ::compat_pins::tokens.k1049, 7},                                          // arrangement ctor stores the setup
  {0x28e1b38, ::compat_pins::tokens.k1050, 10},                           // setup ctor: vtable 0x60f2930
  {0x28e2b5b, ::compat_pins::tokens.k1051, 14},       // serializer: [+0xa8] "Bar Offset"
  {0x28283a2, ::compat_pins::tokens.k1052, 6},                                               // ruler copies [setup+0xa8]
  {0x60f2f10, ::compat_pins::tokens.k1053, 11},                     // "Bar Offset"
};
static constexpr uintptr_t kArrangementSetupVtableRva = 0x60f2930;
// Test seam: an offline test supplies the active MProject (the live bridge reads the activation registry).
static uintptr_t (*&positionBarOffsetProjectHook())() { static uintptr_t (*h)() = nullptr; return h; }
static PositionBarOffset positionBarOffsetRead() {
  PositionBarOffset r; const uintptr_t image = (uintptr_t)GetModuleHandleW(nullptr); auto h = (const unsigned char*)image;
  if (!h || !readableNative(h, 0x40)) { r.error = "main_module_unreadable"; return r; }
  uint32_t nt = 0, stamp = 0, size = 0; memcpy(&nt, h + 0x3c, 4);
  if (nt < 0x40 || nt > 0x1000 || !readableNative(h + nt, 0x58)) { r.error = "pe_identity_mismatch"; return r; }
  memcpy(&stamp, h + nt + 8, 4); memcpy(&size, h + nt + 0x50, 4);
  if (stamp != p0_native_pin_verify::ntTimestamp || size != p0_native_pin_verify::imageSize) { r.error = "pe_identity_mismatch"; return r; }
  for (const auto& p : kPositionBarOffsetPins)
    if (p.n > sizeof p.bytes || !readableNative(h + p.rva, p.n) ||  compat_pins::compare(h + p.rva, p.bytes, p.n)) { r.error = "bar_offset_pin_mismatch"; return r; }
  if (!project_path_native::profile(image)) { r.error = "project_arrangement_profile_mismatch"; return r; }
  uintptr_t project = 0;
  if (positionBarOffsetProjectHook()) project = positionBarOffsetProjectHook()();
  else { NativeProjectActivationRuntime runtime; const auto snap = runtime.snapshot(); if (!snap.available || snap.busy || snap.blocked) { r.error = "active_project_unavailable"; return r; } project = snap.activeObject; }
  uintptr_t arrangement = 0, setup = 0; int32_t v = 0;
  using namespace project_path_native;
  if (!project || !matchesPointer(project, 0, image + projectVtable)) { r.error = "active_project_type_mismatch"; return r; }
  if (!pointerAt(project, 0x180, arrangement) || !matchesPointer(arrangement, 0, image + arrangementVtable) || !matchesPointer(arrangement, 0x108, project)) { r.error = "arrangement_link_mismatch"; return r; }
  if (!pointerAt(arrangement, 0x110, setup) || !matchesPointer(setup, 0, image + kArrangementSetupVtableRva)) { r.error = "arrangement_setup_type_mismatch"; return r; }
  if (!nativeWindowContextRead(setup + 0xa8, &v, sizeof v)) { r.error = "bar_offset_unreadable"; return r; }
  r.ok = true; r.error = nullptr; r.value = v; return r;
}
// What the display strings assume: the project's value (read), the caller's (bar_offset=N overrides), or unknown.
struct PositionBarOffsetUse { bool known = false; long long value = 0; const char* source = "unknown"; PositionBarOffset project; bool callerGiven = false; long long caller = 0; };
static PositionBarOffsetUse positionBarOffsetUse(bool callerGiven, long long caller) {
  PositionBarOffsetUse u; u.project = positionBarOffsetRead(); u.callerGiven = callerGiven; u.caller = caller;
  if (callerGiven) { u.known = true; u.value = caller; u.source = "caller"; }
  else if (u.project.ok) { u.known = true; u.value = u.project.value; u.source = "project_setup"; }
  return u;
}
static std::string positionBarOffsetMember(const PositionBarOffsetUse& u) {
  std::string m = "\"bar_offset\":";
  if (u.known) { m += "{\"value\":" + std::to_string(u.value) + ",\"source\":\"" + u.source + "\",\"applied_to\":\"display bar numbers only (tick, bbt and b: inputs are offset-free)\"";
                 if (u.project.ok) m += ",\"project_setup_value\":" + std::to_string(u.project.value);
                 else m += std::string(",\"project_setup_read_error\":\"") + (u.project.error ? u.project.error : "unknown") + "\"";
                 m += ",\"meaning\":\"ruler bar = bar + bar_offset (inferred)\"}"; }
  else m += std::string("\"unknown\",\"display_assumes_bar_offset\":0,\"bar_offset_read_error\":\"") + (u.project.error ? u.project.error : "unknown") + "\"";
  return m;
}
static void positionEmitBarOffset(FILE* f, const PositionBarOffsetUse& u) { fputs(positionBarOffsetMember(u).c_str(), f); }
static void positionApplyBarOffset(position_wire::DisplayBbt& d, bool known, long long offset) { if (known && d.ok) d.bar += offset; }
static void positionApplyBarOffset(position_wire::DisplayBbt& d, const PositionBarOffsetUse& u) { positionApplyBarOffset(d, u.known, u.value); }
// query_positions_bars_beats:[bar_offset=<int>:]positions=<p>,<p>,...   p = t:<int> | <int>t | b:<bar>.<beat>[.<tick>] | s:<sec> | <sec>
// One tempo-map + signature read for the whole list. Rows carry the internal tick, the bridge bbt, Cubase's display
// string and its four fields, and the signature in force. Up to bridge_ceiling::kRequestItems positions.
static void formatPositionsBarsBeats(FILE* f, const char* argument) {
  const char* a = argument ? argument : "";
  bool offsetKnown = false; long long barOffset = 0;
  if (!strncmp(a, "bar_offset=", 11)) {   // build 54.1: the caller's Project Setup Bar Offset
    const char* p = a + 11; char* e = nullptr; const long long v = strtoll(p, &e, 10);
    if (e == p || !e || *e != ':' || v < -1000000 || v > 1000000) { controlError(f, "bar_offset_must_be_an_integer_then_colon"); return; }
    offsetKnown = true; barOffset = v; a = e + 1;
  }
  if (strncmp(a, "positions=", 10)) { controlError(f, "positions_required"); return; }
  a += 10;
  PositionBarOffsetUse barUse;   // build 55: the project's Bar Offset, read live (caller's overrides)
  std::vector<std::string> items;
  try { const char* p = a; while (*p) { const char* q = p; while (*q && *q != ',' && *q != ';') ++q; items.emplace_back(p, q - p); p = *q ? q + 1 : q; } }
  catch (...) { controlError(f, "positions_allocation_failed"); return; }
  if (items.empty()) { controlError(f, "positions_required"); return; }
  if (items.size() > (size_t)bridge_ceiling::kRequestItems) { controlError(f, "positions_exceed_bridge_item_ceiling"); return; }
  PositionTimeline t; auto readTimeline = [&] { t = positionTimelineRead(); };   // host reads under the build-54 SEH guard
  if (!nativeGuardedWindow(readTimeline, "query_positions_bars_beats_timeline")) { t = PositionTimeline{}; t.error = "host_fault_reading_tempo_map"; }
  const auto d = positionDisplayResolutionRead();
  { auto readBar = [&] { barUse = positionBarOffsetUse(offsetKnown, barOffset); };
    if (!nativeGuardedWindow(readBar, "query_positions_bar_offset")) { barUse = PositionBarOffsetUse{}; barUse.callerGiven = offsetKnown; barUse.project.error = "host_fault_reading_bar_offset";
      if (offsetKnown) { barUse.known = true; barUse.value = barOffset; barUse.source = "caller"; } } }
  fputs("\"ok\":true,\"read_only\":true,\"operation\":\"query_positions_bars_beats\",", f);
  positionEmitDisplayResolution(f, d);
  fputc(',', f); positionEmitBarOffset(f, barUse);
  fprintf(f, ",\"tempo_map\":%s,\"signature_list\":%s,\"rows\":[", t.ok ? "true" : "false", t.meterOk ? "true" : "false");
  int refused = 0;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) fputc(',', f);
    fputs("{\"input\":", f); jsonString(f, items[i].c_str());
    position_wire::Pos p; const char* why = nullptr; double tick = NAN;
    if (!position_wire::parse(items[i], p) || !positionToTick(t, p, tick, &why)) {
      ++refused; fprintf(f, ",\"ok\":false,\"error\":\"%s\"}", why ? why : "malformed_position"); continue;
    }
    fputs(",\"ok\":true,", f);
    const double seconds = t.ok ? t.toSeconds(tick) : NAN;
    position_wire::emit(f, "position", tick, t.meterOk ? &t.meter : nullptr, seconds, t.ok);
    auto disp = d.ok && t.meterOk ? position_wire::tickToDisplay(t.meter, tick, d.displayPpq) : position_wire::DisplayBbt{};
    positionApplyBarOffset(disp, barUse);
    fputs(",\"display\":", f); position_wire::emitDisplay(f, disp);
    if (disp.ok) fprintf(f, ",\"bar\":%lld,\"beat\":%lld,\"sixteenth\":%lld,\"display_tick\":%lld", disp.bar, disp.beat, disp.sixteenth, disp.tick);
    else fprintf(f, ",\"display_error\":\"%s\"", !d.ok ? (d.error ? d.error : "display_resolution_unavailable") : !t.meterOk ? "complete_time_signature_list_required" : "position_before_project_origin");
    fputs(",\"signature\":", f); positionEmitSigFor(f, t.meter, tick);
    fputc('}', f);
  }
  fprintf(f, "],\"count\":%zu,\"refused\":%d,\"signature_events\":[", items.size(), refused);
  // signature / tempo family read-back: every signature event with its tick, its 1-based bar and its display string
  if (t.meterOk) for (size_t i = 0; i < t.meter.sigs.size(); ++i) {
    const auto& e = t.meter.sigs[i]; if (i) fputc(',', f);
    fprintf(f, "{\"bar\":%lld,\"tick\":%lld,\"signature\":\"%d/%d\",\"seconds\":", e.bar + 1, e.start, e.num, e.den);
    const double s = t.ok ? t.toSeconds((double)e.start) : NAN; if (std::isfinite(s)) fprintf(f, "%.17g", s); else fputs("null", f);
    auto sd = d.ok ? position_wire::tickToDisplay(t.meter, (double)e.start, d.displayPpq) : position_wire::DisplayBbt{}; positionApplyBarOffset(sd, barUse);
    fputs(",\"display\":", f); position_wire::emitDisplay(f, sd);
    fputc('}', f);
  }
  fputs("],\"formatter\":\"bridge mirror of the host Bars+Beats formatter (TTimeValue 0x3435ca0): bar/beat from the project "
        "signature list, sixteenth=trunc(floor(rem)/120)+1, tick=trunc(fmod(rem*displayPpq/480, displayPpq/4)), position nudged "
        "0.001 display tick\",\"host_formatter_called\":false,\"project_touched\":false}", f);   // build 55: closed
}
// ---- item 3: reply tick read-back (bridge-wide, after the op) -----------------------------------------------------------
// Families whose replies carry project-timeline positions in SECONDS: Parts, audio events, markers / cycle markers,
// transport (cursor, locators, selection range), export / render ranges. Every whitelisted numeric member
// (position_wire::replySecondsPositionKey, per family since 54.1) gets its tick, bbt and Cubase display string, mapped through the verified
// tempo mapper once per reply. Lengths, offsets and fades are never converted (no key for them in the whitelist).
static const char* positionReadbackFamily(const char* op) {
  struct F { const char* prefix; const char* family; };
  static const F fams[] = {
    {"inspect_midi_part_geometry", "parts"}, {"edit_midi_part_geometry", "parts"}, {"move_midi_parts", "parts"}, {"split_midi_part", "parts"},
    {"create_midi_part", "parts"}, {"preview_create_midi_part", "parts"}, {"size_midi_parts", "parts"}, {"slip_midi_parts", "parts"},
    {"inspect_project_part_selection", "parts"}, {"inspect_project_repeat_parts", "parts"}, {"glue_midi_parts", "parts"},
    {"inspect_audio_event", "audio_events"}, {"edit_audio_event", "audio_events"}, {"split_audio_event", "audio_events"},
    {"duplicate_audio_event", "audio_events"}, {"inspect_audio_events_all", "audio_events"}, {"delete_audio_events", "audio_events"},
    {"inspect_marker_tracks", "markers"}, {"create_marker", "markers"}, {"edit_marker", "markers"}, {"inspect_markers", "markers"},
    {"inspect_cycle_markers", "markers"}, {"cycle_marker_create", "markers"}, {"marker_create", "markers"},
    {"inspect_native_transport_positions", "transport"}, {"set_transport_position", "transport"}, {"set_transport_locators", "transport"},
    {"inspect_selection_range", "transport"}, {"select_range", "transport"}, {"transport_status", "transport"},
    {"preview_semantic_mixdown_native_range", "export_ranges"}, {"apply_semantic_mixdown_native_range", "export_ranges"},
    {"set_semantic_mixdown_filename_range", "export_ranges"}, {"start_headless_audio_export", "export_ranges"},
    {"start_render_in_place", "export_ranges"},
    // build 55 (Round 22 item 2): tempo / signature nodes -- native-tick members read back as seconds / bbt / display
    {"edit_tempo_node", "tempo"}, {"add_tempo_node", "tempo"}, {"delete_tempo_node", "tempo"}, {"set_tempo", "tempo"},
    {"set_fixed_tempo", "tempo"}, {"edit_midi_tempo_curve_type", "tempo"}, {"undo_tempo_edit", "tempo"}, {"undo_tempo_change", "tempo"},
    {"add_time_signature_event", "signatures"}, {"edit_time_signature_event", "signatures"}, {"delete_time_signature_event", "signatures"},
    {"undo_time_signature_edit", "signatures"},
  };
  if (!op) return nullptr;
  for (const auto& x : fams) { const size_t n = strlen(x.prefix); if (!strncmp(op, x.prefix, n) && (!op[n] || op[n] == ':' || op[n] == '_')) return x.family; }
  return nullptr;
}
static bool positionPartTimeBase(uintptr_t partId, int& type, const char** why);   // build 55: midi-part-tick.inc
static const char* track_time_base_name(int type) { return type == 0 ? "musical" : type == 1 ? "linear" : ""; }
static void positionReplyTickReadback(FILE* f, const char* op) {
  const char* family = positionReadbackFamily(op); if (!family || !f) return;
  if (fflush(f)) return; const long end = ftell(f);
  if (end <= 2 || end > (long)bridge_ceiling::kWireBytes || fseek(f, 0, SEEK_SET)) { fseek(f, 0, SEEK_END); return; }
  std::string text, m;
  std::vector<position_wire::ReplyField> fields; bool truncated = false, topOk = false;
  try {
    text.assign((size_t)end, '\0'); const size_t got = fread(&text[0], 1, (size_t)end, f); fseek(f, 0, SEEK_END);
    if (got != (size_t)end) return;
    const size_t cap = (size_t)bridge_ceiling::kRequestItems;
    if (!position_wire::scanReplyPositions(text, fields, cap, truncated, topOk, family) || !topOk || fields.empty()) return;
  } catch (...) { fseek(f, 0, SEEK_END); return; }
  bool built = false; std::map<std::string, std::string> timeBases;
  auto work = [&] {   // host calls (tempo mapper, pinned image reads) under the build-54 SEH guard
   try {
    char b0[160];
    const auto t = positionTimelineRead(); const auto d = positionDisplayResolutionRead(); const auto barUse = positionBarOffsetUse(false, 0);
    m = ",\"tick_readback\":{\"family\":\""; m += family; m += "\",\"tempo_map\":"; m += t.ok ? "true" : "false";
    m += ",\"display_ppq\":"; { char b[48]; snprintf(b, sizeof b, d.ok ? "%.17g" : "null", d.displayPpq); m += b; }
    m += ",\"fields\":[";
    for (size_t i = 0; i < fields.size(); ++i) {
      const auto& x = fields[i]; if (i) m += ',';
      m += "{\"path\":\""; for (char c : x.path) { if (c == '"' || c == '\\') m += '\\'; m += c; } m += "\"";
      if (!x.ref.empty()) { m += ",\"item_ref\":\""; for (char c : x.ref) { if (c == '"' || c == '\\') m += '\\'; m += c; } m += "\""; }
      char b[96];
      if (x.tick) {   // build 55: a native-tick member (tempo / signature node): its seconds through the verified mapper
        const double sec = t.ok && std::isfinite(x.value) ? t.toSeconds(x.value) : NAN;
        if (std::isfinite(sec)) snprintf(b, sizeof b, ",\"member_unit\":\"tick\",\"seconds\":%.17g", sec); else snprintf(b, sizeof b, ",\"member_unit\":\"tick\",\"seconds\":null");
        m += b;
      } else { snprintf(b, sizeof b, ",\"seconds\":%.17g", x.value); m += b; }
      const double tick = x.tick ? x.value : t.ok ? t.toTick(x.value) : NAN;
      if (!x.ref.empty() && !strcmp(family, "parts")) {   // build 55: the Part's track time base (owner container Domain.Type)
        auto at = timeBases.find(x.ref);
        if (at == timeBases.end() && timeBases.size() < 64) {
          unsigned long long id = 0; const char* why = "part_reference_not_hex"; int type = -1; bool ok = false;
          if (x.ref.size() <= 16 && std::all_of(x.ref.begin(), x.ref.end(), [](char c) { return isxdigit((unsigned char)c) != 0; })) { id = strtoull(x.ref.c_str(), nullptr, 16); ok = positionPartTimeBase((uintptr_t)id, type, &why); }
          at = timeBases.emplace(x.ref, ok ? std::string(track_time_base_name(type)) : std::string("!") + why).first;
        }
        if (at != timeBases.end()) {
          if (at->second.empty() || at->second[0] != '!') { m += ",\"time_base\":"; m += at->second.empty() ? std::string("null") : "\"" + at->second + "\""; }
          else { m += ",\"time_base\":null,\"time_base_error\":\""; m += at->second.substr(1); m += "\""; }
        }
      }
      if (!std::isfinite(tick)) { m += ",\"tick\":null}"; continue; }
      const double nearest = std::nearbyint(tick); const bool onTick = std::fabs(tick - nearest) <= 1e-6;
      if (onTick) snprintf(b, sizeof b, ",\"tick\":%.0f", nearest); else snprintf(b, sizeof b, ",\"tick\":%.17g,\"sub_tick\":true", tick); m += b;
      const auto bb = t.meterOk ? position_wire::tickToBarsBeats(t.meter, tick) : position_wire::Bbt{};
      if (bb.ok) { if (position_wire::integralTick(bb.sub)) snprintf(b, sizeof b, ",\"bbt\":\"%lld.%lld.%lld\"", bb.bar, bb.beat, (long long)bb.sub); else snprintf(b, sizeof b, ",\"bbt\":\"%lld.%lld.%.6f\"", bb.bar, bb.beat, bb.sub); m += b; }
      auto dd = d.ok && t.meterOk ? position_wire::tickToDisplay(t.meter, tick, d.displayPpq) : position_wire::DisplayBbt{}; positionApplyBarOffset(dd, barUse);
      if (dd.ok) { snprintf(b, sizeof b, ",\"display\":\"%lld.%lld.%lld.%lld\"", dd.bar, dd.beat, dd.sixteenth, dd.tick); m += b; }
      m += '}';
    }
    m += "],\"truncated\":"; m += truncated ? "true" : "false";
    m += ','; m += positionBarOffsetMember(barUse);   // build 55: Project Setup Bar Offset read live
    m += ",\"time_base\":\"per_field\",\"time_base_note\":\"build 55: parts-family fields carry the Part's track time base (owner container "
         "Domain.Type: musical/linear) when their object names the Part (part_id/id); other families: not read\","
         "\"basis\":\"reply members named as project-timeline positions in seconds (tempo/signature families: native ticks)\"";
    const auto& ws = positionWireState();
    const auto native = ws.rewritten || (strcmp(family, "tempo") && strcmp(family, "signatures")) ? std::vector<position_wire::RequestedTick>() : position_wire::requestedNativeTicks(op);
    const auto& requested = ws.rewritten ? ws.requested : native;
    if (!requested.empty()) {   // build 55: the write verified IN TICKS (rewritten <n>t / b: input, or a native project_tick)
      const auto checks = position_wire::verifyTicks(requested, fields, [&](const position_wire::ReplyField& x) { return x.tick ? x.value : t.ok ? t.toTick(x.value) : NAN; });
      bool all = true, any = false; m += ",\"tick_verification\":{\"requested\":[";
      for (size_t i = 0; i < checks.size(); ++i) {
        const auto& c = checks[i]; if (i) m += ','; all = all && c.exact; any = any || c.matched;
        snprintf(b0, sizeof b0, "{\"key\":\"%s\",\"requested_tick\":%.17g,\"match_basis\":\"%s\",", c.key.size() < 40 ? c.key.c_str() : "?", c.requested, c.basis); m += b0;
        if (c.matched) { m += "\"matched_path\":\""; for (char ch : c.path) { if (ch == '"' || ch == '\\') m += '\\'; m += ch; } snprintf(b0, sizeof b0, "\",\"readback_tick\":%.17g,\"exact\":%s}", c.readback, c.exact ? "true" : "false"); m += b0; }
        else m += "\"matched_path\":null,\"readback_tick\":null,\"exact\":false}";
      }
      m += "],\"all_exact\":"; m += all ? "true" : "false";
      m += ",\"basis\":\"each requested tick vs the tempo-map tick of the reply member naming the same position OF THE SAME ITEM (match_basis: item_ref = the object the request names, item_order = k-th request of a key vs k-th member, single_item); pre-write members (before/original/previous) never count; ok is not changed\"}";
    }
    m += "}";
    built = true;
   } catch (...) { built = false; }
  };
  if (!nativeGuardedWindow(work, "tick_readback") || !built) { fseek(f, 0, SEEK_END); return; }
  if (fseek(f, -1, SEEK_END)) { fseek(f, 0, SEEK_END); return; }
  const int c = fgetc(f); if (c != '}' || fseek(f, -1, SEEK_END)) { fseek(f, 0, SEEK_END); return; }
  fputs(m.c_str(), f); fputc('}', f);
}
