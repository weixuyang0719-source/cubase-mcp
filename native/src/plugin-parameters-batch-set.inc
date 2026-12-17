#pragma once
#include "plugin-normalized-target.hpp"
#include "plugin-target-guard.hpp"
// Build 55 (Round 22 item 4b): many plug-in parameters set in ONE request, each by normalized value or by DISPLAY TEXT.
//
//   set_plugin_parameters:<epochHex>-<serial>:<slot0-15>:<entry>,<entry>,...
//     entry = <paramId>=<binary32 hex>       normalized value 0..1 (the set_plugin_parameter value field)
//           | <paramId>@<utf16 hex>          display text, resolved by the plug-in's own getParamValueByString
//                                            (IEditController slot 11) on the instance in the slot, then set as that
//                                            normalized value (1..127 UTF-16 units, 4 hex digits each, no NUL)
//
// Each entry runs the existing single-parameter writer (setPluginParameter: table identity, read-only/hidden refusal,
// durable journal, begin/perform/end through the official component handler, controller read-back) in order; an
// entry that fails does not stop the others. An entry whose value already holds answers unchanged (not a failure).
// Reply: results[] (one per entry: param_id, requested_display, resolved_normalized, display_after, and the single
// writer's own reply under "set"), count, set, unchanged, failed, ok (no entry failed). Insert slots: the
// writer's own scope. A write (never a registered read).
//
// D151 (plugin_target_identity_v1, plugin-target-guard.hpp), Insert form only, optional:
//   set_plugin_parameters:<epochHex>-<serial>:<slot0-15>:<entries>:expected_pid=<dec>:expected_root=<hex>:node=<hex>:controller=<hex>
// The slot instance this request acquires must be that project root / node / controller, checked BEFORE display texts
// are resolved on it and before any set (else write_attempted:false and nothing is set). Every entry and every restore
// then runs the guarded single writer, so each one re-checks the instance in the slot at its own acquisition. If the
// target is lost between entries (a plug-in pumping messages inside an edit call can let the host replace it), the
// entry that met the difference is refused before its setter and every later entry answers outcome "not_attempted"
// (never sent, never sent again): entries before it keep their own verified result. target_changed:true, ok:false.
//
// The INSTRUMENT of an instrument track (Round 22 decision: the batch covers instrument plug-in parameters too):
//   set_plugin_parameters:instrument:expected_pid=<pid>:expected_root=<hex>:track_id=<epochHex>-<serial>:node=<hex>:
//                         controller=<hex>:<entry>,<entry>,...
//   (the identity members of set_instrument_parameter). Display entries resolve on the instrument's own controller
//   before any set; each entry then runs the existing set_instrument_parameter writer (same-instance checks, journal,
//   begin/perform/end, deferred read-back). A deferred entry (DUNE 3 / HALion while stopped) stays pending as that
//   writer reports it, and the entries after it answer the writer's own conflict refusal (never a silent skip).
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace plugin_parameters_batch {
struct Entry { uint32_t id = 0; bool display = false; uint32_t bits = 0; std::u16string text; };
struct Wire { unsigned long long epoch = 0; unsigned serial = 0, slot = 0; std::vector<Entry> entries; plugin_target_guard::Guard guard; };

inline const char* parseEntries(const std::string& list, std::vector<Entry>& entries);
inline const char* parseHeadAndEntries(const std::vector<std::string>& parts, Wire& w);
inline const char* parse(const char* body, Wire& w) {
    using plugin_parameter_values::split;
    w = Wire{};
    if (!body || strlen(body) >= bridge_ceiling::kWireBytes) return "wire_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_WIRE_BYTES_TEXT "_bytes";
    // D151: the optional expected-target guard is the last four fields; the legacy text in front of it is unchanged.
    plugin_target_guard::Guard guard; std::string legacy;
    if (const char* e = plugin_target_guard::splitSuffix(body, legacy, guard)) return e;
    const auto parts = split(legacy, ':');
    if (parts.size() != 3) return "head_slot_entries_required";
    const char* error = parseHeadAndEntries(parts, w);
    if (!error) w.guard = guard;
    return error;
}
inline const char* parseHeadAndEntries(const std::vector<std::string>& parts, Wire& w) {
    using plugin_parameter_values::uintField; using plugin_parameter_values::hexField;
    const size_t dash = parts[0].find('-'); unsigned long long tmp = 0;
    if (dash == std::string::npos || !hexField(parts[0].substr(0, dash), 16, w.epoch) || !w.epoch ||
        !uintField(parts[0].substr(dash + 1), 0xffffffffull, tmp) || !tmp) return "head_must_be_epochhex_dash_serial";
    w.serial = unsigned(tmp);
    if (!uintField(parts[1], 15, tmp)) return "slot_0_to_15";
    w.slot = unsigned(tmp);
    return parseEntries(parts[2], w.entries);
}
inline const char* parseEntries(const std::string& list, std::vector<Entry>& entries) {
    using plugin_parameter_values::uintField; using plugin_parameter_values::hexField; using plugin_parameter_values::split;
    unsigned long long tmp = 0;
    if (list.empty()) return "entries_required";
    for (const auto& e : split(list, ',')) {
        Entry x; const size_t eq = e.find('='), at = e.find('@');
        const size_t cut = eq != std::string::npos && (at == std::string::npos || eq < at) ? eq : at;
        if (cut == std::string::npos || !uintField(e.substr(0, cut), 0xffffffffull, tmp)) return "entries_are_id_eq_binary32_hex_or_id_at_utf16_hex";
        x.id = uint32_t(tmp);
        const std::string v = e.substr(cut + 1);
        if (cut == eq) {
            unsigned long long bits = 0;
            if (!hexField(v, 8, bits)) return "entry_value_must_be_binary32_hex";
            float f; const uint32_t b32 = uint32_t(bits); memcpy(&f, &b32, 4);
            if (!std::isfinite(f) || f < 0.f || f > 1.f) return "entry_value_must_be_normalized_0_to_1";
            x.bits = b32;
        } else {
            x.display = true;
            if (v.empty() || v.size() % 4 || v.size() > 4 * 127) return "entry_display_text_1_to_127_utf16_units";
            for (size_t k = 0; k < v.size(); k += 4) {
                unsigned long long u = 0;
                if (!hexField(v.substr(k, 4), 4, u) || !u) return "entry_display_text_must_be_utf16_hex_no_nul";
                x.text.push_back(char16_t(u));
            }
        }
        for (const auto& y : entries) if (y.id == x.id) return "duplicate_parameter_id";
        entries.push_back(std::move(x));
        if (entries.size() > size_t(bridge_ceiling::kRequestItems)) return "entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT;
    }
    if (entries.empty()) return "entries_required";
    return nullptr;
}

// Instrument form: the identity head of set_instrument_parameter, then the entries.
struct InstrumentWire { unsigned pid = 0; unsigned long long root = 0, epoch = 0, node = 0, controller = 0; unsigned serial = 0; std::vector<Entry> entries; };
inline const char* parseInstrument(const char* body, InstrumentWire& w) {
    w = InstrumentWire{};
    if (!body || strlen(body) >= bridge_ceiling::kWireBytes) return "wire_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_WIRE_BYTES_TEXT "_bytes";
    int consumed = 0;
    if (sscanf(body, "instrument:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:node=%llx:controller=%llx:%n",
               &w.pid, &w.root, &w.epoch, &w.serial, &w.node, &w.controller, &consumed) != 6 || !consumed ||
        !w.pid || !w.root || !w.epoch || !w.serial || !w.node || !w.controller) return "instrument_head_expected_pid_root_track_id_node_controller_required";
    char canonical[256]{};
    snprintf(canonical, sizeof(canonical), "instrument:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:node=%llx:controller=%llx:",
             w.pid, w.root, w.epoch, w.serial, w.node, w.controller);
    if (strlen(canonical) != size_t(consumed) || strncmp(body, canonical, size_t(consumed))) return "instrument_head_not_canonical_lowercase_hex";
    return parseEntries(body + consumed, w.entries);
}
inline std::string instrumentSingleWire(const InstrumentWire& w, uint32_t id, uint32_t bits) {
    char s[256]{};
    snprintf(s, sizeof(s), "set_instrument_parameter:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:node=%llx:controller=%llx:param=%u:value=%08x",
             w.pid, w.root, w.epoch, w.serial, w.node, w.controller, unsigned(id), unsigned(bits));
    return s;
}
inline std::string singleWire(const Wire& w, uint32_t id, uint32_t bits) {
    char s[128]{};
    snprintf(s, sizeof(s), "set_plugin_parameter:%llx-%u:%u:%u:%08x", w.epoch, w.serial, w.slot, unsigned(id), unsigned(bits));
    std::string out = s;
    // D151: every entry (and every restore) carries the request's guard to the single writer.
    if (w.guard.present) { out.push_back(':'); out += plugin_target_guard::wire(w.guard); }
    return out;
}
inline uint32_t bitsOf(double normalized) { float f = float(normalized); uint32_t b = 0; memcpy(&b, &f, 4); return b; }

// Build 56 (R97): a display-text entry is kept only when the plug-in's own display AFTER the write says what was asked.
// getParamValueByString may accept a text it mis-reads (the SDK default reads the leading number as the normalized
// value; live: "1.4 s" -> 1.4e-12 s, "1/1" -> 1/64, "0.5 dB" -> normalized 0.5). Rule:
//   * texts are compared folded (trimmed, inner whitespace removed around the unit, ASCII case-insensitive, U+2212 = '-');
//   * equal folded texts match (option names: exact, case-insensitive);
//   * otherwise both must start with a number: the units must be equal, or convertible within one family (s/ms,
//     Hz/kHz); a request without a unit takes the display's unit; the numbers must agree within the display's own
//     resolution (half a unit of its last shown decimal) -- e.g. "-6 dB" matches "-6.00 dB", "1.4 s" matches "1400 ms";
//   * anything else is a mismatch: the previous value is restored with the same writer and the entry is refused with
//     the plug-in's accepted forms (its option names for a stepped parameter, or display examples across the range).
inline std::string fold(const char16_t* s) {
    std::string o;
    for (; s && *s; ++s) {
        char16_t c = *s;
        if (c == 0x2212) c = u'-';
        if (c == u' ' || c == u'\t' || c == 0xa0) continue;
        if (c < 0x80) o += char(tolower(int(c)));
        else if (c < 0x800) { o += char(0xc0 | (c >> 6)); o += char(0x80 | (c & 0x3f)); }
        else { o += char(0xe0 | (c >> 12)); o += char(0x80 | ((c >> 6) & 0x3f)); o += char(0x80 | (c & 0x3f)); }
    }
    return o;
}
struct Num { bool ok = false; double v = 0; int decimals = 0; std::string unit; };
inline Num number(const std::string& s) {
    Num n; size_t i = 0;
    std::string num;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) { num.push_back(s[i]); ++i; }
    const size_t d0 = i;
    while (i < s.size() && isdigit((unsigned char)s[i])) { num.push_back(s[i]); ++i; }
    size_t whole = i - d0;
    // Build 57 (R101): thousands separators ("1,200 Hz", "10,000.5 ms") -- strictly 1..3 leading digits followed by ,DDD groups.
    if (whole >= 1 && whole <= 3) {
        while (i + 3 < s.size() && s[i] == ',' &&
               isdigit((unsigned char)s[i + 1]) && isdigit((unsigned char)s[i + 2]) && isdigit((unsigned char)s[i + 3]) &&
               (i + 4 == s.size() || !isdigit((unsigned char)s[i + 4]))) {
            num.append(s, i + 1, 3);
            i += 4;
            whole += 3;
        }
    }
    int dec = 0;
    if (i < s.size() && s[i] == '.') {
        num.push_back('.'); ++i;
        const size_t f0 = i;
        while (i < s.size() && isdigit((unsigned char)s[i])) { num.push_back(s[i]); ++i; }
        dec = int(i - f0);
    }
    if (!whole && !dec) return n;
    n.v = strtod(num.c_str(), nullptr); n.decimals = dec; n.unit = s.substr(i); n.ok = std::isfinite(n.v);
    return n;
}
inline bool unitScale(const std::string& u, const char*& family, double& scale) {
    static const struct { const char* u; const char* f; double k; } t[] = {
        {"s", "s", 1}, {"sec", "s", 1}, {"ms", "s", 1e-3}, {"hz", "hz", 1}, {"khz", "hz", 1e3}};
    for (const auto& e : t) if (u == e.u) { family = e.f; scale = e.k; return true; }
    return false;
}
// true = the display says what was requested; why = the mismatch class otherwise.
inline bool displayMatches(const char16_t* requested, const char16_t* shown, const char** why) {
    *why = nullptr;
    const std::string a = fold(requested), b = fold(shown);
    if (a == b) return true;
    const Num x = number(a), y = number(b);
    if (!x.ok || !y.ok) { *why = "option_or_text_differs"; return false; }
    double want = x.v;
    if (!x.unit.empty() && x.unit != y.unit) {
        const char *fx = nullptr, *fy = nullptr; double kx = 1, ky = 1;
        if (!unitScale(x.unit, fx, kx) || !unitScale(y.unit, fy, ky) || strcmp(fx, fy)) { *why = "unit_differs"; return false; }
        want = x.v * kx / ky;
    }
    const double tol = 0.5 * pow(10.0, -y.decimals) + 1e-9 * fabs(y.v);
    if (fabs(want - y.v) <= tol) return true;
    *why = "value_differs_beyond_the_display_resolution"; return false;
}
// The accepted forms the plug-in itself displays: option names of a stepped parameter (<= 128 steps), else examples.
inline void emitAcceptedForms(FILE* f, void* controller, uint32_t id) {
    instrument_parameter_edit::Parameter p;
    const bool known = instrument_parameter_edit::observe(controller, id, p);
    const int steps = known ? p.info.stepCount : 0;
    const bool options = steps > 0 && steps <= 128;
    std::vector<std::u16string> seen;
    fputs(",\"accepted_forms\":{\"kind\":", f); fputs(options ? "\"options\"" : "\"examples\"", f); fputs(",\"values\":[", f);
    const int n = options ? steps + 1 : 5;
    for (int k = 0; k < n; ++k) {
        const double v = options ? double(k) / steps : k / 4.0;
        char16_t s[129] = {};
        if (k) fputc(',', f);
        if (plugin_parameter_values::gString(controller, id, v, s) == 0) { s[128] = 0; plugin_parameter_values::text16(f, s, 128); seen.emplace_back(s); }
        else fputs("null", f);
    }
    bool allSame = seen.size() > 1;
    for (const auto& s : seen) allSame = allSame && s == seen[0];
    fputs("]", f);
    if (allSame) fputs(",\"note\":\"the plug-in formats only its current value; these are not distinct forms\"", f);
    fputs("}", f);
}
// Build 56 (R99) offline seams: a test supplies the slot's controller and the single writer (production: both null).
struct Seams { BridgeUnknown* (*controller)() = nullptr; void (*write)(FILE*, const char* wire, PluginSetStatus*) = nullptr; };
inline Seams& seams() { static Seams s; return s; }
}  // namespace plugin_parameters_batch

// The instrument form: display entries resolved on the instrument's own controller (the instance the head names),
// then one set_instrument_parameter run per entry; a display entry whose display after the write differs is restored.
static void setInstrumentParametersBatch(FILE* f, void* channels, unsigned long long requestId, const char* body, bool guiLease) {
    namespace pb = plugin_parameters_batch;
    namespace ipe = instrument_parameter_edit;
    pb::InstrumentWire w;
    if (const char* e = pb::parseInstrument(body, w)) { controlError(f, e); return; }
    if (w.pid != GetCurrentProcessId() || !controlEpoch || w.epoch != controlEpoch || !guiLease || !channels || !ipe::activeRootIs(uintptr_t(w.root))) {
        controlError(f, "fresh_Instrument_project_channel_device_and_controller_required"); return;
    }
    StripStandardSelector selector{}; selector.epoch = w.epoch; selector.serial = w.serial; selector.slot = 0; selector.child = 0;
    // Acquires the instrument's controller and checks it is the instance the head names.
    auto acquire = [&](StripStandardTarget& target, const char** reason) {
        if (!mixerInstrumentParameterAcquire(channels, selector, target, reason)) return false;
        if (reinterpret_cast<uintptr_t>(target.nodeIdentity) != w.node || reinterpret_cast<uintptr_t>(target.controllerIdentity) != w.controller) {
            *reason = "instrument_parameter_instance_changed_refresh_slots"; return false;
        }
        return true;
    };
    struct Rel { StripStandardTarget& t; ~Rel() { stripStandardRelease(t); } };
    // Build 57: acquire the instrument controller ONCE for the whole batch (was 2x per entry = 1,200 acquires for 600 entries)
    // Build the parameter ID/index map once per request. The normal writer still
    // reads the fresh row and value on the same device before and after each gesture.
    StripStandardTarget target; const char* reason = nullptr; Rel rel{target};
    LARGE_INTEGER qpcStart{}, qpcBound{}, qpcFrequency{};
    QueryPerformanceFrequency(&qpcFrequency);
    QueryPerformanceCounter(&qpcStart);
    if (!acquire(target, &reason)) { controlError(f, reason ? reason : "instrument_parameter_controller_unavailable"); return; }
    QueryPerformanceCounter(&qpcBound);
    if (qpcFrequency.QuadPart>0)
        fprintf(f,"\"batch_bind_us\":%lld,", (qpcBound.QuadPart-qpcStart.QuadPart)*1000000LL / qpcFrequency.QuadPart);
    std::vector<double> resolved(w.entries.size(), -1.0), previous(w.entries.size(), -1.0);
    for (size_t k = 0; k < w.entries.size(); ++k) {
        auto& e = w.entries[k];
        double before = -1;
        if (plugin_parameter_values::gNormalized(target.controller, e.id, &before) && std::isfinite(before)) previous[k] = before;
        if (!e.display) { float v; memcpy(&v, &e.bits, 4); resolved[k] = v; continue; }
        std::u16string text = e.text; double value = -1;
        const int32_t r = plugin_parameter_values::gValue(target.controller, e.id, &text[0], &value);
        if (r != 0 || !std::isfinite(value) || value < 0 || value > 1) {
            fprintf(f, "\"write_attempted\":false,\"failed_entry\":%zu,\"param_id\":%u,\"getParamValueByString_result\":%d", k + 1, unsigned(e.id), int(r));
            pb::emitAcceptedForms(f, target.controller, e.id); fputc(',', f);
            controlError(f, "display_text_not_parsed_by_the_plugin_nothing_set");
            return;
        }
        resolved[k] = value; e.bits = pb::bitsOf(value);
    }
    struct ParamMeta { ControllerParameterInfo info{}; ipe::ParameterIndex position{}; unsigned matches = 0; };
    std::unordered_map<uint32_t, ParamMeta> metaMap;
    bool metaReady = false;
    {
        const int pCount = slot<int32_t(*)(void*)>(target.controller, 8)(target.controller);
        if (pCount >= 1 && pCount <= 65536) {
            metaReady = true;
            try {
                metaMap.reserve((size_t)pCount);
                for (int idx = 0; idx < pCount; ++idx) {
                    ControllerParameterInfo info{};
                    if (slot<Result(*)(void*, int32_t, ControllerParameterInfo*)>(target.controller, 9)(target.controller, idx, &info) != OK) {
                        metaReady = false; break;
                    }
                    auto& m = metaMap[info.id];
                    m.info = info;
                    m.position = {pCount, idx};
                    ++m.matches;
                }
            } catch (...) { metaMap.clear(); metaReady = false; }
        }
    }
    const bool batchPendingClean = !collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any();
    fputs("\"operation\":\"set_plugin_parameters\",\"section\":\"Instrument\",\"results\":[", f);
    size_t setCount = 0, unchanged = 0, failed = 0, deferred = 0, mismatched = 0, notAttempted = 0;
    // D151: once the single writer has refused an entry because the instrument named by the head is no longer the one
    // on the track (its own same-instance check, before any edit call), the remaining entries are not run: each would
    // pay a full project-tree acquisition on the GUI thread only to be refused the same way, and none may be written
    // to the replacement. They answer outcome "not_attempted" (submitted:false). Entries before it keep their result.
    bool targetLost = false;
    auto instanceGone = [](const ipe::RunStatus& s) {
        static const char* const codes[] = {"instrument_parameter_instance_changed_refresh_slots", "formal_Instrument_slot_is_empty",
                                            "exact_Mixer_Instrument_channel_unavailable"};
        if (s.ok || s.submitted || !s.error) return false;
        for (const char* c : codes) if (!strcmp(s.error, c)) return true;
        return false;
    };
    for (size_t k = 0; k < w.entries.size(); ++k) {
        const auto& e = w.entries[k];
        if (k) fputc(',', f);
        fprintf(f, "{\"param_id\":%u,\"requested_display\":", unsigned(e.id));
        if (e.display) plugin_parameter_values::text16(f, e.text.c_str(), 127); else fputs("null", f);
        fputs(",\"resolved_normalized\":", f); plugin_parameter_values::number(f, resolved[k]);
        fputs(",\"previous_normalized\":", f); if (previous[k] >= 0) plugin_parameter_values::number(f, previous[k]); else fputs("null", f);
        fputs(",\"set\":{", f);
        if (targetLost) {
            fputs("\"ok\":false,\"write_attempted\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f);
            jsonString(f, plugin_target_guard::notAttempted);
            fputs("},\"display_after\":null,\"normalized_after\":null,\"outcome\":\"not_attempted\"}", f);
            ++notAttempted;
            continue;
        }
        bool fastSame = false;
        double fastNow = -1.0;
        const auto meta = metaMap.find(e.id);
        const auto* hint = metaReady && meta != metaMap.end() && meta->second.matches == 1
            ? &meta->second.position : nullptr;
        if (metaReady && batchPendingClean && deferred == 0 && !ipe::deferredPending() && !failed && !mismatched && ipe::activeRootIs(uintptr_t(w.root))) {
            if (hint) {
                const auto& info = meta->second.info;
                if (info.stepCount >= 0 && std::isfinite(info.defaultNormalizedValue) && !(info.flags & (2 | 16 | (1 << 15)))) {
                    const double desired = plugin_normalized_target::fromWire(pluginBitsToFloat(e.bits), info.stepCount);
                    if (desired >= 0.0 && desired <= 1.0 &&
                        plugin_parameter_values::gNormalized(target.controller, e.id, &fastNow) &&
                        std::isfinite(fastNow) && fastNow >= 0.0 && fastNow <= 1.0 &&
                        fabs(desired - fastNow) <= 1e-7) {
                        fastSame = true;
                    }
                }
            }
        }
        ipe::RunStatus st{};
        if (fastSame) {
            fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":\"no_change_requested\"}", f);
            st = ipe::RunStatus{false, false, false, "no_change_requested"};
        } else {
            const std::string single = pb::instrumentSingleWire(w, e.id, e.bits);
            ipe::run(f, channels, requestId, single.c_str(), guiLease, hint, &target);
            st = ipe::lastRun();
        }
        if (!fastSame && instanceGone(st)) {
            targetLost = true;
            fputs(",\"display_after\":null,\"normalized_after\":null,\"outcome\":\"refused_target_changed\"}", f);
            ++failed;
            continue;
        }
        const bool same = fastSame || (!st.ok && st.error && !strcmp(st.error, "no_change_requested"));
        bool mismatch = false;
        fputs(",\"display_after\":", f);
        {
            char16_t after[129] = {}; double now = fastSame ? fastNow : -1.0;
            void* ctrl = nullptr;
            StripStandardTarget freshTarget; const char* fReason = nullptr; Rel freshRel{freshTarget};
            if (fastSame || st.ok || same) ctrl = target.controller;
            else if (acquire(freshTarget, &fReason)) ctrl = freshTarget.controller;
            const bool numeric = ctrl && (fastSame || plugin_parameter_values::gNormalized(ctrl, e.id, &now))
                                 && now >= 0 && now <= 1;
            const bool have = numeric && plugin_parameter_values::gString(ctrl, e.id, now, after) == 0
                              && plugin_parameter_values::hasText(after);
            if (have) { after[128] = 0; plugin_parameter_values::text16(f, after, 128); } else fputs("null", f);
            fputs(",\"normalized_after\":", f); if (numeric) plugin_parameter_values::number(f, now); else fputs("null", f);
            ControllerParameterInfo current{};
            const bool known = ctrl && hint && plugin_parameter_values::gInfo(ctrl,hint->index,&current)==0 &&
                               current.id==e.id;
            plugin_parameter_values::emitWriteDetails(f,ctrl,known ? &current : nullptr,
                                                       resolved[k],now,numeric,have);
            if (e.display && (st.ok || same) && !st.deferred) {
                const char* why = nullptr;
                mismatch = !have || !pb::displayMatches(e.text.c_str(), after, &why);
                fprintf(f, ",\"display_verified\":%s", mismatch ? "false" : "true");
                if (mismatch) {
                    fputs(",\"display_mismatch\":", f); jsonString(f, have ? why : "display_after_unreadable");
                    if (have) pb::emitAcceptedForms(f, ctrl, e.id);
                }
            }
        }
        if (mismatch && st.ok) {   // restore the previous value through the same writer
            fputs(",\"restore\":{", f);
            if (previous[k] >= 0) {
                const std::string back = pb::instrumentSingleWire(w, e.id, pb::bitsOf(previous[k]));
                ipe::run(f, channels, requestId, back.c_str(), guiLease, hint, &target);
            } else fputs("\"ok\":false,\"error\":\"previous_value_unknown\"}", f);
            fprintf(f, ",\"restored\":%s", previous[k] >= 0 && ipe::lastRun().ok ? "true" : "false");
            if (previous[k] >= 0 && instanceGone(ipe::lastRun())) {
                // D151: the instrument changed between this entry's set and its restore; the restore was refused by the
                // writer's same-instance check (never sent to the replacement). Nothing further is run.
                targetLost = true;
                fputs(",\"restore_refused_target_changed\":true,\"value_left_on_previous_instance\":true", f);
            }
        }
        if (mismatch) ++mismatched; else if (st.ok) ++setCount; else if (same) ++unchanged; else if (st.deferred) ++deferred; else ++failed;
        fprintf(f, ",\"outcome\":\"%s\"}", mismatch ? "refused_display_mismatch" : st.ok ? "set" : same ? "unchanged" : st.deferred ? "deferred_pending" : "failed");
    }
    const bool bad = failed || deferred || mismatched;
    fprintf(f, "],\"count\":%zu,\"set_count\":%zu,\"unchanged\":%zu,\"deferred_pending\":%zu,\"display_mismatch\":%zu,\"failed\":%zu,"
               "\"display_resolution\":\"IEditController::getParamValueByString on the instrument's controller, before any set; kept only when the display after the write matches\","
               "\"per_entry_writer\":\"set_instrument_parameter\",\"target_changed\":%s,\"not_attempted\":%zu,\"ok\":%s,\"error\":",
            w.entries.size(), setCount, unchanged, deferred, mismatched, failed, targetLost ? "true" : "false", notAttempted, bad ? "false" : "true");
    {   // null when nothing failed (jsonString(nullptr) would write "")
        const char* error = mismatched ? "display_text_not_reproduced_by_the_plugin_see_accepted_forms" : failed ? "one_or_more_entries_failed_see_results"
                          : deferred ? "one_entry_deferred_settle_with_settle_instrument_parameter" : nullptr;
        if (error) jsonString(f, error); else fputs("null", f);
    }
    fputc('}', f);
}

static void setPluginParametersBatch(FILE* f, void* channels, unsigned long long requestId, const char* op, bool guiLease = false) {
    namespace pb = plugin_parameters_batch;
    if (!strncmp(op, "set_plugin_parameters:instrument:", 33)) { setInstrumentParametersBatch(f, channels, requestId, op + strlen("set_plugin_parameters:"), guiLease); return; }
    pb::Wire w;
    if (const char* e = pb::parse(op + strlen("set_plugin_parameters:"), w)) { controlError(f, e); return; }
    if (!controlEpoch || w.epoch != controlEpoch) { controlError(f, "stale_session_track_id"); return; }
    BridgeUnknown* project = nullptr; BridgeUnknown* ctrl = nullptr;
    const auto& seam = pb::seams();
    auto releaseAll = [&] { if (ctrl) ctrl->release(); if (project) project->release(); };
    auto writeOne = [&](const std::string& wire, PluginSetStatus* st) { if (seam.write) seam.write(f, wire.c_str(), st); else setPluginParameter(f, channels, requestId, wire.c_str(), st); };
    if (seam.controller) ctrl = seam.controller();
    else {
        project = pluginCurrentProjectIdentity();
        if (!project) { controlError(f, "no_current_project_identity"); return; }
        PluginSlotRef ref;
        if (!pluginLocateOccupiedSlot(channels, w.serial, int(w.slot), &ref)) { releaseAll(); controlError(f, "no_plugin_in_that_slot"); return; }
        Result qr = -1, ar = -1; const char* source = nullptr;
        ctrl = acquiredPluginController(ref.plugin, &qr, &ar, &source);
        // D151: the guard on the instance this request acquired, before any display text is resolved on its
        // controller and before any set. (The refusal members already say write_attempted:false, nothing submitted.)
        if (ctrl) if (const char* changed = pluginTargetGuardCheck(f, w.guard, ref.plugin, ctrl)) { releaseAll(); controlError(f, changed); return; }
    }
    if (!ctrl) { releaseAll(); controlError(f, "controller_unavailable"); return; }
    // Display text -> normalized for every display entry BEFORE any set: an entry the plug-in cannot parse refuses the
    // whole request with nothing written.
    std::vector<double> resolved(w.entries.size(), -1.0), previous(w.entries.size(), -1.0);
    for (size_t k = 0; k < w.entries.size(); ++k) {
        auto& e = w.entries[k];
        double before = -1;
        if (plugin_parameter_values::gNormalized(ctrl, e.id, &before) && std::isfinite(before)) previous[k] = before;
        if (!e.display) { float v; memcpy(&v, &e.bits, 4); resolved[k] = v; continue; }
        std::u16string text = e.text; double value = -1;
        const int32_t r = plugin_parameter_values::gValue(ctrl, e.id, &text[0], &value);
        if (r != 0 || !std::isfinite(value) || value < 0 || value > 1) {
            fprintf(f, "\"write_attempted\":false,\"failed_entry\":%zu,\"param_id\":%u,\"getParamValueByString_result\":%d", k + 1, unsigned(e.id), int(r));
            pb::emitAcceptedForms(f, ctrl, e.id); fputc(',', f);
            releaseAll();
            controlError(f, "display_text_not_parsed_by_the_plugin_nothing_set");
            return;
        }
        resolved[k] = value; e.bits = pb::bitsOf(value);
    }
    fputs("\"operation\":\"set_plugin_parameters\",\"results\":[", f);
    size_t setCount = 0, unchanged = 0, failed = 0, mismatched = 0, notAttempted = 0;
    // D151: set when a guarded entry (or its restore) found another instance in the slot. From then on nothing is
    // sent: the controller this request holds is no longer known to be the slot's, so it is not written and its
    // values are not reported as the slot's.
    bool targetLost = false, anyAttempted = false; const char* targetLostCode = nullptr;
    for (size_t k = 0; k < w.entries.size(); ++k) {
        const auto& e = w.entries[k];
        if (k) fputc(',', f);
        fprintf(f, "{\"param_id\":%u,\"requested_display\":", unsigned(e.id));
        if (e.display) plugin_parameter_values::text16(f, e.text.c_str(), 127); else fputs("null", f);
        fputs(",\"resolved_normalized\":", f); plugin_parameter_values::number(f, resolved[k]);
        fputs(",\"previous_normalized\":", f); if (previous[k] >= 0) plugin_parameter_values::number(f, previous[k]); else fputs("null", f);
        fputs(",\"set\":{", f);
        if (targetLost) {
            fputs("\"ok\":false,\"write_attempted\":false,\"setter_called\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f);
            jsonString(f, plugin_target_guard::notAttempted);
            fputs("},\"display_after\":null,\"normalized_after\":null,\"outcome\":\"not_attempted\"}", f);
            ++notAttempted;
            continue;
        }
        PluginSetStatus st;
        const std::string single = pb::singleWire(w, e.id, e.bits);
        writeOne(single, &st);
        anyAttempted = anyAttempted || st.attempted;
        if (st.targetChanged || (w.guard.present && !st.attempted && plugin_target_guard::isRefusal(st.error))) {
            // Refused before its setter by the guard. Not a parameter failure: the target is gone.
            targetLost = true; targetLostCode = st.error ? st.error : plugin_target_guard::instanceChanged;
            fputs(",\"display_after\":null,\"normalized_after\":null,\"outcome\":\"refused_target_changed\"}", f);
            ++failed;
            continue;
        }
        const bool same = !st.ok && st.error && !strcmp(st.error, "no_change_requested");
        char16_t after[129] = {};
        double now = -1;
        const bool numeric = plugin_parameter_values::gNormalized(ctrl, e.id, &now) && now >= 0 && now <= 1;
        const bool have = numeric && plugin_parameter_values::gString(ctrl, e.id, now, after) == 0
                          && plugin_parameter_values::hasText(after);
        fputs(",\"display_after\":", f);
        if (have) { after[128] = 0; plugin_parameter_values::text16(f, after, 128); } else fputs("null", f);
        fputs(",\"normalized_after\":", f); if (numeric) plugin_parameter_values::number(f, now); else fputs("null", f);
        plugin_parameter_values::emitWriteDetails(f,ctrl,st.hasInfo ? &st.published : nullptr,
                                                 resolved[k],now,numeric,have);
        bool mismatch = false;
        if (e.display && (st.ok || same)) {
            const char* why = nullptr;
            mismatch = !have || !pb::displayMatches(e.text.c_str(), after, &why);
            fprintf(f, ",\"display_verified\":%s", mismatch ? "false" : "true");
            if (mismatch) { fputs(",\"display_mismatch\":", f); jsonString(f, have ? why : "display_after_unreadable"); if (have) pb::emitAcceptedForms(f, ctrl, e.id); }
        }
        if (mismatch && st.ok) {   // restore the previous value through the same writer
            fputs(",\"restore\":{", f);
            PluginSetStatus back;
            if (previous[k] >= 0) writeOne(pb::singleWire(w, e.id, pb::bitsOf(previous[k])), &back);
            else fputs("\"ok\":false,\"error\":\"previous_value_unknown\"}", f);
            fprintf(f, ",\"restored\":%s", back.ok ? "true" : "false");
            anyAttempted = anyAttempted || back.attempted;
            if (back.targetChanged || (w.guard.present && !back.attempted && plugin_target_guard::isRefusal(back.error))) {
                // D151: the instance changed between this entry's set and its restore. The restore was refused before
                // its setter (it is never sent to the new instance); the value set on the previous instance stays as
                // reported in "set". Said plainly, and nothing further is sent.
                targetLost = true; targetLostCode = back.error ? back.error : plugin_target_guard::instanceChanged;
                fputs(",\"restore_refused_target_changed\":true,\"value_left_on_previous_instance\":true", f);
            }
        }
        if (mismatch) ++mismatched; else if (st.ok) ++setCount; else if (same) ++unchanged; else ++failed;
        fprintf(f, ",\"outcome\":\"%s\"}", mismatch ? "refused_display_mismatch" : st.ok ? "set" : same ? "unchanged" : "failed");
    }
    releaseAll();
    fprintf(f, "],\"count\":%zu,\"set_count\":%zu,\"unchanged\":%zu,\"display_mismatch\":%zu,\"failed\":%zu,"
               "\"display_resolution\":\"IEditController::getParamValueByString on the slot instance, before any set; kept only when the display after the write matches\","
               "\"per_entry_writer\":\"set_plugin_parameter\",",
            w.entries.size(), setCount, unchanged, mismatched, failed);
    if (w.guard.present) {
        // D151. A guarded request that reaches this point passed the guard at acquisition. write_attempted is about
        // the request as a whole: some entry (or restore) reached its first edit call.
        fprintf(f, "\"target_changed\":%s,\"not_attempted\":%zu,\"write_attempted\":%s", targetLost ? "true" : "false", notAttempted,
                anyAttempted ? "true" : "false");
        if (!targetLost) plugin_target_guard::emitVerifiedMember(f, w.guard, "at_batch_acquisition_and_at_every_entry");
        else fprintf(f, ",\"target_guard\":{\"protocol\":\"%s\",\"verified\":false,\"checked\":\"at_every_entry\"}", plugin_target_guard::capabilityFlag);
        fputc(',', f);
    }
    fprintf(f, "\"ok\":%s,\"error\":", failed || mismatched ? "false" : "true");
    {   // null when nothing failed (jsonString(nullptr) would write "")
        const char* error = targetLost ? targetLostCode : mismatched ? "display_text_not_reproduced_by_the_plugin_see_accepted_forms" : failed ? "one_or_more_entries_failed_see_results" : nullptr;
        if (error) jsonString(f, error); else fputs("null", f);
    }
    fputc('}', f);
}
