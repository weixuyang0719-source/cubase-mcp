#pragma once
// Deploy 30: READ-ONLY parameter formatting / parsing / metadata in one exchange, and a read-only dump of what a
// plug-in exposes to the host for PROGRAMS (presets) without any UI: IUnitInfo units + program lists + program names,
// parameters flagged kIsProgramChange, IMidiMapping program-change assignment.
// Only published VST3 SDK interfaces, called through vtables obtained by exact-IID QueryInterface, each call under an
// access-violation guard. selectUnit / setUnitProgramData are never called. Build 54: setParamNormalized (vslot 15) is
// called ONLY by ProbeSession, for a plug-in whose formatter ignores the requested value (see below), and the captured
// value is restored and checked. Build 54.1 (R92): ONLY when the call opted in (ProbeCtx.enabled: the write op
// resolve_plugin_parameter_display or the point writer) -- a read never calls the setter. Requires ControllerParameterInfo (the VST3 ParameterInfo layout) before inclusion.
//
// IEditController vtable (FUnknown 0..2, IPluginBase 3..4): 8 getParameterCount, 9 getParameterInfo,
//   10 getParamStringByValue(id, double, String128), 11 getParamValueByString(id, TChar*, double&),
//   12 normalizedParamToPlain, 13 plainParamToNormalized, 14 getParamNormalized.
// IUnitInfo (3D4BD6B5-913A-4FD2-A886-E768A5EB92C1): 3 getUnitCount, 4 getUnitInfo(i, UnitInfo&), 5 getProgramListCount,
//   6 getProgramListInfo(i, ProgramListInfo&), 7 getProgramName(listId, i, String128), 11 getSelectedUnit.
// IMidiMapping (DF0FF9F7-49B7-4669-B63A-B7327ADBF5E5): 3 getMidiControllerAssignment(bus, int16 channel, int16 cc, ParamID&).
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <climits>
#include <string>
#include <vector>
#include <utility>
#include <unordered_map>
#include "bridge-collection-ceiling.hpp"
#include "plugin-target-guard.hpp"

namespace plugin_parameter_values {

template<class F> inline F vslot(void* o, int i) { return reinterpret_cast<F>((*reinterpret_cast<void***>(o))[i]); }
inline int avFilter(unsigned code) { return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }
const int32_t kFault = INT32_MIN;

// ---- guarded single calls (POD frames only, so __try is legal) ---------------------------------------------------------
inline int32_t gCount(void* c) { __try { return vslot<int32_t(*)(void*)>(c, 8)(c); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gInfo(void* c, int32_t i, ControllerParameterInfo* o) { __try { return vslot<int32_t(*)(void*, int32_t, ControllerParameterInfo*)>(c, 9)(c, i, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gString(void* c, uint32_t id, double v, char16_t* o) { __try { return vslot<int32_t(*)(void*, uint32_t, double, char16_t*)>(c, 10)(c, id, v, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gValue(void* c, uint32_t id, char16_t* t, double* o) { __try { return vslot<int32_t(*)(void*, uint32_t, char16_t*, double*)>(c, 11)(c, id, t, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline bool gPlain(void* c, uint32_t id, double v, double* o) { __try { *o = vslot<double(*)(void*, uint32_t, double)>(c, 12)(c, id, v); return true; } __except (avFilter(GetExceptionCode())) { return false; } }
inline bool gNormalized(void* c, uint32_t id, double* o) { __try { *o = vslot<double(*)(void*, uint32_t)>(c, 14)(c, id); return true; } __except (avFilter(GetExceptionCode())) { return false; } }
inline int32_t gQuery(void* o, const unsigned char* iid, void** out) { __try { return vslot<int32_t(*)(void*, const unsigned char*, void**)>(o, 0)(o, iid, out); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline void gRelease(void* o) { __try { vslot<uint32_t(*)(void*)>(o, 2)(o); } __except (avFilter(GetExceptionCode())) {} }

struct UnitInfo { int32_t id, parentUnitId; char16_t name[128]; int32_t programListId; };
struct ProgramListInfo { int32_t id; char16_t name[128]; int32_t programCount; };
static_assert(sizeof(UnitInfo) == 268, "VST3 UnitInfo layout");
static_assert(sizeof(ProgramListInfo) == 264, "VST3 ProgramListInfo layout");
inline int32_t gUnitCount(void* u) { __try { return vslot<int32_t(*)(void*)>(u, 3)(u); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gUnitInfo(void* u, int32_t i, UnitInfo* o) { __try { return vslot<int32_t(*)(void*, int32_t, UnitInfo*)>(u, 4)(u, i, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gListCount(void* u) { __try { return vslot<int32_t(*)(void*)>(u, 5)(u); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gListInfo(void* u, int32_t i, ProgramListInfo* o) { __try { return vslot<int32_t(*)(void*, int32_t, ProgramListInfo*)>(u, 6)(u, i, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gProgramName(void* u, int32_t list, int32_t i, char16_t* o) { __try { return vslot<int32_t(*)(void*, int32_t, int32_t, char16_t*)>(u, 7)(u, list, i, o); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gSelectedUnit(void* u) { __try { return vslot<int32_t(*)(void*)>(u, 11)(u); } __except (avFilter(GetExceptionCode())) { return kFault; } }
inline int32_t gMidiAssign(void* m, int32_t bus, int16_t ch, int16_t cc, uint32_t* id) { __try { return vslot<int32_t(*)(void*, int32_t, int16_t, int16_t, uint32_t*)>(m, 3)(m, bus, ch, cc, id); } __except (avFilter(GetExceptionCode())) { return kFault; } }

// COM-compatible (Windows) TUID byte order of INLINE_UID(l1, l2, l3, l4).
struct Iid { unsigned char b[16]; };
constexpr Iid makeIid(uint32_t l1, uint32_t l2, uint32_t l3, uint32_t l4) {
    return Iid{{(unsigned char)(l1), (unsigned char)(l1 >> 8), (unsigned char)(l1 >> 16), (unsigned char)(l1 >> 24),
                (unsigned char)(l2 >> 16), (unsigned char)(l2 >> 24), (unsigned char)(l2), (unsigned char)(l2 >> 8),
                (unsigned char)(l3 >> 24), (unsigned char)(l3 >> 16), (unsigned char)(l3 >> 8), (unsigned char)(l3),
                (unsigned char)(l4 >> 24), (unsigned char)(l4 >> 16), (unsigned char)(l4 >> 8), (unsigned char)(l4)}};
}
constexpr Iid unitInfoIid = makeIid(0x3D4BD6B5, 0x913A4FD2, 0xA886E768, 0xA5EB92C1);
constexpr Iid midiMappingIid = makeIid(0xDF0FF9F7, 0x49B74669, 0xB63AB732, 0x7ADBF5E5);

// ---- wire ----------------------------------------------------------------------------------------------------------------
//   <epochHex>-<serial>:section=Inserts|Strips|Instrument:slot=N:child=M:ids=<id,id,...|all>[:offset=K][:limit=L]
//       [:format=<id>@<binary32 hex>,...][:parse=<id>@<utf16 hex>,...][:steps=1]
//   program lists: same head, then [:list=<id>:offset=K:limit=L] for one list's names.
//   D151 (plugin_target_identity_v1): optional [:expected_pid=<dec>:expected_root=<hex>:node=<hex>:controller=<hex>]
//   (all four or none, any position). The operation compares them with the target it acquired before it reads or,
//   for resolve_plugin_parameter_display, before it sets anything.
struct Wire {
    std::string head, section; int slot = -1, child = -1;
    bool all = false; std::vector<uint32_t> ids; int offset = 0, limit = 64; bool limitSeen = false;
    std::vector<std::pair<uint32_t, double>> formats; std::vector<std::pair<uint32_t, std::u16string>> parses; bool steps = false;
    bool listSeen = false; int32_t list = 0;
    plugin_target_guard::Guard guard;   // D151, last member: existing positional uses are unaffected
};
inline bool uintField(const std::string& s, unsigned long long max, unsigned long long& v) {
    if (s.empty() || s.size() > 10) return false;
    v = 0; for (char c : s) { if (c < '0' || c > '9') return false; v = v * 10 + unsigned(c - '0'); }
    return v <= max;
}
inline bool hexField(const std::string& s, size_t maxDigits, unsigned long long& v) {
    if (s.empty() || s.size() > maxDigits) return false;
    v = 0; for (char c : s) { unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : 99u; if (d > 15) return false; v = v * 16 + d; }
    return true;
}
inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out; size_t at = 0;
    while (true) { size_t e = s.find(sep, at); out.push_back(s.substr(at, e == std::string::npos ? std::string::npos : e - at)); if (e == std::string::npos) break; at = e + 1; }
    return out;
}
// programs=true: the program-list wire (no ids/format/parse/steps; list/offset/limit optional).
inline const char* parse(const char* body, Wire& w, bool programs) {
    w = Wire{};
    if (!body || strlen(body) >= bridge_ceiling::kWireBytes) return "wire_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_WIRE_BYTES_TEXT "_bytes"; /* build 52: was 6000 bytes */
    const auto parts = split(body, ':');
    if (parts.size() < 4) return "head_section_slot_child_required";
    w.head = parts[0];
    const size_t dash = w.head.find('-');
    unsigned long long tmp = 0;
    if (dash == std::string::npos || !hexField(w.head.substr(0, dash), 16, tmp) || !tmp || !uintField(w.head.substr(dash + 1), 0xffffffffull, tmp) || !tmp) return "head_must_be_epochhex_dash_serial";
    unsigned seen = 0, guardSeen = 0;
    for (size_t i = 1; i < parts.size(); ++i) {
        const auto& t = parts[i]; const size_t eq = t.find('='); if (eq == std::string::npos) return "field_must_be_name_equals_value";
        const std::string k = t.substr(0, eq), v = t.substr(eq + 1); unsigned bit = 0;
        if (const int taken = plugin_target_guard::field(k, v, w.guard, guardSeen)) {   // D151: expected-target guard member
            if (taken < 0) return plugin_target_guard::malformed;
            continue;
        }
        if (k == "section") { bit = 1; if (v != "Inserts" && v != "Strips" && v != "Instrument") return "section_must_be_Inserts_Strips_or_Instrument"; w.section = v; }
        else if (k == "slot") { bit = 2; if (!uintField(v, 15, tmp)) return "slot_0_to_15"; w.slot = int(tmp); }
        else if (k == "child") { bit = 4; if (!uintField(v, 7, tmp)) return "child_0_to_7"; w.child = int(tmp); }
        else if (k == "offset") { bit = 8; if (!uintField(v, 1000000, tmp)) return "offset_out_of_range"; w.offset = int(tmp); }
        else if (k == "limit") { bit = 16; if (!uintField(v, programs ? 512 : 256, tmp) || !tmp) return programs ? "limit_1_to_512" : "limit_1_to_256"; w.limit = int(tmp); w.limitSeen = true; }
        else if (!programs && k == "ids") {
            bit = 32;
            if (v == "all") w.all = true;
            else for (auto& id : split(v, ',')) { if (!uintField(id, 0xffffffffull, tmp)) return "ids_must_be_decimal_list_or_all"; w.ids.push_back(uint32_t(tmp)); if (w.ids.size() > size_t(bridge_ceiling::kRequestItems)) return "ids_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 256 */ }
        } else if (!programs && k == "format") {
            bit = 64;
            for (auto& e : split(v, ',')) {
                const size_t at = e.find('@'); unsigned long long id = 0, bits = 0;
                if (at == std::string::npos || !uintField(e.substr(0, at), 0xffffffffull, id) || !hexField(e.substr(at + 1), 8, bits)) return "format_entries_are_id_at_binary32_hex";
                float f; uint32_t b32 = uint32_t(bits); memcpy(&f, &b32, 4);
                if (!std::isfinite(f) || f < 0.f || f > 1.f) return "format_value_must_be_normalized_0_to_1";
                w.formats.push_back({uint32_t(id), double(f)}); if (w.formats.size() > size_t(bridge_ceiling::kRequestItems)) return "format_entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 256 */
            }
        } else if (!programs && k == "parse") {
            bit = 128;
            for (auto& e : split(v, ',')) {
                const size_t at = e.find('@'); unsigned long long id = 0;
                if (at == std::string::npos || !uintField(e.substr(0, at), 0xffffffffull, id)) return "parse_entries_are_id_at_utf16_hex";
                const std::string h = e.substr(at + 1); if (h.empty() || h.size() % 4 || h.size() > 4 * 127) return "parse_text_1_to_127_utf16_units";
                std::u16string text;
                for (size_t k2 = 0; k2 < h.size(); k2 += 4) { unsigned long long u = 0; if (!hexField(h.substr(k2, 4), 4, u) || !u) return "parse_text_must_be_utf16_hex_no_nul"; text.push_back(char16_t(u)); }
                w.parses.push_back({uint32_t(id), text}); if (w.parses.size() > size_t(bridge_ceiling::kRequestItems)) return "parse_entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; /* build 52: was 64 */
            }
        } else if (!programs && k == "steps") { bit = 256; if (v != "1") return "steps_must_be_1"; w.steps = true; }
        else if (programs && k == "list") { bit = 512; long long l = 0; if (v.empty() || v.size() > 11) return "list_id_integer"; size_t j = v[0] == '-' ? 1 : 0; if (j == v.size()) return "list_id_integer"; for (; j < v.size(); ++j) { if (v[j] < '0' || v[j] > '9') return "list_id_integer"; } l = atoll(v.c_str()); if (l < INT32_MIN || l > INT32_MAX) return "list_id_integer"; w.list = int32_t(l); w.listSeen = true; }
        else return "unknown_field";
        if (seen & bit) return "duplicate_field";
        seen |= bit;
    }
    if (const char* e = plugin_target_guard::fieldsComplete(w.guard, guardSeen)) return e;
    if ((seen & 7) != 7) return "section_slot_child_required";
    if (!programs && !(seen & 32)) return "ids_required";
    if (programs && !w.listSeen && (seen & 24)) return "offset_limit_only_with_list";
    if (w.section == "Instrument" && (w.slot != 0 || w.child != 0)) return "Instrument_is_slot_0_child_0";
    if (w.section == "Inserts" && w.child != 0) return "Inserts_child_is_0";
    if (w.section == "Strips" && w.slot > 5) return "Strips_slot_0_to_5";
    if (!programs && !w.all && (seen & 24)) return "offset_limit_only_with_ids_all";
    if (!programs && !w.limitSeen && w.all) w.limit = 64;
    return nullptr;
}
// The existing binding wire this target is acquired through (same epoch/serial/section/slot/child gates).
inline std::string bindingWire(const Wire& w) {
    std::string s = "inspect_mixer_automation_parameter_bindings:" + w.head + ":section=" + w.section + ":slot=" + std::to_string(w.slot) +
                    ":child=" + std::to_string(w.child) + ":offset=0:limit=1";
    if (w.section == "Instrument") s += ":metadata_only=1";
    return s;
}

// ---- JSON helpers (UTF-16 bounded, escaped) -----------------------------------------------------------------------------
inline void text16(FILE* f, const char16_t* t, int cap = 128) {
    fputc('"', f);
    for (int i = 0; i < cap && t[i]; ++i) { unsigned c = t[i]; if (c == '"' || c == '\\') { fputc('\\', f); fputc(int(c), f); } else if (c < 0x20 || c >= 0x7f) fprintf(f, "\\u%04x", c); else fputc(int(c), f); }
    fputc('"', f);
}
inline void number(FILE* f, double v) { if (std::isfinite(v)) fprintf(f, "%.17g", v); else fputs("null", f); }
inline void flagNames(FILE* f, int32_t flags) {
    struct F { int32_t bit; const char* name; };
    static const F names[] = {{1, "can_automate"}, {2, "read_only"}, {4, "wrap_around"}, {8, "list"}, {16, "hidden"}, {1 << 15, "program_change"}, {1 << 16, "bypass"}};
    fputc('[', f); bool first = true;
    for (auto& n : names) if (flags & n.bit) { fprintf(f, "%s\"%s\"", first ? "" : ",", n.name); first = false; }
    fputc(']', f);
}
inline bool terminated(const char16_t* t, size_t cap) { for (size_t i = 0; i < cap; ++i) if (!t[i]) return true; return false; }

struct Table { int32_t count = kFault; std::vector<ControllerParameterInfo> infos; bool complete = false; };
inline Table readTable(void* c) {
    Table t; t.count = gCount(c);
    if (t.count < 0 || t.count > 65536) return t;
    t.infos.reserve(size_t(t.count));
    for (int32_t i = 0; i < t.count; ++i) {
        ControllerParameterInfo info{};
        if (gInfo(c, i, &info) != 0) return t;
        info.title[127] = info.shortTitle[127] = info.units[127] = 0;
        t.infos.push_back(info);
    }
    t.complete = true;
    return t;
}
inline const ControllerParameterInfo* find(const Table& t, uint32_t id, int32_t* index = nullptr) {
    for (size_t i = 0; i < t.infos.size(); ++i) if (t.infos[i].id == id) { if (index) *index = int32_t(i); return &t.infos[i]; }
    return nullptr;
}
// ---- build 54 (Valhalla live finding): plug-ins whose formatter ignores the requested value -----------------------------
// JUCE's VST3 wrapper answers getParamStringByValue for a LEGACY parameter (AudioProcessor::getParameterText API) with the
// CURRENT value's text whatever value is passed, and getParamValueByString with kResultFalse (=1). ValhallaRoom/Delay do
// exactly that (live 52.1: "2.00 s" across the range, parse_result=1). The bridge's call is correct (vslot 10 with the
// requested normalized value on the plug-in's IEditController); the only route to per-value text is the one Cubase's own
// generic editor takes implicitly: the parameter IS at that value while its text is read. ProbeSession sets the value on the
// edit controller (setParamNormalized, vslot 15 -- no IComponentHandler::performEdit, so no host undo entry and no
// automation write), reads the text, and restores the captured value exactly once at the end (checked bit for bit).
// The processor runs at the probed values for the duration of the probe (microseconds to a few ms); JUCE does not forward
// a host-side set to the processor while the host transport plays, so during playback the probe is ineffective and says so.
inline bool sNormalized(void* c, uint32_t id, double v) { __try { return vslot<int32_t(*)(void*, uint32_t, double)>(c, 15)(c, id, v) == 0; } __except (avFilter(GetExceptionCode())) { return false; } }
inline bool same16(const char16_t* x, const char16_t* y, int cap = 128) { for (int k = 0; k < cap && k < 129; ++k) { if (x[k] != y[k]) return false; if (!x[k]) return true; } return true; }
// true: three distinct values format to the same text as the current value -> the formatter ignores the value.
inline bool formatterIgnoresValue(void* c, uint32_t id) {
    char16_t lowText[129]{}, highText[129]{}, midText[129]{};
    if (gString(c, id, 0.0, lowText) != 0 || gString(c, id, 1.0, highText) != 0 || gString(c, id, 0.5, midText) != 0) return false;
    lowText[128] = highText[128] = midText[128] = 0;
    return lowText[0] && same16(lowText, highText) && same16(lowText, midText);
}
// ---- build 54.1 (Round 21, R92 HIGH): the probe is OPT-IN, filtered, transport-gated, capped by request ---------------
// A read (inspect_plugin_parameter_values, read_batch, during a take, ledger off) never calls the setter: a parameter that
// looks probe-needing answers display_text_needs_probe (or ..._unsafe) with the current text. Only the write op
// resolve_plugin_parameter_display (not a registered read: refused in read_batch, taint/ledger/take rules of writes) and
// the point writer's option-name lookup (an edit) may probe, and only a parameter classified Needs below, only while the
// transport is stopped. A failed restore is retried once, then reported per parameter (ok:false), never swallowed.
struct RestoreFailure { uint32_t id; double original, current; bool haveCurrent; };
struct ProbeCtx {
    bool enabled = false;            // the call opted in (resolve_plugin_parameter_display / the point writer)
    const char* refused = nullptr;   // non-null: probing refused for this call (code answered instead; nothing set)
    int sets = 0;                    // setter calls made by this call (all sessions)
    std::vector<RestoreFailure> failures;
};
struct ProbeSession {
    void* c; uint32_t id; int maxSets; ProbeCtx* ctx; double old = 0; bool have = false, touched = false, restored = true; int sets = 0, restoreAttempts = 0;
    // maxSets: the number of set calls THIS request needs (e.g. step count + 1 for every step), not a fixed number (R92 #6)
    ProbeSession(void* ctl, uint32_t pid, int cap, ProbeCtx* owner = nullptr) : c(ctl), id(pid), maxSets(cap), ctx(owner) { have = gNormalized(c, id, &old) && std::isfinite(old); }
    // text of the parameter AT v (set, then read)
    int32_t text(double v, char16_t* out) {
        if (!have || sets >= maxSets) return kFault;
        if (!sNormalized(c, id, v)) return kFault;
        touched = true; restored = false; ++sets; if (ctx) ++ctx->sets; out[0] = 0; const int32_t r = gString(c, id, v, out); out[128] = 0; return r;
    }
    // restore the captured value (checked bit for bit); one retry; a final failure is recorded in the request's ctx
    bool finish() {
        if (!touched) return restored;
        touched = false;
        for (int attempt = 0; attempt < 2 && !restored; ++attempt) {
            ++restoreAttempts; double back = -1;
            restored = sNormalized(c, id, old) && gNormalized(c, id, &back) && back == old;
        }
        if (!restored && ctx) { double now = 0; const bool h = gNormalized(c, id, &now) && std::isfinite(now); ctx->failures.push_back({id, old, h ? now : 0.0, h}); }
        return restored;
    }
    ~ProbeSession() { finish(); }
};
// Does this parameter need the probe, and is probing it safe? (R92 #2) Needs = the formatter returns the CURRENT text for
// at least two test values that differ from the current value, the plug-in refuses to parse that text, and the parameter
// is automatable and continuous or has more than one step. Anything else that formats only its current value is Unsafe
// (never probed): read-only / bypass / program-change / not automatable, a one-step toggle, an action-like title or
// label ("Randomize", "Init", "Next preset", ...), a constant non-numeric label on a continuous parameter, or a parse the
// plug-in accepts (so the "ignoring" is not the JUCE legacy shape). When in doubt: Unsafe.
enum class ProbeNeed { None, Needs, Unsafe };
struct ProbeVerdict { ProbeNeed need = ProbeNeed::None; const char* why = nullptr; char16_t current[129]{}; int32_t currentResult = kFault; };
inline bool hasDigit16(const char16_t* t) { for (int k = 0; k < 128 && t[k]; ++k) if (t[k] >= '0' && t[k] <= '9') return true; return false; }
inline bool actionLike(const char16_t* t) {
    char low[130]{}; int n = 0;
    for (int k = 0; k < 128 && n < 129 && t[k]; ++k) { const char16_t ch = t[k]; low[n++] = ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch < 0x80 ? char(ch) : ' '; }
    low[n < 130 ? n : 129] = 0;
    static const char* const words[] = {"random", "init", "reset", "next", "prev", "preset", "load", "save", "trigger", "panic", "learn",
                                        "copy", "paste", "store", "recall", "undo", "redo", "compare", "default", "program", "patch"};
    for (const char* x : words) if (strstr(low, x)) return true;
    return false;
}
inline ProbeVerdict classifyProbe(void* c, const ControllerParameterInfo& p) {
    ProbeVerdict v; double cur = 0;
    if (!gNormalized(c, p.id, &cur) || !std::isfinite(cur)) return v;
    v.currentResult = gString(c, p.id, cur, v.current); v.current[128] = 0;
    if (v.currentResult != 0 || !v.current[0]) return v;
    double tests[3] = {0.0, 0.5, 1.0};
    if (p.stepCount > 0) { tests[1] = double(p.stepCount / 2) / double(p.stepCount); }
    int differing = 0;
    for (int k = 0; k < 3; ++k) {
        const double x = tests[k]; if (std::fabs(x - cur) <= 1e-9) continue;
        bool dup = false; for (int j = 0; j < k; ++j) if (tests[j] == x) dup = true; if (dup) continue;
        char16_t t[129]{}; if (gString(c, p.id, x, t) != 0) return v; t[128] = 0;
        if (!same16(t, v.current)) return v;   // the formatter follows the value: no probe needed
        ++differing;
    }
    if (!differing) return v;
    v.need = ProbeNeed::Unsafe;
    if (p.flags & 2) { v.why = "read_only_parameter"; return v; }
    if (p.flags & (1 << 16)) { v.why = "bypass_parameter"; return v; }
    if (p.flags & (1 << 15)) { v.why = "program_change_parameter"; return v; }
    if (!(p.flags & 1)) { v.why = "parameter_not_automatable"; return v; }
    if (p.stepCount == 1) { v.why = "one_step_toggle_or_trigger"; return v; }
    if (differing < 2) { v.why = "fewer_than_two_distinct_test_values"; return v; }
    if (actionLike(p.title) || actionLike(p.shortTitle) || actionLike(v.current)) { v.why = "title_or_label_suggests_an_action"; return v; }
    if (p.stepCount == 0 && !hasDigit16(v.current)) { v.why = "constant_non_numeric_label_on_continuous_parameter"; return v; }
    char16_t probeText[129]{}; for (int k = 0; k < 129; ++k) probeText[k] = v.current[k]; double parsed = -1;
    if (gValue(c, p.id, probeText, &parsed) == 0 && std::isfinite(parsed)) { v.why = "plugin_parses_its_text_formatter_shape_unknown"; return v; }
    v.need = ProbeNeed::Needs; return v;
}
// The code a parameter answers instead of probe results, or nullptr when the probe may run.
inline const char* probeBlocked(const ProbeVerdict& v, const ProbeCtx* ctx) {
    if (v.need == ProbeNeed::None) return nullptr;
    if (v.need == ProbeNeed::Unsafe) return "display_text_needs_probe_unsafe";
    if (!ctx || !ctx->enabled) return "display_text_needs_probe";
    if (ctx->refused) return ctx->refused;
    return nullptr;
}
inline void emitProbeBlocked(FILE* f, const char* member, const char* code, const ProbeVerdict& v) {
    fprintf(f, ",\"%s_status\":\"%s\"", member, code);
    if (v.why) fprintf(f, ",\"probe_unsafe_reason\":\"%s\"", v.why);
    fputs(",\"current_display\":", f); text16(f, v.current);
    if (v.need == ProbeNeed::Needs) fputs(",\"probe_opt_in\":\"resolve_plugin_parameter_display\"", f);
    fputs(",\"formatter_ignores_requested_value\":true", f);
}
// Numeric value of a display string with a unit scale (ms/us -> s, kHz/MHz -> Hz); false when no leading number.
inline bool displayNumber(const char16_t* t, double& out) {
    char ascii[130]{}; int n = 0;
    for (int k = 0; k < 128 && n < 129 && t[k]; ++k) ascii[n++] = t[k] < 0x80 ? char(t[k]) : ' ';
    ascii[n < 130 ? n : 129] = 0; const char* p = ascii; while (*p == ' ') ++p;
    char* e = nullptr; const double v = strtod(p, &e); if (e == p || !std::isfinite(v)) return false;
    while (*e == ' ') ++e;
    double scale = 1;
    if ((e[0] == 'm' && e[1] == 's') || (e[0] == 'm' && e[1] == 'S')) scale = 1e-3;
    else if (e[0] == 'u' && e[1] == 's') scale = 1e-6;
    else if (e[0] == 'k' && (e[1] == 'H' || e[1] == 'h')) scale = 1e3;
    else if (e[0] == 'M' && (e[1] == 'H' || e[1] == 'h')) scale = 1e6;
    out = v * scale; return true;
}
inline bool sameDisplay(const char16_t* lhs, const char16_t* rhs) {
    auto fold = [](char16_t c) { return (c >= 'A' && c <= 'Z') ? char16_t(c - 'A' + 'a') : c; };
    int p = 0, q = 0;
    for (;;) {
        while (p < 128 && lhs[p] == ' ') ++p; while (q < 128 && rhs[q] == ' ') ++q;
        const char16_t x = p < 128 ? lhs[p] : 0, y = q < 128 ? rhs[q] : 0;
        if (!x || !y) return !x && !y;
        if (fold(x) != fold(y)) return false; ++p; ++q;
    }
}
// Resolves a display text to a normalized value by probing. stepCount>0: every step k/N is probed, unique match wins.
// Continuous: bisection on the displayed number between the ends (monotone check at the ends), then the exact text match
// if one is met, else the nearest numeric value. method/why describe the outcome.
inline bool probeParse(void* c, uint32_t id, int32_t stepCount, const char16_t* want, double& out, const char*& method, const char*& why, ProbeSession& s) {
    (void)c; (void)id; method = "probe_set_read_restore"; why = nullptr;
    char16_t t[129]{};
    if (stepCount > 0) {
        if (stepCount > 4096) { why = "probe_step_count_above_4096"; return false; }
        int hit = -1, hits = 0;
        for (int32_t k = 0; k <= stepCount; ++k) { if (s.text(double(k) / double(stepCount), t) != 0) continue; if (sameDisplay(t, want)) { hit = k; ++hits; } }
        if (hits == 1) { out = double(hit) / double(stepCount); return true; }
        why = hits > 1 ? "probe_display_text_matches_several_steps" : "probe_display_text_not_a_step_of_this_parameter"; return false;
    }
    double target = 0; if (!displayNumber(want, target)) { why = "probe_display_text_has_no_number"; return false; }
    double n0 = 0, n1 = 0; char16_t t0[129]{}, t1[129]{};
    if (s.text(0.0, t0) != 0 || s.text(1.0, t1) != 0 || !displayNumber(t0, n0) || !displayNumber(t1, n1)) { why = "probe_end_texts_not_numeric"; return false; }
    if (sameDisplay(t0, want)) { out = 0.0; return true; }
    if (sameDisplay(t1, want)) { out = 1.0; return true; }
    if (n0 == n1) { why = "probe_ineffective_text_does_not_follow_value"; return false; }
    const bool up = n1 > n0; if (target < (up ? n0 : n1) || target > (up ? n1 : n0)) { why = "probe_display_value_outside_parameter_range"; return false; }
    double lo = 0, hi = 1, best = 0, bestErr = INFINITY;
    for (int it = 0; it < 60; ++it) {
        const double mid = 0.5 * (lo + hi); double nm = 0;
        if (s.text(mid, t) != 0 || !displayNumber(t, nm)) { why = "probe_mid_text_not_numeric"; return false; }
        if (sameDisplay(t, want)) { out = mid; method = "probe_set_read_restore_exact_text"; return true; }
        const double err = std::fabs(nm - target); if (err < bestErr) { bestErr = err; best = mid; }
        if ((nm < target) == up) lo = mid; else hi = mid;
        if (hi - lo < 1e-12) break;
    }
    out = best; method = "probe_set_read_restore_nearest_number"; return true;
}
inline bool hasText(const char16_t* text) {
    for (int i=0; i<128 && text[i]; ++i)
        if (text[i] > 32 && text[i] != 0xa0 && text[i] != 0x3000) return true;
    return false;
}
inline void emitDisplay(FILE* f, void* c, uint32_t id, double v, const char* member) {
    char16_t s[129]{}; const int32_t r = gString(c, id, v, s); s[128] = 0;
    fprintf(f, ",\"%s_result\":%d,\"%s\":", member, r, member);
    if (r == 0 && hasText(s)) text16(f, s); else fputs("null", f);
}
// These are distinct observations. A controller's plain value can be log-domain
// even when its human-readable formatter uses Hz. Never add display units to it.
inline void emitWriteDetails(FILE* f, void* c, const ControllerParameterInfo* p,
                             double requested, double observed, bool numeric, bool text) {
    if (!p || !c) return;
    fputs(",\"units\":", f); text16(f,p->units);
    fprintf(f,",\"step_count\":%d,\"display_status\":\"%s\"",p->stepCount,
            !numeric ? "no_readback" : text ? "plugin" : "no_text");
    double plain=0;
    if(numeric && gPlain(c,p->id,observed,&plain) && std::isfinite(plain)) {
        fputs(",\"plain_after\":",f);number(f,plain);
    }
    const auto verdict=classifyProbe(c,*p);
    if (verdict.need==ProbeNeed::None) emitDisplay(f,c,p->id,requested,"display_target");
    else fputs(",\"display_target\":null,\"target_formatter\":\"current_only\"",f);
}

// Writes members (no braces): "parameter_count", "parameters":[...], "formats":[...], "parses":[...], "complete".
// ctx null or !ctx->enabled: READ -- the setter is never called (R92); probe-needing parameters answer a status code.
inline bool emitValues(FILE* f, void* c, const Wire& w, ProbeCtx* ctx = nullptr) {
    const Table t = readTable(c);
    fprintf(f, "\"parameter_count\":%d,\"table_complete\":%s,\"parameters\":[", t.count, t.complete ? "true" : "false");
    if (!t.complete) { fputs("],\"formats\":[],\"parses\":[]", f); return false; }
    // One table and one read-only formatter classification per ID per exchange.
    // No cross-call reuse of current values, programs or controller handles.
    std::unordered_map<uint32_t, int32_t> index;
    if (!w.all || !w.formats.empty() || !w.parses.empty()) {
        index.reserve(t.infos.size());
        for (int32_t i = 0; i < t.count; ++i) index.emplace(t.infos[i].id, i);
    }
    auto lookup = [&](uint32_t id) -> const ControllerParameterInfo* {
        const auto it = index.find(id);
        return it == index.end() ? nullptr : &t.infos[it->second];
    };
    std::unordered_map<uint32_t, ProbeVerdict> verdicts;
    auto verdictFor = [&](const ControllerParameterInfo& p) {
        if (ctx && ctx->enabled) return classifyProbe(c, p);
        auto entry = verdicts.try_emplace(p.id);
        if (entry.second) entry.first->second = classifyProbe(c, p);
        return entry.first->second;
    };
    std::vector<int32_t> order;
    if (w.all) { for (int32_t i = w.offset; i < int32_t(t.infos.size()) && int32_t(order.size()) < w.limit; ++i) order.push_back(i); }
    else for (uint32_t id : w.ids) { auto it = index.find(id); order.push_back(it == index.end() ? -1 : it->second); }
    for (size_t k = 0; k < order.size(); ++k) {
        if (k) fputc(',', f);
        if (order[k] < 0) { fprintf(f, "{\"id\":%u,\"known\":false}", w.ids[k]); continue; }
        const auto& p = t.infos[size_t(order[k])];
        double v = 0; const bool haveV = gNormalized(c, p.id, &v);
        fprintf(f, "{\"id\":%u,\"known\":true,\"index\":%d,\"title\":", p.id, order[k]); text16(f, p.title);
        fputs(",\"short_title\":", f); text16(f, p.shortTitle);
        fputs(",\"units\":", f); text16(f, p.units);
        fprintf(f, ",\"step_count\":%d,\"default_normalized\":", p.stepCount); number(f, p.defaultNormalizedValue);
        fprintf(f, ",\"unit_id\":%d,\"flags\":%d,\"flag_names\":", p.unitId, p.flags); flagNames(f, p.flags);
        fputs(",\"normalized\":", f); if (haveV) number(f, v); else fputs("null", f);
        if (haveV) { emitDisplay(f, c, p.id, v, "display"); double plain = 0; fputs(",\"plain\":", f); if (gPlain(c, p.id, v, &plain)) number(f, plain); else fputs("null", f); }
        if (w.steps && p.stepCount == 0 && haveV && (!ctx || !ctx->enabled)) {
            // A missing formatter needs no range lookup. For the other cases
            // keep the whole page in this same read-only controller session.
            const auto verdict=verdictFor(p);
            fputs(",\"range\":",f);
            if (verdict.need!=ProbeNeed::None) fputs("null,\"formatter_ignores_requested_value\":true",f);
            else if(verdict.currentResult!=0 || !hasText(verdict.current))fputs("null",f);
            else {
                char16_t labels[3][129]{};
                bool complete=true;
                for(int j=0;j<3;++j)
                    if(gString(c,p.id,double(j)/2,labels[j])!=0 || !hasText(labels[j]))complete=false;
                if(!complete)fputs("null",f);
                else if(same16(labels[0],labels[1]) && same16(labels[1],labels[2]))
                    fputs("null,\"formatter_ignores_requested_value\":true",f);
                else {
                    fputc('[',f);
                    for(int j=0;j<3;++j){if(j)fputc(',',f);text16(f,labels[j]);}
                    fputc(']',f);
                }
            }
        }
        if (w.steps && p.stepCount > 0 && p.stepCount <= 128) {
            const ProbeVerdict verdict = verdictFor(p);
            if (const char* code = probeBlocked(verdict, ctx)) {   // R92 #1/#5: never identical labels presented as step labels
                fputs(",\"step_labels\":null", f); emitProbeBlocked(f, "step_labels", code, verdict);
            } else {
                const bool probing = verdict.need == ProbeNeed::Needs;
                ProbeSession probe(c, p.id, p.stepCount + 1, ctx);   // R92 #6: every step, cap from the request
                fputs(",\"step_labels\":[", f);
                for (int32_t s = 0; s <= p.stepCount; ++s) {
                    char16_t lab[129]{}; const double nv = double(s) / double(p.stepCount);
                    const int32_t r = probing ? probe.text(nv, lab) : gString(c, p.id, nv, lab); lab[128] = 0;
                    if (s) fputc(',', f);
                    if (r == 0 && hasText(lab)) text16(f, lab); else fputs("null", f);
                }
                fputc(']', f);
                if (probing) fprintf(f, ",\"step_labels_method\":\"probe_set_read_restore\",\"formatter_ignores_requested_value\":true,\"probe_sets\":%d,\"probe_restored\":%s", probe.sets, probe.finish() ? "true" : "false");
            }
        }
        fputc('}', f);
    }
    fputs("],\"formats\":[", f);
    for (size_t k = 0; k < w.formats.size(); ++k) {
        const auto& e = w.formats[k]; const ControllerParameterInfo* info = lookup(e.first);
        fprintf(f, "%s{\"id\":%u,\"known\":%s,\"normalized\":", k ? "," : "", e.first, info ? "true" : "false"); number(f, e.second);
        if (info) {
            const ProbeVerdict verdict = verdictFor(*info);
            if (const char* code = probeBlocked(verdict, ctx)) {
                fputs(",\"display_result\":null,\"display\":null", f); emitProbeBlocked(f, "display", code, verdict);
            } else if (verdict.need == ProbeNeed::Needs) {   // opted in: the plug-in formats only its current value -> probe
                ProbeSession probe(c, e.first, 1, ctx); char16_t s16[129]{}; const int32_t r = probe.text(e.second, s16); const bool back = probe.finish();
                fprintf(f, ",\"display_result\":%d,\"display\":", r); if (r == 0) text16(f, s16); else fputs("null", f);
                fprintf(f, ",\"display_method\":\"probe_set_read_restore\",\"formatter_ignores_requested_value\":true,\"probe_sets\":%d,\"probe_restored\":%s", probe.sets, back ? "true" : "false");
            } else emitDisplay(f, c, e.first, e.second, "display");
            double plain = 0; fputs(",\"plain\":", f); if (gPlain(c, e.first, e.second, &plain)) number(f, plain); else fputs("null", f);
        }
        fputc('}', f);
    }
    fputs("],\"parses\":[", f);
    for (size_t k = 0; k < w.parses.size(); ++k) {
        const auto& e = w.parses[k]; const ControllerParameterInfo* info = lookup(e.first);
        char16_t buf[128]{}; memcpy(buf, e.second.data(), e.second.size() * sizeof(char16_t));
        fprintf(f, "%s{\"id\":%u,\"known\":%s,\"text\":", k ? "," : "", e.first, info ? "true" : "false"); text16(f, buf);
        if (info) {
            double v = -1; const int32_t r = gValue(c, e.first, buf, &v); const bool parsed = r == 0 && std::isfinite(v) && v >= 0 && v <= 1;
            const ProbeVerdict verdict = verdictFor(*info);
            if (verdict.need == ProbeNeed::None) {
                fprintf(f, ",\"parse_result\":%d,\"normalized\":", r);
                if (parsed) { number(f, v); emitDisplay(f, c, e.first, v, "display_of_parsed"); } else fputs("null", f);
            } else if (const char* code = probeBlocked(verdict, ctx)) {
                // the plug-in's own parse answer stays; its display of the parsed value would be the current text: refused
                fprintf(f, ",\"parse_result\":%d,\"normalized\":", r); if (parsed) number(f, v); else fputs("null", f);
                fputs(",\"display_of_parsed\":null", f); emitProbeBlocked(f, "parse", code, verdict);
            } else {
                // opted in, Needs: the plug-in cannot parse (JUCE legacy parameter: kResultFalse) -> resolve by probing
                const int cap = info->stepCount > 0 ? info->stepCount + 2 : 64;   // every step (+ the re-read) / 2 ends + 60 bisection + re-read
                ProbeSession probe(c, e.first, cap, ctx); double pv = -1; const char* method = nullptr; const char* why = nullptr;
                const bool okp = probeParse(c, e.first, info->stepCount, buf, pv, method, why, probe);
                char16_t shown[129]{}; const int32_t sr = okp ? probe.text(pv, shown) : kFault; const bool back = probe.finish();
                fprintf(f, ",\"parse_result\":%d,\"plugin_parse_result\":%d,\"normalized\":", okp ? 0 : r, r);
                if (okp) number(f, pv); else fputs("null", f);
                fprintf(f, ",\"display_of_parsed_result\":%d,\"display_of_parsed\":", sr); if (sr == 0) text16(f, shown); else fputs("null", f);
                fprintf(f, ",\"parse_method\":\"%s\",\"formatter_ignores_requested_value\":true,\"probe_sets\":%d,\"probe_restored\":%s",
                        method ? method : "probe_set_read_restore", probe.sets, back ? "true" : "false");
                if (!okp) fprintf(f, ",\"probe_error\":\"%s\"", why ? why : "probe_unavailable");
            }
        }
        fputc('}', f);
    }
    fputc(']', f);
    return true;
}
// The restore failures of one call as a reply member (R92 #4): id, original and current normalized values.
inline void emitRestoreFailures(FILE* f, const ProbeCtx& ctx) {
    fputs(",\"restore_failures\":[", f);
    for (size_t k = 0; k < ctx.failures.size(); ++k) {
        const auto& x = ctx.failures[k];
        fprintf(f, "%s{\"id\":%u,\"original_normalized\":", k ? "," : "", x.id); number(f, x.original);
        fputs(",\"current_normalized\":", f); if (x.haveCurrent) number(f, x.current); else fputs("null", f);
        fputs(",\"restore_attempts\":2}", f);
    }
    fputc(']', f);
}

// Writes members: "unit_info":{...}|null,"program_change_parameters":[...],"midi_program_change_assignment":{...}.
inline void emitPrograms(FILE* f, void* c, const Wire& w) {
    void* units = nullptr;
    const int32_t qr = gQuery(c, unitInfoIid.b, &units);
    const bool haveUnits = qr == 0 && units;
    fprintf(f, "\"IUnitInfo_query_result\":%d,\"unit_info\":", qr);
    if (!haveUnits) fputs("null", f);
    else {
        const int32_t n = gUnitCount(units), lists = gListCount(units), selected = gSelectedUnit(units);
        fprintf(f, "{\"unit_count\":%d,\"selected_unit\":%d,\"units\":[", n, selected);
        for (int32_t i = 0; i >= 0 && i < n && i < 256; ++i) {
            UnitInfo u{}; const int32_t r = gUnitInfo(units, i, &u); u.name[127] = 0;
            fprintf(f, "%s{\"index\":%d,\"result\":%d", i ? "," : "", i, r);
            if (r == 0) { fprintf(f, ",\"id\":%d,\"parent\":%d,\"program_list_id\":%d,\"name\":", u.id, u.parentUnitId, u.programListId); text16(f, u.name); }
            fputc('}', f);
        }
        fprintf(f, "],\"program_list_count\":%d,\"program_lists\":[", lists);
        std::vector<ProgramListInfo> infos;
        for (int32_t i = 0; i >= 0 && i < lists && i < 256; ++i) {
            ProgramListInfo l{}; const int32_t r = gListInfo(units, i, &l); l.name[127] = 0;
            fprintf(f, "%s{\"index\":%d,\"result\":%d", i ? "," : "", i, r);
            if (r == 0) { infos.push_back(l); fprintf(f, ",\"id\":%d,\"program_count\":%d,\"name\":", l.id, l.programCount); text16(f, l.name); }
            fputc('}', f);
        }
        fputc(']', f);
        if (w.listSeen) {
            const ProgramListInfo* l = nullptr; for (auto& x : infos) if (x.id == w.list) l = &x;
            fprintf(f, ",\"names\":{\"list_id\":%d,\"known\":%s,\"offset\":%d,\"programs\":[", w.list, l ? "true" : "false", w.offset);
            if (l) for (int32_t i = w.offset; i < l->programCount && i - w.offset < w.limit; ++i) {
                char16_t name[129]{}; const int32_t r = gProgramName(units, l->id, i, name); name[128] = 0;
                fprintf(f, "%s{\"index\":%d,\"result\":%d,\"name\":", i > w.offset ? "," : "", i, r);
                if (r == 0) text16(f, name); else fputs("null", f);
                fputc('}', f);
            }
            fputs("]}", f);
        }
        fputc('}', f);
        gRelease(units);
    }
    const Table t = readTable(c);
    fprintf(f, ",\"parameter_count\":%d,\"program_change_parameters\":[", t.count);
    bool first = true;
    for (auto& p : t.infos) if (p.flags & (1 << 15)) {
        double v = 0; const bool have = gNormalized(c, p.id, &v);
        fprintf(f, "%s{\"id\":%u,\"title\":", first ? "" : ",", p.id); text16(f, p.title);
        fprintf(f, ",\"step_count\":%d,\"unit_id\":%d,\"normalized\":", p.stepCount, p.unitId); if (have) number(f, v); else fputs("null", f);
        if (have) emitDisplay(f, c, p.id, v, "display");
        fputc('}', f); first = false;
    }
    void* mapping = nullptr;
    const int32_t mr = gQuery(c, midiMappingIid.b, &mapping);
    fprintf(f, "],\"IMidiMapping_query_result\":%d,\"midi_program_change_assignment\":[", mr);
    if (mr == 0 && mapping) {
        bool any = false;
        for (int16_t ch = 0; ch < 16; ++ch) {
            uint32_t id = 0; const int32_t r = gMidiAssign(mapping, 0, ch, 130 /*kCtrlProgramChange*/, &id);
            if (r == 0) { fprintf(f, "%s{\"bus\":0,\"channel\":%d,\"parameter_id\":%u}", any ? "," : "", ch, id); any = true; }
        }
        gRelease(mapping);
    }
    fputc(']', f);
}

}  // namespace plugin_parameter_values
