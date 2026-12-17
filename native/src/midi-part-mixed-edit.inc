#pragma once
// Build 51: edit_midi_part_events -- "select a lot, change it, done". Any number of mixed rows on ONE Part:
// insert Note/CC, delete, move, length, velocity, CC value, pitch/controller number, channel, release.
// Budget (asserted offline with the host-call model): 2 whole-Part walks (before + after) + one stage call per row.
//   pre-write:  rows parsed and resolved to native ticks; every target exists in the fresh walk; inserted events are
//               built detached and their STORED ticks must equal the request before they are added (refusal otherwise)
//   precommit:  targeted (no third walk): every target's stored block unchanged, History top unchanged, mode 0
//   commit:     ONE submit -> ONE History entry
//   verify:     after walk compared in ONE pass with the expected state in the tick domain (midi_tick::verify)
//   no partial write: an unverified result that the bridge owns is undone at once (Cubase Undo) and re-read
#include "midi-part-tick.inc"
namespace midi_part_events {
using namespace midi_tick;
struct Receipt { bool valid = false; uintptr_t project = 0, history = 0, entry = 0, previous = 0, part = 0; wchar_t label[256] = {}; Frame before, after; };
static Receipt receipt;
// 52.1: a caller (the routed legacy batch) may append its own top-level keys to the reply; called once, then cleared.
static std::function<void(FILE*, bool submitted, bool ok)> replyTail;
static void emitTail(FILE* f, bool submitted, bool ok) { if (replyTail) { auto tail = std::move(replyTail); replyTail = nullptr; tail(f, submitted, ok); } }
static unsigned long long serial = 0;
// Build 53 (Round 19 LOW): every receipt gets its own serial, so ownership never rests on a History entry ADDRESS (a
// consumed receipt's entry can be freed and the address reused by a later edit). A consumed receipt calls the hook,
// which clears the routed-legacy flag.
static unsigned long long receiptSerial = 0;
static void (*receiptConsumedHook)() = nullptr;
static bool pending() { return receipt.valid; }
static void clear() { const bool had = receipt.valid; receipt.valid = false; receipt.before.rows.clear(); receipt.after.rows.clear(); if (had && receiptConsumedHook) receiptConsumedHook(); }
static void retain(FILE* f) { const bool had = receipt.valid; clear(); fprintf(f, "\"ok\":true,\"retained\":%s,\"project_touched\":false}", had ? "true" : "false"); }
using Set = Result (*)(void*, void*, int, void*); using Time = Result (*)(void*, void*, double, void*); using Add = Result (*)(void*, void*, void*);
using Lookup = Result (*)(void*, const unsigned char*, void**); using Mode = Result (*)(void*, int); using Entry = void* (*)(void*); using Flag = bool (*)(void*);
// Detached insert, initialised before Add (no History of its own); the decoded stored block becomes the expectation.
static const char* stageInsert(const Resolved& e, BridgeUnknown* partContext, BridgeUnknown* edit, const unsigned char* h, const midi_part_tick::PartTime& pt, Row& expected) {
  static const unsigned char ccUID[16] = {0x28, 0xd5, 0xfd, 0xfd, 0xac, 0x39, 0x21, 0x47, 0x8a, 0xe5, 0x61, 0xe2, 0xfc, 0xf7, 0xff, 0x81};
  const bool note = e.op == Op::InsertNote; BridgeUnknown* typed = nullptr; BridgeUnknown* view = nullptr; auto& c = calls();
  struct Rel { BridgeUnknown*& t; BridgeUnknown*& v; ~Rel() { if (v) v->release(); if (t) t->release(); } } rel{typed, view};
  ++c.stage; if (slot<Lookup>(liveBroker, 3)(liveBroker, note ? midiProbeNoteID : ccUID, (void**)&typed) != OK || !typed) return "detached_event_factory_unavailable";
  void* vt = nullptr; if (!nativePointerAt(typed, 0, &vt) || vt != h + (note ? 0x5f3bdd0 : 0x5f3d550)) return "detached_typed_event_profile_mismatch";
  ++c.query; if (typed->query(genericEventID, (void**)&view) != OK || !view) return "detached_event_generic_qi_failed";
  if (e.ch >= 0) { void* fn = nullptr; if (!nativePointerAt(vt, 5 * 8, &fn) || fn != h + 0x1bb19f0) return "detached_channel_setter_profile_mismatch"; ++c.stage; if (((Set)fn)(typed, nullptr, e.ch, nullptr) != OK) return "detached_event_channel_init_rejected"; }
  c.stage += 2; if (slot<Set>(typed, 7)(typed, nullptr, e.a, nullptr) != OK || slot<Set>(typed, 9)(typed, nullptr, e.b, nullptr) != OK) return "detached_event_value_init_rejected";
  double startS = 0, endS = 0; int probes = 0; bool exact = false;   // a tick the tempo map cannot hit exactly gets the nearest seconds (~1e-12 tick)
  auto toS = [&](double n) { return midi_part_tick::mapSeconds(h, pt.map, n); }; auto toN = [&](double s) { return midi_part_tick::mapTick(h, pt.map, s); };
  if (!position_wire::nearestSeconds(pt.origin + e.local, toS, toN, startS, probes, exact)) return "insert_start_tick_has_no_seconds_value";
  ++c.stage; if (slot<Time>(view, 21)(view, partContext, startS, nullptr) != OK) return "detached_event_start_init_rejected";
  if (note) { if (!position_wire::nearestSeconds(pt.origin + e.local + e.length, toS, toN, endS, probes, exact)) return "insert_end_tick_has_no_seconds_value";
    ++c.stage; if (slot<Time>(view, 23)(view, partContext, endS - startS, nullptr) != OK) return "detached_note_length_init_rejected"; }
  if (note && e.rel >= 0) { void* gt = nullptr; auto* block = (unsigned char*)view - 0x20; if (!midiNoteReleaseCommandBinary(h) || !nativePointerAt(view, 0, &gt) || gt != h + 0x5f3bcc8 || !readableNative(block, 0xf0)) return "detached_note_release_profile_mismatch";
    const double v = encode7(e.rel); const unsigned char b = (unsigned char)e.rel; memcpy(block + 0xe8, &v, 8); memcpy(block + 0x70, &b, 1); }
  midi_part_tick::Source probe; probe.h = h; Row got; got.id = (uintptr_t)view;
  if (!probe.decode(view, got)) return "detached_event_readback_failed";
  if (!tickEq(got.local, e.local) || (note && !tickEq(got.length, e.length))) return "detached_event_stored_ticks_differ_from_request";   // > kTickNoise
  if (got.word != (uint16_t)e.a || !bitsEq(got.norm, encode7(e.b)) || (e.ch >= 0 && got.channel != e.ch) || (note && e.rel >= 0 && got.releaseByte != e.rel)) return "detached_event_payload_differs_from_request";
  if (!midiNoteTimeEditModeZero(edit, h)) return "aggregate_mode_changed_before_add";
  ++c.stage; if (slot<Add>(edit, 5)(edit, partContext, typed) != OK) return "existing_part_add_rejected";
  typed = nullptr;   // the host insert command owns the factory reference now
  got.id = 0; expected = got; return nullptr;
}
// Build 53: Program / Aftertouch / Pitch Bend / Poly Pressure inserts on the engine. Construction is the proven legacy
// family insert (midi-family-existing-insert.inc, live d52 step 6): the class's own registered factory function (pinned
// prologue `mov ecx,0xa8`), channel through typed slot 5, the value through typed slot 7 / 9 or (Pitch Bend) the
// property setter kind 5, start through generic slot 21 -- all on the detached object, before Add. The decoded detached
// event must then carry exactly the requested kind, channel, value and stored tick, or nothing is added.
struct FamilyInsertPin { uint8_t kind; size_t factory, primary, typed; const unsigned char* prologue; size_t prologueSize; };
static constexpr const auto& kFamilyFactoryPrologue = ::compat_pins::tokens.k391;               // sub rsp,28h; mov ecx,0A8h
static constexpr const auto& kPressureFactoryPrologue = ::compat_pins::tokens.k392;  // push rbx; sub rsp,20h; mov ecx,0A8h
static const FamilyInsertPin kFamilyInsertPins[] = {
  {Program, 0x1bbcf20, 0x5f3cab8, 0x5f3cf90, kFamilyFactoryPrologue, sizeof kFamilyFactoryPrologue},
  {Pressure, 0x1bbcdd0, 0x5f3c4f8, 0x5f3c9d0, kPressureFactoryPrologue, sizeof kPressureFactoryPrologue},
  {PitchBend, 0x1bbcea0, 0x5f3d638, 0x5f3db10, kFamilyFactoryPrologue, sizeof kFamilyFactoryPrologue},
  {PolyPressure, 0x1bbcee0, 0x5f3bf38, 0x5f3c410, kFamilyFactoryPrologue, sizeof kFamilyFactoryPrologue}};
static const FamilyInsertPin* familyInsertPin(uint8_t kind) { for (const auto& p : kFamilyInsertPins) if (p.kind == kind) return &p; return nullptr; }
static const char* stageInsertFamily(const Resolved& e, BridgeUnknown* partContext, BridgeUnknown* edit, const unsigned char* h, const midi_part_tick::PartTime& pt, Row& expected) {
  const FamilyInsertPin* pin = familyInsertPin(e.kind); if (!pin) return "insert_family_kind_invalid";
  if (!midi_part_tick::codeIs(h, pin->factory, pin->prologue, pin->prologueSize)) return "family_factory_profile_mismatch";
  using Factory = BridgeUnknown* (*)(); using Set = Result (*)(void*, void*, int, void*); using Time = Result (*)(void*, void*, double, void*); using Add = Result (*)(void*, void*, void*);
  auto& c = calls(); BridgeUnknown *created = nullptr, *typed = nullptr, *view = nullptr;
  struct Rel { BridgeUnknown*& t; BridgeUnknown*& v; ~Rel() { if (v) v->release(); if (t) t->release(); } } rel{typed, view};
  ++c.stage; created = ((Factory)(h + pin->factory))(); if (!created) return "family_detached_factory_failed";
  void* vt = nullptr; if (!nativePointerAt(created, 0, &vt) || vt != h + pin->primary) return "family_factory_returned_unrecognized_primary_preserved_unknown";   // never call an unknown release slot
  unsigned char iid[16]; if (!readableNative(h + 0x75f8ba0, 16)) { created->release(); return "family_typed_iid_unreadable"; } memcpy(iid, h + 0x75f8ba0, 16);
  c.query += 2; const bool qi = created->query(genericEventID, (void**)&view) == OK && view && created->query(iid, (void**)&typed) == OK && typed; created->release(); created = nullptr;
  if (!qi) return "family_detached_QI_failed";
  void* tvt = nullptr; if ((uintptr_t)typed != (uintptr_t)view + 0x20 || !nativePointerAt(typed, 0, &tvt) || tvt != h + pin->typed) return "exact_detached_family_interfaces_required";
  void *chFn = nullptr, *wordFn = nullptr, *valueFn = nullptr;
  if (!nativePointerAt(tvt, 5 * 8, &chFn) || chFn != h + 0x1bb19f0 || !nativePointerAt(tvt, 7 * 8, &wordFn) || wordFn != h + 0x1bb1b80 || !nativePointerAt(tvt, 9 * 8, &valueFn) || valueFn != h + 0x1bb1d10) return "detached_family_setter_profile_mismatch";
  const int channel = e.ch < 0 ? 0 : e.ch;
  ++c.stage; if (((Set)chFn)(typed, nullptr, channel, nullptr) != OK) return "detached_family_channel_init_failed";
  if (e.kind == Program) { ++c.stage; if (((Set)wordFn)(typed, nullptr, e.a, nullptr) != OK) return "detached_program_init_failed"; }
  else if (e.kind == Pressure) { ++c.stage; if (((Set)valueFn)(typed, nullptr, e.a, nullptr) != OK) return "detached_pressure_init_failed"; }
  else if (e.kind == PolyPressure) { c.stage += 2; if (((Set)wordFn)(typed, nullptr, e.a, nullptr) != OK || ((Set)valueFn)(typed, nullptr, e.b, nullptr) != OK) return "detached_poly_key_pressure_init_failed"; }
  else {   // Pitch Bend: the property setter kind 5 writes the newly factory-owned detached payload (legacy-proven)
    auto* main = (unsigned char*)((uintptr_t)view - 0x20); void *pv = nullptr, *setter = nullptr;
    if (!nativePointerAt(main, 0x48, &pv) || pv != h + 0x5f3db70 || !nativePointerAt(pv, 16, &setter) || setter != h + 0x1baf690 || !midi_part_tick::codeIs(h, 0x1baf690, setWrapBytes, sizeof(setWrapBytes))) return "detached_PB_property_profile_required";
    const double value = midiPitchBend14Normalized(e.a); using Property = void (*)(void*, int, const double*); ++c.stage; ((Property)setter)(main + 0x48, 5, &value);
  }
  double startS = 0; int probes = 0; bool exact = false;
  auto toS = [&](double n) { return midi_part_tick::mapSeconds(h, pt.map, n); }; auto toN = [&](double s) { return midi_part_tick::mapTick(h, pt.map, s); };
  if (!position_wire::nearestSeconds(pt.origin + e.local, toS, toN, startS, probes, exact)) return "insert_start_tick_has_no_seconds_value";
  ++c.stage; if (slot<Time>(view, 21)(view, partContext, startS, nullptr) != OK) return "detached_family_start_init_rejected";
  midi_part_tick::Source probe; probe.h = h; Row got; got.id = (uintptr_t)view;
  if (!probe.decode(view, got)) return "detached_event_readback_failed";
  if (got.kind != e.kind || !tickEq(got.local, e.local)) return "detached_event_stored_ticks_differ_from_request";
  bool payload = got.channel == channel;
  if (e.kind == Program) payload = payload && got.word == (uint16_t)e.a;
  else if (e.kind == Pressure) payload = payload && bitsEq(got.norm, encode7(e.a));
  else if (e.kind == PolyPressure) payload = payload && got.word == (uint16_t)e.a && bitsEq(got.norm, encode7(e.b));
  else payload = payload && bitsEq(got.norm, encode14(e.a));
  if (!payload) return "detached_event_payload_differs_from_request";
  if (!midiNoteTimeEditModeZero(edit, h)) return "aggregate_mode_changed_before_add";
  ++c.stage; if (slot<Add>(edit, 5)(edit, partContext, typed) != OK) return "existing_part_add_rejected";
  typed = nullptr;   // the host insert command owns the typed reference now
  got.id = 0; expected = got; return nullptr;
}
static const char* stageExisting(const std::vector<const Resolved*>& rows, const Row& before, BridgeUnknown* partContext, BridgeUnknown* edit, const unsigned char* h, const midi_part_tick::PartTime& pt) {
  auto& c = calls(); BridgeUnknown* ev = nullptr; ++c.query;
  if (((BridgeUnknown*)before.id)->query(genericEventID, (void**)&ev) != OK || !ev || (uintptr_t)ev != before.id) { if (ev) ev->release(); return "target_generic_identity_changed"; }
  struct Rel { BridgeUnknown* e; ~Rel() { e->release(); } } rel{ev};
  int famChannel = -1; const Resolved *move = nullptr, *len = nullptr; MidiEventValueChange value; MidiControllerChange ctl; bool anyValue = false, anyCtl = false;
  MidiFamilyPhysicalChange phys; bool anyPhys = false; int pressure = -1, bend = -1;   // build 52 (d50 item 5): family values
  auto toS = [&](double n) { return midi_part_tick::mapSeconds(h, pt.map, n); }; auto toN = [&](double s) { return midi_part_tick::mapTick(h, pt.map, s); };
  for (auto* r : rows) {
    switch (r->op) {
      case Op::Delete: ++c.stage; if (!stageExistingDelete(edit, partContext, ev, h)) return "delete_stage_rejected"; return nullptr;
      case Op::Move: move = r; break;
      case Op::Length: len = r; break;
      case Op::Velocity: value.velocity = true; value.velocityValue = r->a; anyValue = true; break;
      case Op::Value:
        if (before.kind == CC) { ctl.value = true; ctl.valueValue = r->a; anyCtl = true; }
        else if (before.kind == Program) { phys.word = true; phys.wordValue = r->a; anyPhys = true; }
        else if (before.kind == PolyPressure) { phys.value7 = true; phys.value7Value = r->a; anyPhys = true; }
        else if (before.kind == Pressure) pressure = r->a;
        else if (before.kind == PitchBend) bend = r->a;
        else return "value_requires_cc_program_pressure_poly_or_pitch_bend";
        break;
      case Op::Number: if (before.kind == Note) { value.pitch = true; value.pitchValue = r->a; anyValue = true; } else if (before.kind == PolyPressure) { phys.word = true; phys.wordValue = r->a; anyPhys = true; } else { ctl.number = true; ctl.numberValue = r->a; anyCtl = true; } break;
      case Op::Channel: if (before.kind != Note && before.kind != CC) { famChannel = r->ch; break; }   // build 52: family channel joins the family stage
        { const char* err = nullptr; ++c.stage; if (!stageMidiEventChannel(ev, partContext, edit, h, r->ch, &err)) return err ? err : "channel_stage_rejected"; break; }
      case Op::Release: { const char* err = nullptr; ++c.stage; if (!stageMidiNoteReleaseNormalized(ev, partContext, edit, h, encode7(r->rel), &err)) return err ? err : "release_stage_rejected"; break; }
      default: return "unexpected_row_operation";
    }
  }
  if (move || len) {
    int probes = 0; bool exact = false; double startS = 0, endS = 0; const double start = pt.origin + (move ? move->local : before.local);
    if (!position_wire::nearestSeconds(start, toS, toN, startS, probes, exact)) return "start_tick_has_no_seconds_value";
    if (before.kind == Note) {
      const bool setLen = len != nullptr; if (setLen && !position_wire::nearestSeconds(start + len->length, toS, toN, endS, probes, exact)) return "end_tick_has_no_seconds_value";
      ++c.stage; auto st = stageMidiExistingNoteTime(ev, partContext, edit, h, move != nullptr, startS, setLen, endS - startS); if (st.error) return st.error;
    } else if (before.kind == CC) { if (len) return "length_requires_note"; ctl.start = true; ctl.startSeconds = startS; anyCtl = true; }
    else if (before.kind >= Program && before.kind <= SysEx) {   // build 52: program / pressure / pitch bend / poly / SysEx start
      if (len) return "length_requires_note"; const char* err = nullptr; ++c.stage;
      if (!midi_family_fields::stage(ev, partContext, edit, h, before.kind, famChannel >= 0, famChannel < 0 ? 0 : famChannel, true, startS, &err)) return err ? err : "family_start_stage_rejected";
      famChannel = -2;   // staged together
    } else return "move_supports_note_cc_family_sysex";
  }
  if (famChannel >= 0) { const char* err = nullptr; ++c.stage; if (!midi_family_fields::stage(ev, partContext, edit, h, before.kind, true, famChannel, false, 0, &err)) return err ? err : "family_channel_stage_rejected"; }
  if (anyValue) { ++c.stage; auto st = stageMidiExistingEventValue(ev, partContext, edit, h, value); if (st.error) return st.error; }
  if (anyCtl) { ++c.stage; auto st = stageMidiControllerChanges(ev, partContext, edit, h, ctl); if (st.error) return st.error; }
  if (anyPhys) { ++c.stage; auto st = stageMidiFamilyPhysicalFields(ev, partContext, edit, h, phys); if (st.error) return st.error; }
  if (pressure >= 0) { const char* err = nullptr; ++c.stage; if (!stageMidiChannelPressure7(ev, partContext, edit, h, pressure, &err)) return err ? err : "channel_pressure_stage_rejected"; }
  if (bend >= 0) { const char* err = nullptr; ++c.stage; if (!stageMidiPitchBend14(ev, partContext, edit, h, bend, &err)) return err ? err : "pitch_bend_stage_rejected"; }
  return nullptr;
}
// Build 53 (owner: a 2,000-event edit well under 1 s, flat over session age): where the time goes, per phase -- wall
// time (QPC) and the VirtualQuery calls / region-cache hits / VirtualQuery time inside that phase. VirtualQuery is the
// one host-independent cost that grows with session age (~30 us early, ~170 us late: deploy-24 measurement); every
// other step is a fixed number of host calls (host_calls).
struct EditProfile {
  struct Mark { unsigned long long us = 0, vq = 0, hits = 0, vqTicks = 0; };
  struct Phase { const char* name; Mark a, b; };
  static Mark now() { Mark m; m.us = bridge_edit::nowUs(); m.vq = nativeVirtualQueryCount; m.hits = nativeVirtualQueryHits; m.vqTicks = nativeVirtualQueryTicks; return m; }
  std::vector<Phase> phases; Mark start = now(), last = start;
  void lap(const char* name) { const Mark m = now(); try { phases.push_back({name, last, m}); } catch (...) {} last = m; }
  void emit(FILE* f) const {
    LARGE_INTEGER fq{}; QueryPerformanceFrequency(&fq); const double perUs = fq.QuadPart ? (double)fq.QuadPart / 1e6 : 1.0; const Mark end = now();
    fprintf(f, "\"profile\":{\"total_us\":%llu,\"virtual_query_calls\":%llu,\"region_cache_hits\":%llu,\"virtual_query_us\":%.0f,\"phases\":[", end.us - start.us, end.vq - start.vq, end.hits - start.hits, (double)(end.vqTicks - start.vqTicks) / perUs);
    for (size_t i = 0; i < phases.size(); ++i) { const auto& p = phases[i];
      fprintf(f, "%s{\"phase\":\"%s\",\"us\":%llu,\"virtual_query_calls\":%llu,\"region_cache_hits\":%llu,\"virtual_query_us\":%.0f}", i ? "," : "", p.name, p.b.us - p.a.us, p.b.vq - p.a.vq, p.b.hits - p.a.hits, (double)(p.b.vqTicks - p.a.vqTicks) / perUs); }
    fputs("]}", f); }
};
static void edit(FILE* f, unsigned long long requestId, const char* arg) {
  calls().reset(); auto h = (const unsigned char*)GetModuleHandleW(nullptr); Request req; EditProfile prof;
  if (!parseRequest(arg ? arg : "", req)) { fputs("\"ok\":false,\"error\":", f); jsonString(f, req.error ? req.error : "invalid_request"); fputs(",\"submitted\":false", f); emitTail(f, false, false); fputs(",\"project_touched\":false}", f); return; }
  const bool timed = needsTimeMapping(req.edits);
  // D145. positionToTick consumes no global timeline for native tick input.
  // Seconds lengths use the already witnessed Part map, as before.
  const bool insertsOnly = std::all_of(req.edits.begin(),req.edits.end(),[](const auto&e){return isInsert(e.op);});
  const bool useTimeline = std::any_of(req.edits.begin(),req.edits.end(),[](const auto&e){
    return (isInsert(e.op)||e.op==Op::Move)&&e.pos.unit!=position_wire::Unit::Tick;
  });
  BridgeUnknown *project = nullptr, *editAgg = nullptr, *prior = nullptr; MidiCensusFind find; bool submitted = false;
  auto cleanup = [&] { if (editAgg) editAgg->release(); if (prior) prior->release(); releaseMidiCensusFind(find); if (project) project->release(); };
  auto fail = [&](const char* why) { fputs("\"ok\":false,\"error\":", f); jsonString(f, why); fprintf(f, ",\"submitted\":%s,\"project_touched\":%s,", submitted ? "true" : "false", submitted ? "true" : "false"); midi_part_tick::emitCalls(f, calls()); fputc(',', f); prof.lap("until_refusal"); prof.emit(f); emitTail(f, submitted, false); fputc('}', f); cleanup(); };
  // ---- one read stretch for the binary pins, the before walk, row resolution, staging and the targeted precommit;
  //      it ends before Submit (the region cache is never used across a write) ----
  midi_part_tick::Read* beforePtr = nullptr; std::vector<Resolved> resolved; Expected expected; void* history = nullptr; void* beforeTop = nullptr;
  std::unordered_map<uintptr_t, size_t> rowOf; std::unordered_map<uintptr_t, std::vector<const Resolved*>> perEvent; bool witnessed = false;
  // build 54 (Round 20 follow-up): the whole cached window runs under SEH (nativeGuardedWindow). A fault in it -- e.g. a
  // read through a stale cached region answer -- is a clean refusal with nothing submitted, never a Cubase crash.
  const char* windowWhy = nullptr; bool binaryRefused = false;
  auto window = [&] {
  NativeRegionCacheScope stretch;
  if (!midiNoteTimeBinary(h) || !midiEventValueBinary(h) || !existingDeleteBinary(h) || !existingPartInsertNativeBinary(h) || !midiControllerEditBinary(h)) { binaryRefused = true; return; }
  project = currentProjectOwned();
  if (!project) { windowWhy = "no_current_project"; return; }
  const char* error = nullptr; history = checkedProjectHistory(project, &error); if (!history) { windowWhy = error; return; }
  if (bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history, 14)(history)))) { windowWhy = "history_inhibited_or_grouped"; return; }
  beforeTop = bridge_edit::top<Entry>(history); if (beforeTop) { if (!supportedHistoryEntry(beforeTop)) { windowWhy = "unsupported_previous_history_entry"; return; } prior = (BridgeUnknown*)beforeTop; prior->addRef(); }
  if (!midi_part_tick::resolvePart(project, req.partId, req.partPath, find)) { windowWhy = find.targetError ? find.targetError : "part_resolution_failed"; return; }
  prof.lap("resolve_part");
  // ---- walk 1 ----
  static midi_part_tick::Read before; beforePtr = &before; if (!midi_part_tick::readPart(find, h, before, &rowOf)) { windowWhy = before.error; return; }
  witnessed = before.witnessed;
  if (!before.witnessed && timed) { windowWhy = "tick_mapping_witness_failed_refusing_tick_edits"; return; }
  prof.lap("walk_before");
  auto timeline = useTimeline ? positionTimelineRead() : PositionTimeline{};
  // ---- resolve every row to native ticks ----
  resolved.reserve(req.edits.size());
  // build 52 (d50 item 3): a seconds position resolves to the tick it reads as (within kTickNoise, as Filter::accept);
  // a seconds length of a moved event is measured from its NEW start; a seconds length that reads as the event's own
  // stored length keeps those exact bits (a pure move never rewrites the length with conversion noise).
  auto resolveAbs = [&](const position_wire::Pos& p, double& abs, const char** why) {
    if (!positionToTick(timeline, p, abs, why)) return false;
    if (p.unit == position_wire::Unit::Seconds) { const double n = std::nearbyint(abs); if (std::fabs(abs - n) <= kTickNoise) abs = n; }
    return true; };
  std::unordered_map<uintptr_t, double> movedAbs;
  for (const auto& e : req.edits) if (e.op == Op::Move) { double abs = 0; const char* why = nullptr; if (!resolveAbs(e.pos, abs, &why)) { windowWhy = why; return; } movedAbs[e.id] = abs; }
  for (const auto& e : req.edits) {
    Resolved r; r.op = e.op; r.id = e.id; r.a = e.a; r.b = e.b; r.ch = e.ch; r.rel = e.rel; r.kind = e.kind; const char* why = nullptr;
    if (isInsert(e.op) || e.op == Op::Move) { double abs = 0; if (e.op == Op::Move) abs = movedAbs[e.id]; else if (!resolveAbs(e.pos, abs, &why)) { windowWhy = why; return; } r.local = abs - before.time.origin; if (r.local < 0) { windowWhy = "position_before_part_origin"; return; } }
    if (e.op == Op::InsertNote || e.op == Op::Length) {
      double len = 0;
      if (e.len.unit == position_wire::Unit::Tick) len = (double)e.len.tick;
      else if (e.len.unit == position_wire::Unit::Seconds) {
        double startAbs = before.time.origin + (e.op == Op::InsertNote ? r.local : 0); const Row* own = nullptr;
        if (e.op == Op::Length) { auto it = rowOf.find(e.id); if (it == rowOf.end()) { windowWhy = "row_event_not_in_fresh_part"; return; } own = &before.frame.rows[it->second]; auto mv = movedAbs.find(e.id); startAbs = mv != movedAbs.end() ? mv->second : before.time.origin + own->local; }
        const double s = midi_part_tick::mapSeconds(h, before.time.map, startAbs); len = midi_part_tick::mapTick(h, before.time.map, s + e.len.seconds) - startAbs;
        if (own && own->hasLength && std::fabs(len - own->length) <= kTickNoise) len = own->length;
        else { const double n = std::nearbyint(len); if (std::fabs(len - n) <= kTickNoise) len = n; }
      }
      if (!(len > 0) || !std::isfinite(len)) { windowWhy = "length_must_be_positive"; return; } r.length = len;
    }
    resolved.push_back(r);
  }
  const Frame noExisting; // project only new rows on insert-only requests
  if (!expect(insertsOnly ? noExisting : before.frame, resolved, expected)) { windowWhy = expected.error; return; }
  prof.lap("resolve_rows");
  // build 52: Program / Pressure / Pitch Bend / Poly Pressure / SysEx moves are staged through midi_family_fields::stage
  // (stageExisting); expect() refuses a move only for an unpinned (Other) class.
  // ---- stage everything on ONE mode-0 aggregate ----
  if (slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&editAgg) != OK || !editAgg) { windowWhy = "edit_aggregate_unavailable"; return; }
  void* editVt = nullptr; if (!nativePointerAt(editAgg, 0, &editVt) || editVt != h + 0x61d3c30) { windowWhy = "unsupported_edit_aggregate"; return; }
  if (slot<Mode>(editAgg, 3)(editAgg, 0) != OK || !midiNoteTimeEditModeZero(editAgg, h)) { windowWhy = "edit_mode_zero_rejected"; return; }
  size_t insertAt = 0;
  for (const auto& r : resolved) if (isInsert(r.op)) { Row got;
    const char* e = r.op == Op::InsertFamily ? stageInsertFamily(r, find.partContext, editAgg, h, before.time, got) : stageInsert(r, find.partContext, editAgg, h, before.time, got);
    if (e) { windowWhy = e; return; } if (insertAt >= expected.inserted.size()) { windowWhy = "insert_expectation_count_mismatch"; return; } expected.inserted[insertAt++] = got; }
  if (!insertsOnly) perEvent.reserve(resolved.size());
  for (const auto& r : resolved) if (!isInsert(r.op)) perEvent[r.id].push_back(&r);
  for (auto& kv : perEvent) { const Row& b = before.frame.rows[rowOf[kv.first]]; if (const char* e = stageExisting(kv.second, b, find.partContext, editAgg, h, before.time)) { windowWhy = e; return; } }
  prof.lap("stage");
  // ---- targeted precommit (no walk) ----
  { midi_part_tick::Source probe; probe.h = h;
    for (auto& kv : perEvent) { const Row& b = before.frame.rows[rowOf[kv.first]]; Row now; now.id = b.id; if (!probe.decode((void*)b.id, now) || !sameRow(b, now)) { windowWhy = "staging_changed_a_target_before_submit"; return; } } }
  if (bridge_edit::top<Entry>(history) != beforeTop || !midiNoteTimeEditModeZero(editAgg, h)) { windowWhy = "history_or_aggregate_changed_before_submit"; return; }
  prof.lap("precommit");
  };   // ---- read stretch ends: the region cache is cleared before Submit ----
  if (!nativeGuardedWindow(window, "edit_midi_part_events_window")) { fail("host_fault_during_cached_read_window_nothing_submitted"); return; }
  if (binaryRefused) { controlError(f, "unsupported_mixed_edit_binary"); return; }
  if (windowWhy) { fail(windowWhy); return; }
  auto& before = *beforePtr;
  if (serial == ~0ULL) { fail("label_serial_exhausted"); return; }
  wchar_t label[256] = {}; swprintf_s(label, L"Codex MIDI Part events %lu %llu %llu", GetCurrentProcessId(), requestId, ++serial);
  // R82 (build 52): inside a shared transaction the Submit joins the ambient aggregate (one transaction entry, rolled back
  // as a whole); the joined child's content verification below is the proof, the transaction owns Undo.
  const bool inTx = bridge_edit::active(); const size_t deferredBefore = bridge_edit::ctx().deferred;
  logEvent("midi_part_events.submit"); bridge_edit::submit(editAgg, project, label); submitted = true;
  const bool joined = inTx && bridge_edit::ctx().deferred > deferredBefore && !bridge_edit::ctx().joinFault;
  void* top = bridge_edit::top<Entry>(history);
  const bool ownership = !joined && top && top != beforeTop && ownedHistoryLabel(top, label) && !bridge_edit::historyBusy(slot<Flag>(history, 14)(history));
  // During a take the edit lands inside the take's History group:
  // no own entry, no receipt; the stored-tick read-back is the verification, Cubase's Undo after the take the safety net.
  const bool takeRec = bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history, 14)(history));
  prof.lap("submit");
  // ---- walk 2 (its own read stretch inside readPart) ----
  releaseMidiCensusFind(find); static midi_part_tick::Read after; Verdict v;
  const bool afterRead = midi_part_tick::resolvePart(project, req.partId, req.partPath, find) && midi_part_tick::readPart(find, h, after);
  if (afterRead) v = verify(after.frame, expected, insertsOnly ? &before.frame : nullptr, insertsOnly ? &rowOf : nullptr); else v.error = after.error ? after.error : "after_read_failed";
  prof.lap("walk_after_verify");
  bool rolledBack = false, restored = false;
  if (!v.ok && ownership) {   // no partial write: undo our own entry at once
    rolledBack = bridge_edit::step<Flag>(history, 5); releaseMidiCensusFind(find); static midi_part_tick::Read back;
    restored = rolledBack && midi_part_tick::resolvePart(project, req.partId, req.partPath, find) && midi_part_tick::readPart(find, h, back) && (framesEqual(before.frame, back.frame) || framesEqualContent(before.frame, back.frame)) && bridge_edit::top<Entry>(history) == beforeTop;
  }
  // R85 (build 52): a second edit replaces the first receipt -- reported, never silent (owner: do not block, only report;
  // Cubase's Undo still holds the earlier entry).
  const bool replacedReceipt = v.ok && ownership && receipt.valid; const unsigned long long replacedEntry = replacedReceipt ? (unsigned long long)receipt.entry : 0;
  // Preserve the old counts before transferring both full frames to the receipt.
  const size_t beforeCount=before.frame.rows.size(), afterCount=afterRead ? after.frame.rows.size() : 0;
  if (v.ok && ownership) { clear(); receipt.valid = true; receipt.project = (uintptr_t)project; receipt.history = (uintptr_t)history; receipt.entry = (uintptr_t)top; receipt.previous = (uintptr_t)beforeTop; receipt.part = req.partId; wcscpy_s(receipt.label, label); receipt.before = std::move(before.frame); receipt.after = std::move(after.frame); ++receiptSerial; }
  fprintf(f, "\"ok\":%s,\"submitted\":true,\"history_entries\":%d,\"history_ownership\":%s,\"effect_verified\":%s,\"verification_domain\":\"stored_native_ticks\",\"stored_ticks_exact\":%s,",
          v.ok && (ownership || joined || (takeRec && !ownership)) ? "true" : "false", ownership ? 1 : (takeRec || joined) ? 0 : -1, ownership ? "true" : "false", v.ok ? "true" : "false", v.ok && v.ticksExact ? "true" : "false");
  if (joined) fputs("\"joined_transaction\":true,\"undo_owner\":\"transaction\",", f);
  if (replacedReceipt) fprintf(f, "\"previous_receipt_replaced\":true,\"previous_receipt_entry\":\"%llx\",", replacedEntry);
  if (takeRec && !ownership) { fputs("\"recording_take\":true", f); bridge_edit::takeReplyFields(f, v.ok, afterRead && !v.ok && framesEqual(before.frame, after.frame), false, false); fputc(',', f); }
  if (!v.ok) { fputs("\"verification_error\":", f); jsonString(f, v.error ? v.error : "unknown"); fprintf(f, ",\"rolled_back\":%s,\"restored_before_state\":%s,", rolledBack ? "true" : "false", restored ? "true" : "false"); }
  fprintf(f, "\"rows\":%zu,\"inserted\":%d,\"deleted\":%d,\"events_before\":%zu,\"events_after\":%zu,\"new_event_ids\":[", resolved.size(), v.inserted, v.deleted, beforeCount, afterCount);
  for (size_t i = 0; i < v.newIds.size(); ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", (unsigned long long)v.newIds[i]);
  fprintf(f, "],\"undo_available\":%s,\"precommit_scope\":\"targeted_event_blocks_history_top_mode0\",\"tick_mapping_witnessed\":%s,", receipt.valid && v.ok && ownership ? "true" : "false", witnessed ? "true" : "false");
  midi_part_tick::emitCalls(f, calls()); fputc(',', f); prof.emit(f); emitTail(f, true, v.ok && (ownership || joined || (takeRec && !ownership))); fputs(",\"project_touched\":true}", f); cleanup();
}
static void undo(FILE* f) {
  calls().reset(); auto h = (const unsigned char*)GetModuleHandleW(nullptr); auto& r = receipt; if (!r.valid) { controlError(f, "no_owned_midi_part_events_receipt"); return; }
  BridgeUnknown* project = currentProjectOwned(); const char* error = nullptr; void* history = project ? checkedProjectHistory(project, &error) : nullptr; void* top = history ? bridge_edit::top<Entry>(history) : nullptr;
  const bool owned = project && (uintptr_t)project == r.project && (uintptr_t)history == r.history && top && (uintptr_t)top == r.entry && supportedHistoryEntry(top) && ownedHistoryLabel(top, r.label) && !bridge_edit::historyBusy(slot<Flag>(history, 14)(history));
  if (!owned) { clear(); if (project) project->release(); controlError(f, "owned_midi_part_events_entry_is_not_current_top"); return; }
  MidiCensusFind find; static midi_part_tick::Read now;
  if (!midi_part_tick::resolvePart(project, r.part, {}, find) || !midi_part_tick::readPart(find, h, now) || !framesEqual(r.after, now.frame)) { releaseMidiCensusFind(find); clear(); project->release(); controlError(f, "midi_part_events_changed_since_receipt"); return; }
  releaseMidiCensusFind(find); const bool invoked = bridge_edit::step<Flag>(history, 5);
  const bool read = midi_part_tick::resolvePart(project, r.part, {}, find) && midi_part_tick::readPart(find, h, now);
  const bool restored = invoked && read && (framesEqual(r.before, now.frame) || framesEqualContent(r.before, now.frame)) && (uintptr_t)bridge_edit::top<Entry>(history) == r.previous;
  fprintf(f, "\"ok\":%s,\"undo_called\":true,\"native_undo_verified\":%s,\"verification_domain\":\"stored_native_ticks\",", restored ? "true" : "false", restored ? "true" : "false");
  midi_part_tick::emitCalls(f, calls()); fputs("}", f); releaseMidiCensusFind(find); project->release(); if (restored) clear();
}
}  // namespace midi_part_events
static void inspectReadMidiParts(FILE* f, const char* arg) { midi_part_tick::inspectReadParts(f, arg); }
static void editMidiPartEvents(FILE* f, unsigned long long id, const char* arg) { midi_part_events::edit(f, id, arg); }
static void undoMidiPartEvents(FILE* f) { midi_part_events::undo(f); }
static void retainMidiPartEvents(FILE* f) { midi_part_events::retain(f); }
// ---- Build 52 (d50 item 3): the legacy note batch moves on the tick engine ----------------------------------------
// Live build 50: "move 2,000 notes +1 tick" through edit_midi_notes_batch_native_planned was refused before submit with
// absolute_endpoint_identity_failed -- a seconds-domain identity (start + staged length == end, bit-exact in doubles),
// not a Cubase refusal. A legacy batch that contains a move (Note rows only, no mute) is now translated row by row into
// ONE edit_midi_part_events request on the same Part: move -> `move,<id>,s:<start>`, explicit length -> `len,<id>,s:<dur>`
// (measured from the new start; a length that reads as the stored one keeps its bits), pitch -> `num`, velocity -> `vel`.
// One submit, one History entry, stored-tick verification, no partial write (the engine undoes its own unverified entry).
// undo_/retain_midi_notes_batch_native_planned act on that receipt while the route flag is set.
namespace legacy_note_route {
static bool routed = false;
static uintptr_t routedEntry = 0;   // 52.1 item 6: the History entry of THE routed edit; undo/retain act only on it
// Build 53 (Round 19 LOW, address reuse): a History entry address can be reused by a later entry after the routed receipt
// was consumed. The route now also holds the receipt SERIAL of the routed edit, and the engine's consumed-hook clears
// the route flag the moment that receipt is used up (undo / retain / replaced), so a reused address never matches.
static unsigned long long routedSerial = 0;
static void receiptConsumed() { routed = false; routedEntry = 0; routedSerial = 0; }
static const bool hooked = (midi_part_events::receiptConsumedHook = &receiptConsumed, true);
static bool owns() { return routed && midi_part_events::receipt.valid && routedEntry && midi_part_events::receipt.entry == routedEntry && routedSerial && routedSerial == midi_part_events::receiptSerial; }
static bool eligible(const MidiNoteBatchRequest& r) {
  bool move = false; if (r.count < 1) return false;
  for (int i = 0; i < r.count; ++i) { const auto& t = r.items[i]; if (t.ccValue || t.mute || (t.velocity && (t.velocityValue < 1 || t.velocityValue > 127)) || (t.pitch && (t.pitchValue < 0 || t.pitchValue > 127)) || (t.length && !(t.duration > 0)) || !std::isfinite(t.start) || !std::isfinite(t.duration)) return false; move = move || t.move; }
  return move;
}
static bool wire(const MidiNoteBatchRequest& r, uintptr_t part, std::string& out) {
  char b[128]; snprintf(b, sizeof b, "part_id=%llx:rows=", (unsigned long long)part); out = b; bool first = true;
  auto row = [&](const char* fmt, unsigned long long id, double d, int v, bool isD) { int n = isD ? snprintf(b, sizeof b, fmt, id, d) : snprintf(b, sizeof b, fmt, id, v); if (n <= 0 || n >= (int)sizeof b) return false; if (!first) out += '|'; first = false; out += b; return true; };
  for (int i = 0; i < r.count; ++i) { const auto& t = r.items[i]; const auto id = (unsigned long long)t.eventId;
    if (t.move && !row("move,%llx,s:%.17g", id, t.start, 0, true)) return false;
    if (t.length && !row("len,%llx,s:%.17g", id, t.duration, 0, true)) return false;
    if (t.pitch && !row("num,%llx,%d", id, 0, t.pitchValue, false)) return false;
    if (t.velocity && !row("vel,%llx,%d", id, 0, t.velocityValue, false)) return false; }
  return !first;
}
}  // namespace legacy_note_route
static void editNoteBatchLegacyRoute(FILE* f, unsigned long long id, const char* arg) {
  MidiNoteBatchRequest request;
  if (nativePlannedNoteBatchReceipt.valid || !parseMidiNoteBatchRequest(arg, request) || !legacy_note_route::eligible(request)) { editNativePlannedNotesBatch(f, id, arg); return; }
  BridgeUnknown* project = currentProjectOwned(); MidiCensusFind find; uintptr_t part = 0;
  if (project && midiNoteTimeResolve(project, request.part, find)) part = (uintptr_t)find.event;
  releaseMidiCensusFind(find); if (project) project->release();
  std::string w; if (!part || !legacy_note_route::wire(request, part, w)) { editNativePlannedNotesBatch(f, id, arg); return; }
  fputs("\"routed_to\":\"edit_midi_part_events\",\"legacy_op\":\"edit_midi_notes_batch_native_planned\",\"route_reason\":\"batch_contains_a_move_written_in_native_ticks\",\"length_policy\":\"stored_native_tick_length_kept_unless_an_explicit_length_differs\",", f);
  size_t rows = 1; for (char c : w) rows += c == '|';
  const int targets = request.count;
  // 52.1 item 6: the routed reply also carries the legacy reply's scalar keys (the engine's own ok / submitted /
  // history_ownership / effect_verified / undo_available are already the same names).
  midi_part_events::replyTail = [targets, rows](FILE* out, bool submitted, bool ok) {
    fprintf(out, ",\"submit_count\":%d,\"targets\":%d,\"queued_commands\":%zu,\"precommit_unchanged\":%s,\"independent_fresh_readback\":%s,\"recovery_only_receipt\":false,\"units\":\"desired_canonical_seconds_resolved_to_stored_native_ticks\",\"scope\":\"existing_notes_only; one Part; stored-tick verification\"",
            submitted ? 1 : 0, targets, rows, submitted ? "true" : "false", submitted ? "true" : "false"); (void)ok; };
  legacy_note_route::receiptConsumed(); const unsigned long long serialBefore = midi_part_events::receiptSerial;
  midi_part_events::edit(f, id, w.c_str()); midi_part_events::replyTail = nullptr;
  // only a receipt stored BY THIS routed edit (serial moved) is the routed one; an older pending receipt is not
  if (midi_part_events::pending() && midi_part_events::receiptSerial != serialBefore) { legacy_note_route::routed = true; legacy_note_route::routedEntry = midi_part_events::receipt.entry; legacy_note_route::routedSerial = midi_part_events::receiptSerial; }
}
static void undoNoteBatchLegacyRoute(FILE* f) {
  if (legacy_note_route::routed && !nativePlannedNoteBatchReceipt.valid) {
    if (!legacy_note_route::owns()) { legacy_note_route::routed = false; legacy_note_route::routedEntry = 0; controlError(f, "routed_legacy_edit_receipt_replaced_by_a_later_edit_midi_part_events_use_Cubase_Undo"); return; }
    legacy_note_route::routed = false; legacy_note_route::routedEntry = 0; fputs("\"routed_to\":\"undo_midi_part_events\",", f); midi_part_events::undo(f); return; }
  undoNativePlannedNotesBatchEdit(f);
}
static void retainNoteBatchLegacyRoute(FILE* f) {
  if (legacy_note_route::routed && !nativePlannedNoteBatchReceipt.valid) {
    const bool mine = legacy_note_route::owns(); legacy_note_route::routed = false; legacy_note_route::routedEntry = 0;
    if (!mine) { fputs("\"ok\":true,\"retained\":false,\"routed_receipt_already_replaced\":true,\"project_touched\":false}", f); return; }   // never retains a later direct edit's receipt
    fputs("\"routed_to\":\"retain_midi_part_events\",", f); midi_part_events::retain(f); return; }
  retainNativePlannedNotesBatch(f);
}
