#pragma once
// Deploy 34. Two generic operations, both dispatched from writeSnapshot.
//
// (1) transaction:items=<hex op>,<hex op>,...[:continue_on_error=1]
//     ONE exchange carries up to 256 bridge operations (any family, reads and writes mixed). Each item is run
//     through writeSnapshot exactly as if it had arrived alone -- the same modal guard, pending-receipt gates,
//     pre-write refusals and read-backs apply -- back to back on the UI thread, with no mailbox round trip, no
//     archive, no publish and no client wake-up between items. Item k may name a value from an EARLIER item's
//     reply as ${j.field} (1-based j < k): the first "field": value member of reply j, string or scalar, is
//     substituted verbatim (strings without quotes), e.g. event_id=${1.new_event_ref}.
//     On the first item whose reply is not "ok":true the transaction stops (unless continue_on_error=1) and
//     reports items 1..k. Each item keeps its own receipt. (Deploy 34 had no host undo bracket; Deploy 35 adds
//     undo=single below.)
//     A transaction item may not itself be a transaction.
//
// (2) inspect_registered_parameters:object=<hex>[:offset=<hex>]
//     READ ONLY, no call into the host. Steinberg objects register named parameters through 0x46cf2f0
//     (allocate, set id via vt+0xc8, then 0x46cd970 appends {Param*, std::string name} -- 0x28-byte rows -- to the
//     container's vector whose first/last/end words are this+0x28/+0x30/+0x38; measured from 0x46cd970's
//     push_back: `mov rdx,[r15+0x30]; cmp rdx,[r15+0x38]`). This op validates that vector by memory reads only and
//     dumps each row: name, parameter object, its vtable RVA and its first 0x40 bytes, so the live agent can find
//     which bytes move when Musical Mode / original tempo / the tempo-track flag are toggled by hand.
//
// Deploy 35: transaction:items=...[:undo=single|per_item][:label=<hex UTF-8>][:continue_on_error=1]
//     undo=single (the default) leaves ONE project-history entry for the whole transaction, named by `label`
//     (default "MCP transaction (N items)"): every item still runs, submits and verifies exactly as alone, then
//     the entries the items pushed are folded into the oldest of them (bridge-undo-fold.hpp). One host Undo
//     reverts all of them, one Redo replays all of them. If the fold cannot be done the reply says why and
//     reports undo_entries: N (the per-item entries are left as Cubase made them).
//     MixConsole changes go to the MixConsole's own history and are not folded (at most one entry per history
//     is the goal; only the project history is folded here).
// apply_to_set:targets=<id>,<id>,...:template=<hex op with ${target} / ${index}>[same trailing fields]
//     expands the template once per target and runs the result as one transaction (same bracket).
//
// Deploy 36: ...[:on_error=rollback|keep]. undo=single now opens ONE shared host edit aggregate in mode 1
//     (bridge-edit-ambient.hpp): every family's Submit joins it (executes at once, so read-backs and later items
//     see the change), and the transaction ends with ONE Submit -> one project-history entry (undo_mode "shared").
//     A family that cannot join pushes its own entry; the stack is put back in execution order and the build-35
//     fold makes it one entry (undo_mode "merged"); if the aggregate cannot be opened at all the whole transaction
//     uses the build-35 fold and says why (shared_unavailable). The first failing item stops the transaction;
//     on_error=rollback (default) undoes everything that ran (ambient macro undo + host Undo of pushed entries),
//     on_error=keep commits what ran as one entry. No item / target count cap (the old 256 limits are gone).
//     A receipt left by an earlier item no longer blocks later items (item_receipts_left lists them); receipts
//     pending before the transaction still block. Reply adds undo_mode, rolled_back, joined_submits, timings.
// (The "up to 256" in (1) above is historical; there is no cap now.)
#include <algorithm>
#include <string>
#include <vector>
#include "bridge-undo-fold.hpp"
#include "bridge-edit-ambient.hpp"
#include "bridge-collection-ceiling.hpp"   /* build 45: fold ceiling, also for the standalone tests */

static void writeSnapshot(FILE* f, unsigned long long id, const char* op);

namespace bridge_transaction {

static const bridge_undo_fold::Host& undoHost();
static const bridge_edit::Native* editNative();   // Deploy 36 (bridge-edit-ambient-host.inc / tests)

static bool hexText(const char* begin, const char* end, std::string& out) {
    out.clear();
    if ((end - begin) % 2) return false;
    auto nib = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (const char* p = begin; p < end; p += 2) {
        const int a = nib(p[0]), b = nib(p[1]);
        if (a < 0 || b < 0) return false;
        const char c = char(a * 16 + b);
        if (!c || c == ' ' || c == '\r' || c == '\n' || c == '\t') return false;  // the mailbox takes ONE token
        out.push_back(c);
    }
    return !out.empty();
}

// R53 (build 46): the value of `"field":"..."` as a TOP-LEVEL member of the reply object (depth 1), never a nested or
// quoted occurrence. Strings only; escapes kept verbatim. false when absent, not a string, or malformed.
static bool topLevelString(const std::string& json, const std::string& field, std::string& value) {
    const std::string key = "\"" + field + "\":\"";
    int depth = 0; bool inString = false, escaped = false;
    for (size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (inString) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') inString = false; continue; }
        if (c == '"') {
            if (depth == 1 && !json.compare(i, key.size(), key)) {
                size_t q = i + key.size();
                while (q < json.size() && json[q] != '"') q += json[q] == '\\' ? 2 : 1;
                if (q >= json.size()) return false;
                value = json.substr(i + key.size(), q - i - key.size());
                return true;
            }
            inString = true; continue;
        }
        if (c == '{' || c == '[') ++depth; else if (c == '}' || c == ']') --depth;
    }
    return false;
}
// R53: the ops a rollback may run as an item's printed undo route. Every emitter today prints one of these
// (undo_audio_clip_original_tempo, undo_scoped_plugin_load, undo_strip_module_clear, the insert undo_* ops,
// unload_instrument). Never a transaction / batch / fold. Test seam: an offline test classifies its synthetic undo
// ops; the bridge leaves it null.
static bool (*&undoWireClassifier())(const char*) { static bool (*h)(const char*) = nullptr; return h; }
// R60 (build 47) test seam: extra (item family, undo op) pairs for synthetic test families; null in the bridge.
static bool (*&undoFamilyExtraHook())(const std::string&, const std::string&) { static bool (*h)(const std::string&, const std::string&) = nullptr; return h; }
static bool allowedUndoWire(const std::string& wire) {
    if (wire.empty() || wire.find('\\') != std::string::npos || wire.find('\n') != std::string::npos) return false;
    if (undoWireClassifier()) return undoWireClassifier()(wire.c_str());
    const std::string name = wire.substr(0, wire.find(':'));
    return (!name.compare(0, 5, "undo_") && name.size() > 5) || (!name.compare(0, 8, "restore_") && name.size() > 8) ||
           name == "unload_instrument" || name == "clear_scoped_plugin_slot";
}
// R60 (build 47): the printed undo op must be THE undo of the item's own family (a table, not a prefix): a mis-emitted
// route (another family's undo, undo_mixconsole_step, an undo_project_* op) is refused before it runs. The test seam
// (undoWireClassifier) still decides alone when set.
static bool allowedUndoWireFor(const std::string& itemOp, const std::string& wire) {
    if (!allowedUndoWire(wire)) return false;
    if (undoWireClassifier()) return true;
    const std::string item = itemOp.substr(0, itemOp.find(':')), undo = wire.substr(0, wire.find(':'));
    static const struct { const char* undo; const char* items[2]; } table[] = {
        {"undo_audio_clip_original_tempo", {"set_audio_clip_original_tempo", nullptr}},
        {"unload_instrument", {"load_instrument", nullptr}},   // R67 (build 48): only load_instrument prints it (instrument_load.inc)
        {"undo_strip_module_clear", {"clear_strip_module", nullptr}},
        {"undo_insert_slot_move", {"move_insert_slot_to_empty", "reorder_insert_slot"}},
        {"undo_insert_slot_bypass", {"set_insert_slot_bypass", nullptr}},
        {"undo_strip_slot_bypass", {"set_strip_slot_bypass", nullptr}},
        {"undo_insert_slot_power", {"set_insert_slot_power", nullptr}},
        {"undo_strip_slot_power", {"set_strip_slot_power", nullptr}},
        {"undo_scoped_plugin_load", {"insert_plugin_suppress_editor_window", "load_instrument_suppress_editor_window"}},
        {"clear_scoped_plugin_slot", {"insert_plugin_suppress_editor_window", "load_instrument_suppress_editor_window"}},
        {"undo_insert_plugin_preset_state", {"insert_plugin_preset_state", nullptr}},
    };
    for (const auto& r : table)
        if (undo == r.undo) for (const char* i : r.items) if (i && item == i) return true;
    return undoFamilyExtraHook() && undoFamilyExtraHook()(item, undo);
}
// First `"field":value` in a reply; strings are returned without quotes (escapes kept verbatim).
static bool fieldValue(const std::string& json, const std::string& field, std::string& value) {
    const std::string key = "\"" + field + "\":";
    const size_t at = json.find(key);
    if (at == std::string::npos) return false;
    size_t p = at + key.size();
    if (p >= json.size()) return false;
    if (json[p] == '"') {
        size_t q = p + 1;
        while (q < json.size() && json[q] != '"') q += json[q] == '\\' ? 2 : 1;
        if (q >= json.size()) return false;
        value = json.substr(p + 1, q - p - 1);
        return true;
    }
    size_t q = p;
    while (q < json.size() && json[q] != ',' && json[q] != '}' && json[q] != ']') ++q;
    value = json.substr(p, q - p);
    return !value.empty() && value != "null";
}

// Deploy 38: the k-th (1-based) element of the first `"field":[...]` array in a reply (strings without quotes).
static bool arrayElement(const std::string& json, const std::string& field, size_t k, std::string& value) {
    const std::string key = "\"" + field + "\":[";
    const size_t at = json.find(key);
    if (at == std::string::npos) return false;
    size_t p = at + key.size(), n = 0;
    while (p < json.size()) {
        while (p < json.size() && json[p] == ' ') ++p;
        if (p < json.size() && json[p] == ']') return false;
        size_t q = p;
        int depth = 0;
        bool str = false;
        for (; q < json.size(); ++q) {
            const char c = json[q];
            if (str) { if (c == '\\') ++q; else if (c == '"') str = false; continue; }
            if (c == '"') str = true;
            else if (c == '{' || c == '[') ++depth;
            else if (c == '}' || c == ']') { if (!depth) break; --depth; }
            else if (c == ',' && !depth) break;
        }
        if (q >= json.size()) return false;
        if (++n == k) {
            value = json.substr(p, q - p);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
            return !value.empty() && value != "null";
        }
        if (json[q] == ']') return false;
        p = q + 1;
    }
    return false;
}

// Deploy 37 (M5): one pass, never re-scanned; a substituted value may contain only [A-Za-z0-9._+-] (ids, numbers,
// hex refs) -- a reply string such as a track name "X:delete=1" can never inject a field.
static const char* substitute(std::string& op, const std::vector<std::string>& replies) {
    std::string out;
    size_t pos = 0, count = 0;
    for (;;) {
        const size_t at = op.find("${", pos);
        if (at == std::string::npos) { out.append(op, pos, std::string::npos); break; }
        if (++count > 64) return "too_many_references";
        out.append(op, pos, at - pos);
        const size_t close = op.find('}', at);
        const size_t dot = op.find('.', at);
        if (close == std::string::npos || dot == std::string::npos || dot > close) return "malformed_reference";
        const std::string index = op.substr(at + 2, dot - at - 2);
        std::string field = op.substr(dot + 1, close - dot - 1);
        if (index.empty() || index.size() > 7 || index.find_first_not_of("0123456789") != std::string::npos || field.empty()) return "malformed_reference";
        // Deploy 38: ${j.field.k} = the k-th (1-based) element of the array member "field" of reply j.
        size_t element = 0;
        if (const size_t d2 = field.find('.'); d2 != std::string::npos) {
            const std::string k = field.substr(d2 + 1);
            if (k.empty() || k.size() > 7 || k.find_first_not_of("0123456789") != std::string::npos) return "malformed_reference";
            element = size_t(std::stoul(k));
            field.resize(d2);
            if (!element || field.empty()) return "malformed_reference";
        }
        const size_t j = size_t(std::stoul(index));
        if (!j || j > replies.size()) return "reference_to_an_item_not_yet_run";
        std::string value;
        if (element) { if (!arrayElement(replies[j - 1], field, element, value)) return "referenced_array_element_absent_in_that_reply"; }
        else if (!fieldValue(replies[j - 1], field, value)) return "referenced_field_absent_in_that_reply";
        if (value.empty() || value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") != std::string::npos)
            return "referenced_value_has_characters_outside_A-Za-z0-9._+-";
        out += value;
        pos = close + 1;
    }
    op.swap(out);
    return nullptr;
}

// Deploy 37 (L8): the TOP-LEVEL "ok" member of the item reply (nested objects may carry their own "ok").
static bool replyOk(const std::string& reply) {
    int depth = 0;
    bool inString = false;
    for (size_t i = 0; i < reply.size(); ++i) {
        const char c = reply[i];
        if (inString) { if (c == '\\') ++i; else if (c == '"') inString = false; continue; }
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        else if (c == '"') {
            if (depth == 1 && reply.compare(i, 5, "\"ok\":") == 0) return reply.compare(i + 5, 4, "true") == 0;
            inString = true;
        }
    }
    return false;
}

// Deploy 37: items a transaction never runs (named protection, see the limits table): nested transactions, native
// command dispatch (it can run Edit|Undo on the worker thread under the transaction, B1/H4) and UI-lane ops.
static const char* itemRefusal(const std::string& op) {
    if (!strncmp(op.c_str(), "transaction:", 12) || !strncmp(op.c_str(), "apply_to_set:", 13)) return "nested_transaction_refused";
    if (!strncmp(op.c_str(), "read_batch:", 11)) return "transaction_item_read_batch_refused_send_reads_as_items";   // build 43
    if (!strncmp(op.c_str(), "dispatch_command", 16)) return "transaction_item_dispatch_command_refused_send_it_alone";
    if (!strncmp(op.c_str(), "ui_", 3)) return "transaction_item_ui_op_refused_send_it_alone";
    return nullptr;
}

// Deploy 36/37: a structured exception inside an item never unwinds past the transaction; it is recorded as a HOST
// FAULT (bridge_edit::sehFilter: code + address), after which the transaction makes no further host call (H5).
static bool sehWriteSnapshotInner(FILE* t, unsigned long long id, const char* op) {
    __try { writeSnapshot(t, id, op); return true; } __except (bridge_edit::sehFilter(GetExceptionInformation(), "transaction_item")) { return false; }
}
// N6: while an item runs, a helper that sees a recorded fault raises bridge_edit::kFaultAbort, which lands HERE --
// the family's routine takes no further step.
static bool sehWriteSnapshot(FILE* t, unsigned long long id, const char* op) {
    ++bridge_edit::itemDepth();
    const bool ok = sehWriteSnapshotInner(t, id, op);
    --bridge_edit::itemDepth();
    return ok;
}

// Build 46a (live d44 R9, R47): every item of a transaction -- and every rollback undo -- runs under its OWN request
// id derived from the transaction id, so two receipts created by two items never share a number (build 44 printed
// the insert bypass and the insert move receipt both as the transaction id; a per-number lookup could then match
// the wrong item, and an item's receipt could not be told apart from an earlier item's receipt of the same kind).
// Deterministic (seq 1.. in run order), never 0, below 2^63.
static unsigned long long transactionSubId(unsigned long long id, unsigned long long seq) {
    const unsigned long long v = (id + seq * 0x9E3779B97F4A7C15ULL) & 0x7FFFFFFFFFFFFFFFULL;
    return v ? v : 1;
}
// D104. One private, temporary CRT stream per read batch. Truncate and
// rewind before reuse because handlers may seek relative to EOF. No reuse
// between batches. Writes keep runOne unchanged. No handler can run twice.
struct ReadScratch {
 FILE* f=nullptr;
 ReadScratch()=default;
 ReadScratch(const ReadScratch&)=delete;
 ReadScratch&operator=(const ReadScratch&)=delete;
 ~ReadScratch(){if(f)fclose(f);}
 bool prepare(){
  if(f){
   if(!ferror(f)&&!fseek(f,0,SEEK_SET)&&!_chsize_s(_fileno(f),0))return true;
   fclose(f);f=nullptr;
  }
  wchar_t path[1024]{};
  if(swprintf_s(path,L"%lsbridge-read-%lu-%lu-%llu.tmp",bridgeDir,GetCurrentProcessId(),GetCurrentThreadId(),static_cast<unsigned long long>(GetTickCount64()))<0)return false;
  return !_wfopen_s(&f,path,L"w+bTDx")&&f;
 }
};
static bool runOne(unsigned long long id, const std::string& op, std::string& reply) {
    wchar_t path[1024]{};
    swprintf_s(path, L"%lsbridge-transaction-item.tmp", bridgeDir);
    FILE* t = nullptr;
    if (_wfopen_s(&t, path, L"w+b") || !t) return false;
    if (!sehWriteSnapshot(t, id, op.c_str())) {
        fclose(t);
        DeleteFileW(path);
        reply = "{\"ok\":false,\"executed\":\"unknown\",\"error\":\"item_raised_a_structured_exception_host_fault\"}";
        return true;
    }
    fflush(t);
    const long size = ftell(t);
    bool ok = size > 0 && !fseek(t, 0, SEEK_SET);
    if (ok) { reply.assign(size_t(size), '\0'); ok = fread(&reply[0], 1, size_t(size), t) == size_t(size); }
    fclose(t);
    DeleteFileW(path);
    return ok;
}

static bool readOnce(ReadScratch& s, unsigned long long id, const std::string& op, std::string& reply) {
    if(!s.prepare())return runOne(id,op,reply);
    if(!sehWriteSnapshot(s.f,id,op.c_str())){
        reply="{\"ok\":false,\"executed\":\"unknown\",\"error\":\"item_raised_a_structured_exception_host_fault\"}";
        return true;
    }
    if(ferror(s.f)||fflush(s.f))return false;
    const long size=ftell(s.f);
    if(size<=0||fseek(s.f,0,SEEK_SET))return false;
    reply.assign(size_t(size),'\0');
    return fread(&reply[0],1,size_t(size),s.f)==size_t(size);
}

struct Options {
    bool continueOnError = false;
    bool single = true;
    bool rollback = true;   // Deploy 36: on_error=rollback (default) | keep
    bool seenOnError = false;
    unsigned long long budgetMs = 60000;   // Deploy 37 (M10): time budget; budget_ms=0 = none
    std::wstring label;     // empty = default
    std::string labelUtf8;
};

// Label: hex of UTF-8 text, 1..200 characters, printable (spaces allowed).
static bool labelText(const char* begin, const char* end, Options& o) {
    std::string raw;
    if ((end - begin) % 2 || begin == end) return false;
    for (const char* p = begin; p < end; p += 2) {
        auto nib = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        const int a = nib(p[0]), b = nib(p[1]);
        if (a < 0 || b < 0) return false;
        const unsigned char c = (unsigned char)(a * 16 + b);
        if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') return false;
        raw.push_back(char(c));
    }
    if (raw.find("[mcp#") != std::string::npos) return false;   // R16 (build 43): the bridge's own token is not forgeable
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), int(raw.size()), nullptr, 0);
    if (n <= 0 || n > 200) return false;
    o.label.assign(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), int(raw.size()), &o.label[0], n);
    o.labelUtf8 = raw;
    return true;
}

// Trailing ":name=value" fields, any order, each at most once.
static const char* parseOptions(const char* p, Options& o) {
    bool seenUndo = false, seenLabel = false, seenContinue = false, seenBudget = false;
    while (p && *p) {
        if (*p != ':') return "transaction_unknown_trailing_field";
        ++p;
        const char* next = strchr(p, ':');
        const char* stop = next ? next : p + strlen(p);
        const std::string field(p, stop);
        if (field == "continue_on_error=1" && !seenContinue) { o.continueOnError = seenContinue = true; }
        else if (field == "undo=single" && !seenUndo) { o.single = true; seenUndo = true; }
        else if (field == "undo=per_item" && !seenUndo) { o.single = false; seenUndo = true; }
        else if (field == "on_error=rollback" && !o.seenOnError) { o.rollback = true; o.seenOnError = true; }
        else if (field == "on_error=keep" && !o.seenOnError) { o.rollback = false; o.seenOnError = true; }
        else if (!strncmp(field.c_str(), "budget_ms=", 10) && !seenBudget) {
            const std::string v = field.substr(10);
            if (v.empty() || v.size() > 8 || v.find_first_not_of("0123456789") != std::string::npos) return "transaction_budget_ms_0_to_99999999";
            o.budgetMs = std::stoull(v); seenBudget = true;
        }
        else if (!strncmp(field.c_str(), "label=", 6) && !seenLabel) {
            if (!labelText(p + 6, stop, o)) return "transaction_label_hex_utf8_1_to_200_printable_chars";
            seenLabel = true;
        } else return "transaction_unknown_or_repeated_trailing_field";
        p = stop;
    }
    if (!o.single && !seenBudget) o.budgetMs = 0;   // N12: per_item keeps its pre-37 behaviour (no budget unless asked)
    if (o.continueOnError) {   // running past a failure only makes sense when what ran is kept
        if (o.seenOnError && o.rollback) return "continue_on_error_requires_on_error_keep";
        o.rollback = false;
    }
    return nullptr;
}

// Deploy 37 (H5) / 38 (N6): after a host fault this bridge refuses every WRITE (transactions and standalone ops) until
// Cubase is restarted; reads stay available.
static bool& tainted() { static bool t = false; return t; }
static const char* const kTaintError = "bridge_tainted_by_host_fault_writes_refused_until_cubase_restarts";

// Deploy 38: ops that only read (never join, never push a history entry). Used for the taint gate (reads stay allowed)
// and to skip a needless seal. Anything not listed is treated as a possible write.
static bool readOnlyOp(const char* op) {
    static const char* const prefixes[] = {"inspect_", "preview_", "query_", "list_", "poll_", "probe_event_value", "dump_object_bytes",
                                           "convert_automation_volume_values"};
    static const char* const exact[] = {"status", "transport_status", "ui_status", "ui_windows", "ui_capture", "ui_active_window",
                                        "host_object_status", "control_room_paths", "control_room_read", "arranger_census",
                                        "logical_preset_census", "nudge_census", "read_batch", "read_midi_parts"};
    if (!op) return false;
    for (const char* p : prefixes) if (!strncmp(op, p, strlen(p))) return true;
    const char* colon = strchr(op, ':');
    const size_t n = colon ? size_t(colon - op) : strlen(op);
    for (const char* e : exact) if (strlen(e) == n && !strncmp(op, e, n)) return true;
    return false;
}
#include "bridge-join-ops.inc"
#include "bridge-read-only-ops.inc"
// R31 (build 44): read_batch admits only ops in the exact registry (bridge-read-only-ops.inc), by name -- never by
// prefix. Test seam: an offline test classifies its synthetic read ops; the bridge leaves it null.
static bool (*&readBatchClassifier())(const char*) { static bool (*h)(const char*) = nullptr; return h; }
static bool batchReadableOp(const char* op) {
    if (!op) return false;
    if (readBatchClassifier()) return readBatchClassifier()(op);
    const char* colon = strchr(op, ':');
    const std::string name(op, colon ? size_t(colon - op) : strlen(op));
    for (const char* x : kNotBatchReadable) if (name == x) return false;
    return std::binary_search(std::begin(kReadOnlyOps), std::end(kReadOnlyOps), name,
                              [](const auto& a, const auto& b) { return std::string(a) < std::string(b); });
}
// Test seam: an offline test classifies its synthetic family ops; the bridge leaves it null.
static bool (*&joinClassifier())(const char*) { static bool (*h)(const char*) = nullptr; return h; }
static bool joiningWriteOp(const char* op) {
    if (!op) return false;
    if (joinClassifier()) return joinClassifier()(op);
    const char* colon = strchr(op, ':');
    const size_t n = colon ? size_t(colon - op) : strlen(op);
    for (const char* j : kJoiningWriteOps) if (strlen(j) == n && !strncmp(op, j, n)) return true;
    return false;
}
// N6: the gate writeSnapshot applies to EVERY op (generated into multi_bridge.inc by prepare_multi_bridge.py).
// R52 (build 46): the exact, hand-reviewed registry (kReadOnlyOps) decides "read" wherever a read is allowed past a
// write gate: the taint gate and the take History gate (readDuringTake). The prefix classifier readOnlyOp() stays for
// the cheaper uses (seal skip, ledger) where calling a read a write only costs work, never safety. A name must be
// BOTH read-looking and registered; readBatchClassifier (tests only) is honoured as in batchReadableOp.
static bool registryReadOnlyOp(const char* op) {
    // read_batch itself is not in the registry (it cannot nest), but it admits only registered items (R31)
    const bool readBatch = op && !strncmp(op, "read_batch", 10) && (op[10] == 0 || op[10] == ':');
    // the UI lane's four reads (window list / status / capture / active window: Win32 queries, no project access);
    // they are not dispatched through read_batch, so they are listed here by exact name
    static const char* const uiReads[] = {"ui_status", "ui_windows", "ui_capture", "ui_active_window"};
    bool uiRead = false;
    if (op) { const char* colon = strchr(op, ':'); const size_t n = colon ? size_t(colon - op) : strlen(op);
              for (const char* u : uiReads) uiRead = uiRead || (strlen(u) == n && !strncmp(op, u, n)); }
    return readOnlyOp(op) && (readBatch || uiRead || batchReadableOp(op));
}
static bool taintRefuses(const char* op) { return tainted() && !registryReadOnlyOp(op); }
// Build 39 (P2/P3): the one refusal body for every gate (writeSnapshot, transactions, the UI lane). Receipt-clearing ops
// (retain_*, acknowledge_*, release_*, settle_*, control_*) are writes too: pending receipts stay pending until the restart
// clears them (they live in memory only). After a fault, reads are best effort (P4: family RAII was skipped by the abort).
static void taintReply(FILE* f) {
    fputs("\"write_attempted\":false,\"taint_note\":\"a host fault was caught earlier; every write, UI action and receipt-clearing op is refused until Cubase restarts (receipts stay pending until then); reads stay available, best effort\",", f);
    controlError(f, kTaintError);
}

static void runTransaction(FILE* f, unsigned long long id, const std::vector<std::string>& ops, const Options& opt, const char* kind);

// d40 live (build 42): the project-History entries THIS bridge's committed transactions left (one verified, labelled
// entry each), newest last. fold_history_entries folds only entries listed here AND still carrying the recorded label
// (a freed-and-reused address with a foreign label is refused). Bounded; the oldest are forgotten first.
// R16 (build 43): the second identity is a bridge-generated token in the label (" [mcp#<load nonce>.<sequence>]"),
// unique per transaction / fold in this Cubase process; a caller label can never contain "[mcp#", and no stock entry
// carries it, so a reused address under a stock-like label never matches. Rows whose entry left the undo side of
// the stack are dropped (pruneOwnEntries) before every registration and every fold.
// d42 live (build 45, item 4): `pinned` rows are entries a STANDALONE bridge write pushed (create_tracks, single calls).
// Their label is the family's own (the family's receipt undo checks it, so it is not rewritten); instead the row holds a
// reference on the entry (host retain): a referenced entry cannot be freed, so its address can never belong to another
// entry -- the identity guarantee the [mcp#] token gives the other rows. The reference is released when the row goes.
struct OwnEntry { void* entry; std::wstring label; bool onUndoSide = true; bool pinned = false; };
static const size_t kOwnEntryRows = 65536;   // build 45: was 1024 rows (a transaction with more entries lost the oldest rows and could not fold them); memory only
static std::vector<OwnEntry>& ownEntries() { static std::vector<OwnEntry> v; return v; }
static std::string labelToken() {
    static const unsigned nonce = unsigned((GetTickCount64() >> 4) ^ GetCurrentProcessId()) & 0xffffu;
    static unsigned long long seq = 0;
    char t[48]{};
    sprintf_s(t, " [mcp#%04x.%llu]", nonce, ++seq);
    return t;
}
// Build 51: an item reply that states it changed nothing (top-level keys the families print for a no-op).
// R84 (build 52): only TOP-LEVEL keys count (a nested "submitted":false inside a reply that did change something must not
// mark the item nothing_to_undo), and any top-level positive change key vetoes the no-op verdict.
static std::vector<std::pair<std::string, std::string>> replyTopLevel(const std::string& reply) {
    std::vector<std::pair<std::string, std::string>> out;
    // Item replies are object bodies; the outer '{' may or may not be present.
    size_t i = 0; while (i < reply.size() && (reply[i] == ' ' || reply[i] == '\n' || reply[i] == '\r' || reply[i] == '\t')) ++i;
    if (i < reply.size() && reply[i] == '{') ++i;
    auto skipString = [&](size_t at) { size_t j = at + 1; while (j < reply.size()) { if (reply[j] == 0x5c) j += 2; else if (reply[j] == '"') return j + 1; else ++j; } return reply.size(); };
    while (i < reply.size()) {
        while (i < reply.size() && (reply[i] == ',' || reply[i] == ' ' || reply[i] == '\n' || reply[i] == '\r' || reply[i] == '\t')) ++i;
        if (i >= reply.size() || reply[i] != '"') break;                          // '}' (end of object) or malformed
        const size_t keyEnd = skipString(i); if (keyEnd < i + 2) break; std::string key = reply.substr(i + 1, keyEnd - i - 2); i = keyEnd;
        auto blank = [&](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };   // 52.1 (R84 latent): any JSON whitespace
        while (i < reply.size() && blank(reply[i])) ++i;
        if (i >= reply.size() || reply[i] != ':') break;
        ++i; while (i < reply.size() && blank(reply[i])) ++i;
        const size_t valStart = i; int depth = 0;
        while (i < reply.size()) {
            const char c = reply[i];
            if (c == '"') { i = skipString(i); continue; }
            if (c == '{' || c == '[') ++depth;
            else if (c == '}' || c == ']') { if (depth == 0) break; --depth; }
            else if (c == ',' && depth == 0) break;
            ++i;
        }
        std::string val = reply.substr(valStart, i - valStart);
        while (!val.empty() && (val.back() == ' ' || val.back() == '\n' || val.back() == '\r' || val.back() == '\t')) val.pop_back();
        out.emplace_back(std::move(key), std::move(val));
        if (i < reply.size() && reply[i] == '}') break;
    }
    return out;
}
static bool replyChangedNothing(const std::string& reply) {
    bool none = false;
    for (const auto& kv : replyTopLevel(reply)) {
        const std::string& k = kv.first; const std::string& v = kv.second;
        if ((k == "changed" || k == "project_content_changed" || k == "submitted" || k == "project_touched") && v == "true") return false;
        if ((k == "no_op" || k == "no_change") && v == "false") return false;
        if (((k == "changed" || k == "project_content_changed" || k == "submitted") && v == "false") || ((k == "no_op" || k == "no_change" || k == "zero_effect") && v == "true")) none = true;
    }
    return none;
}
static void releaseOwnRow(const OwnEntry& row) { if (row.pinned && row.entry && !bridge_edit::fault().any) undoHost().release(row.entry); }
static void pruneOwnEntries(const bridge_undo_fold::Host& host, void* history) {
    auto& v = ownEntries();
    if (v.empty() || !history || bridge_edit::fault().any) return;
    std::vector<void*> live;
    void* node = host.currentNode(history);
    for (size_t guard = 0; node && guard <= bridge_undo_fold::kMaxEntries; ++guard) {
        void* e = host.nodeEntry(node);
        if (e == reinterpret_cast<void*>(1) || bridge_edit::fault().any) return;   // unreadable: keep the rows (label still guards)
        if (!e) break;
        live.push_back(e);
        node = host.olderNode(node);
    }
    if (bridge_edit::fault().any) return;
    std::sort(live.begin(), live.end());
    // R35 (build 44): an own entry the user undid sits on the REDO side; after Redo it is back on the undo side and
    // must still be foldable. Rows not on the undo side are therefore kept (bounded by noteOwnEntry's 1024): fold only
    // ever dereferences entries it walked on the live undo stack, and accepts one as ours only when its label still
    // carries this row's unique [mcp#nonce.seq] token -- a reused address with another label never matches.
    // While the REDO side holds anything, rows not on the undo side may be redo entries: keep them. Once the redo side
    // is empty (a new action dropped it), such rows are gone for good: prune them as before.
    void* redo = host.redoTop(history);
    const bool redoExists = redo && redo != reinterpret_cast<void*>(1) && !bridge_edit::fault().any;
    for (size_t i = v.size(); i-- > 0;) {
        v[i].onUndoSide = std::binary_search(live.begin(), live.end(), v[i].entry);
        if (!v[i].onUndoSide && !redoExists) { releaseOwnRow(v[i]); v.erase(v.begin() + long(i)); }
    }
}
static void noteOwnEntry(void* e, const wchar_t* label) {
    auto& v = ownEntries();
    for (size_t i = v.size(); i-- > 0;) if (v[i].entry == e) { releaseOwnRow(v[i]); v.erase(v.begin() + long(i)); }
    v.push_back({e, label});
    if (v.size() > kOwnEntryRows) { releaseOwnRow(v.front()); v.erase(v.begin()); }
}
static void noteOwnEntryPinned(void* e) {   // build 45: the caller already holds the reference this row now owns
    auto& v = ownEntries();
    for (size_t i = v.size(); i-- > 0;) if (v[i].entry == e) { releaseOwnRow(v[i]); v.erase(v.begin() + long(i)); }
    OwnEntry row{e, L""};
    row.pinned = true;
    v.push_back(row);
    if (v.size() > kOwnEntryRows) { releaseOwnRow(v.front()); v.erase(v.begin()); }
}
static const OwnEntry* findOwnEntry(void* e) { for (auto& x : ownEntries()) if (x.entry == e) return &x; return nullptr; }
// Build 51 (live build 49: the same benchmarks took ~6x longer late in a long session): every registration (each
// standalone write that leaves a History entry, and each committed transaction) walked the WHOLE undo stack in
// pruneOwnEntries -- a per-request cost that grows with the session's History length. Registration now prunes only
// every kRegisterPruneEvery registrations (or when the row count reaches a power of two); fold_history_entries still
// prunes on every call. Pruning only forgets rows whose entry left the stack (and releases pinned references), so
// deferring it never changes which entry is ours: the [mcp#] label token / pinned reference stays the identity.
static const unsigned kRegisterPruneEvery = 64;
static void pruneOwnEntriesAmortized(const bridge_undo_fold::Host& host, void* history) {
    static unsigned registrations = 0;
    const size_t n = ownEntries().size();
    if (++registrations % kRegisterPruneEvery == 0 || (n >= 64 && (n & (n - 1)) == 0)) pruneOwnEntries(host, history);
}

static void transaction(FILE* f, unsigned long long id, const char* arg) {
    if (!arg || strncmp(arg, "items=", 6)) { controlError(f, "transaction_items_hex_list_required"); return; }
    const char* list = arg + 6;
    const char* end = strchr(list, ':');
    Options opt;
    if (end) { if (const char* e = parseOptions(end, opt)) { controlError(f, e); return; } }
    else end = list + strlen(list);
    std::vector<std::string> ops;
    for (const char* p = list; p < end;) {
        const char* comma = static_cast<const char*>(memchr(p, ',', size_t(end - p)));
        const char* stop = comma ? comma : end;
        std::string op;
        if (!hexText(p, stop, op)) { controlError(f, "transaction_item_hex_invalid"); return; }
        if (const char* e = itemRefusal(op)) { controlError(f, e); return; }
        ops.push_back(std::move(op));
        if (!comma) break;
        p = comma + 1;
        if (p == end) { controlError(f, "transaction_empty_trailing_item"); return; }
    }
    if (ops.empty()) { controlError(f, "transaction_items_hex_list_required"); return; }
    runTransaction(f, id, ops, opt, "transaction");
}

// apply_to_set:targets=<id>,<id>,...:template=<hex op>[:undo=..][:label=..][:continue_on_error=1]
// The template is any existing single-target bridge op; ${target} becomes each target id, ${index} its 1-based
// position. Move / copy / delete / mute / lock / fades / gain / transpose / quantize are whichever existing op the
// caller names in the template -- this op adds the set and the one-Undo bracket, not a second write path.
static void applyToSet(FILE* f, unsigned long long id, const char* arg) {
    if (!arg || strncmp(arg, "targets=", 8)) { controlError(f, "apply_to_set_targets_required"); return; }
    const char* list = arg + 8;
    const char* tpl = strstr(list, ":template=");
    if (!tpl) { controlError(f, "apply_to_set_template_required"); return; }
    std::vector<std::string> targets;
    for (const char* p = list; p < tpl;) {
        const char* comma = static_cast<const char*>(memchr(p, ',', size_t(tpl - p)));
        const char* stop = comma ? comma : tpl;
        std::string t(p, stop);
        if (t.empty() || t.size() > 64 || t.find_first_not_of("0123456789abcdefABCDEFx._-") != std::string::npos) {
            controlError(f, "apply_to_set_target_ids_hex_or_decimal"); return;
        }
        targets.push_back(std::move(t));
        if (!comma) break;
        p = comma + 1;
    }
    if (targets.empty()) { controlError(f, "apply_to_set_targets_required"); return; }
    const char* hexBegin = tpl + 10;
    const char* hexEnd = strchr(hexBegin, ':');
    Options opt;
    if (hexEnd) { if (const char* e = parseOptions(hexEnd, opt)) { controlError(f, e); return; } }
    else hexEnd = hexBegin + strlen(hexBegin);
    std::string pattern;
    if (!hexText(hexBegin, hexEnd, pattern)) { controlError(f, "apply_to_set_template_hex_invalid"); return; }
    if (pattern.find("${target}") == std::string::npos) { controlError(f, "apply_to_set_template_needs_${target}"); return; }
    if (const char* e = itemRefusal(pattern)) { controlError(f, e); return; }
    std::vector<std::string> ops;
    for (size_t k = 0; k < targets.size(); ++k) {
        std::string op = pattern;
        for (size_t at; (at = op.find("${target}")) != std::string::npos;) op.replace(at, 9, targets[k]);
        for (size_t at; (at = op.find("${index}")) != std::string::npos;) op.replace(at, 8, std::to_string(k + 1));
        ops.push_back(std::move(op));
    }
    runTransaction(f, id, ops, opt, "apply_to_set");
}

struct ItemMeta {
    unsigned long long itemUs = 0, executeUs = 0;
    size_t joined = 0, empty = 0, foreign = 0, ownEntries = 0, failedChildren = 0;
    bool blocked = false, joinFault = false, orderHazard = false, replyTruncated = false, sealedBefore = false;
    std::vector<std::string> createdKinds;   // receipt kinds this item created (N1 attribution)
    std::vector<std::pair<std::string, unsigned long long>> createdReceipts;   // build 46a: kind + receipt number
    unsigned long long requestId = 0;        // build 46a: the item's own request id (transactionSubId)
    const char* note = nullptr;
};

static void jsonList(FILE* f, const std::vector<std::string>& v) {
    fputc('[', f);
    for (size_t k = 0; k < v.size(); ++k) { if (k) fputc(',', f); jsonString(f, v[k].c_str()); }
    fputc(']', f);
}

static bool pendingNow(bridge_edit::PendingList& out) { out.clear(); return bridge_edit::pendingHook() && bridge_edit::pendingHook()(out); }
// d42 live (build 44): a fold refuses while any receipt is pending. Every fold reply and every transaction reply lists
// them ("fold_blocking_receipts", kind + receipt serial) so the caller knows BEFORE it sends the fold. null = unreadable.
// leading: print ",key:value" (else "key:value,").
static void emitFoldBlockingReceipts(FILE* f, bool leading) {
    bridge_edit::PendingList now;
    fputs(leading ? ",\"fold_blocking_receipts\":" : "\"fold_blocking_receipts\":", f);
    if (!pendingNow(now)) fputs("null", f);
    else {
        fputc('[', f);
        for (size_t i = 0; i < now.size(); ++i) {
            fprintf(f, "%s{\"kind\":", i ? "," : "");
            jsonString(f, now[i].first.c_str());
            fprintf(f, ",\"receipt\":\"%llu\"}", now[i].second);
        }
        fputc(']', f);
    }
    if (!leading) fputc(',', f);
}

// Deploy 38. undo=single: a SHARED ambient mode-1 aggregate (bridge-edit-ambient.hpp) when it opens. Before an item that
// is neither a joining write op nor a read op, the joined edits so far are SEALED into their own entry (H6/N4: time
// order kept, no rerun, no reorder); at the end every entry the transaction pushed is folded into one (build-35 fold).
// Every item is bracketed by a read-only stack shot (H4): an entry undone/removed/redone by anyone else stops the
// transaction (drift) and nothing is undone past it. Rollback = ambient macro undo, then EXACTLY the entries the
// transaction pushed (identity, top-verified, B1). A host fault stops everything with no further host call (H5, N6).
// Every commit -- final Submit, seal, the H2 fallback -- is verified to have left exactly one labelled entry (H1, N5);
// a fold that does not reach one entry is reported as such (N7). Receipts are retired only when their change is
// provably in the verified entry or provably reverted (N1). undo=per_item: no bracket, no retirement (as before).
static void runTransaction(FILE* f, unsigned long long id, const std::vector<std::string>& ops, const Options& opt, const char* kind) {
    static bool running = false;
    if (running) { controlError(f, "nested_transaction_refused"); return; }
    if (tainted()) { taintReply(f); return; }
    running = true;
    struct Reset { bool& r; ~Reset() { r = false; } } reset{running};
    bridge_edit::fault() = bridge_edit::Fault{};
    LARGE_INTEGER freq{}, t0{}, t1{};
    QueryPerformanceFrequency(&freq);
    auto span = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
        return freq.QuadPart ? (unsigned long long)((b.QuadPart - a.QuadPart) * 1000000 / freq.QuadPart) : 0ULL;
    };
    wchar_t defaultLabel[64]{};
    swprintf_s(defaultLabel, L"MCP transaction (%zu items)", ops.size());
    const std::string token = labelToken();                                  // R16 (build 43)
    const std::wstring labelStore = std::wstring(opt.label.empty() ? defaultLabel : opt.label.c_str()) + std::wstring(token.begin(), token.end());
    const wchar_t* label = labelStore.c_str();
    std::string labelUtf8 = opt.labelUtf8;
    if (labelUtf8.empty()) { char b[64]{}; sprintf_s(b, "MCP transaction (%zu items)", ops.size()); labelUtf8 = b; }
    labelUtf8 += token;

    bridge_edit::beginReceipts();
    struct Receipts { ~Receipts() { bridge_edit::endReceipts(); } } receiptsGuard;
    const bridge_undo_fold::Host& host = undoHost();
    bridge_undo_fold::Session session;
    host.open(session);
    // after a host fault the session's references are deliberately leaked (no host call at all)
    struct Close { const bridge_undo_fold::Host& h; bridge_undo_fold::Session& s; ~Close() { if (!bridge_edit::fault().any) h.close(s); } } closer{host, session};
    const bool bracketed = opt.single && session.bracketable && session.history;
    // build 42 (d40 live, owner: recording never blocks): the History is grouped because a take records -> the items
    // run unbracketed (families verify by content), nothing is folded or rolled back, nothing is tainted; reported.
    // R17 (build 43): ONLY the real "History grouped by take" case -- the open found the History flag set
    // (history_inhibited_or_grouped_at_open) while recording; any other bracket failure keeps its own refusal.
    const bool takeUnbracketed = !session.bracketable && session.history && bridge_edit::recordingWrite() &&
                                 session.openError && !strcmp(session.openError, "history_inhibited_or_grouped_at_open");
    bool shared = false, everShared = false;
    const char* sharedWhy = nullptr;
    if (opt.single) {
        if (!session.bracketable) sharedWhy = session.openError ? session.openError : "project_history_unavailable";
        else shared = everShared = bridge_edit::open(editNative(), session.history, id, &sharedWhy);
    }
    if (bracketed) bridge_edit::guardedHistory() = session.history;        // B1: Undo/Redo refused in shared AND merged
    struct Guard { ~Guard() { bridge_edit::guardedHistory() = nullptr; } } historyGuard;
    // M4 (accepted deviation): bracketed (shared AND merged), only until the first failure, never a pure *_unknown
    // name. undo=per_item keeps the standalone gate (no filter).
    if (bracketed) bridge_edit::txr().filter = true;
    // Any exit that skips the explicit close below rolls the ambient context back (no host call after a fault).
    struct Ambient { ~Ambient() { if (bridge_edit::ctx().aggregate || bridge_edit::ctx().depth) bridge_edit::close(false, nullptr); } } ambientGuard;

    std::vector<void*> pushed;           // every entry the transaction put on the stack (own + sealed), NEWEST FIRST
    void* sealNoEntryTop = nullptr; bool sealNoEntryTopOurs = false;   // R6
    bool sealFailed = false, sealLeftApplied = false, sealNoEntry = false;   // P1: a seal that did not commit its segment
    bool sameItemMix = false;            // N9: one item joined AND pushed (intra-item order unknown)
    std::vector<void*> lateOwn;          // backstop: own entries after UNSEALED joined writes (unclassified op), NEWEST FIRST
    size_t hazardAt = 0, sealed = 0, ownTotal = 0, joinedTotal = 0, failedChildren = 0;
    bridge_undo_fold::StackShot cur;
    if (bracketed) cur = bridge_undo_fold::shot(host, session.history, session.preTop);
    bool drift = false, hazard = false, internal = false;
    const char* driftWhy = nullptr;
    std::vector<std::string> replies;
    std::vector<ItemMeta> meta;
    std::vector<std::string> betweenRetired;   // build 41 (B): earlier items' receipts retired before a later item
    std::vector<std::string> stashedKinds, parkedKinds;   // R20 (build 43)
    bridge_edit::stashed().clear();
    struct StashEnd { ~StashEnd() { bridge_edit::unstashOrPark(); } } stashEnd;   // never leave a receipt stashed
    size_t failedAt = 0, okCount = 0, replyBytes = 0;
    const char* stopReason = nullptr;
    unsigned long long subSeq = 0;   // build 46a: transactionSubId sequence (items and rollback undos, run order)
    QueryPerformanceCounter(&t0);
    try {
        for (size_t k = 0; k < ops.size(); ++k) {
            std::string op = ops[k];
            const char* pre = substitute(op, replies);
            if (!pre) pre = itemRefusal(op);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            if (!pre && opt.budgetMs && span(t0, now) / 1000 > opt.budgetMs) pre = "transaction_time_budget_exceeded_item_not_run";
            ItemMeta m;
            // H6/N4: seal the joined edits before an op that may push its own entry (time order kept)
            if (!pre && shared && (bridge_edit::ctx().deferred || bridge_edit::ctx().failedChildren) && !joiningWriteOp(op.c_str()) && !readOnlyOp(op.c_str())) {
                const auto before = bridge_undo_fold::shot(host, session.history, session.preTop);
                bridge_edit::CloseResult scr;
                bool reopened = false;
                const bool ok = bridge_edit::seal(label, scr, reopened);
                sealFailed = !ok;
                if (bridge_edit::fault().any) pre = "host_fault_state_unknown";
                else {
                    const auto after = bridge_undo_fold::shot(host, session.history, session.preTop);
                    const auto d = bridge_undo_fold::delta(before, after);
                    if (!ok || d.drift || d.pushed.size() != 1 || !host.labelled(d.pushed[0], label)) {
                        pre = "ambient_seal_not_verified_one_entry";
                        if (d.drift) { drift = true; driftWhy = d.why; }
                        else pushed.insert(pushed.begin(), d.pushed.begin(), d.pushed.end());   // whatever it left is ours
                    } else {
                        pushed.insert(pushed.begin(), d.pushed[0]);
                        ++sealed; m.sealedBefore = true;
                    }
                    // R1 (build 40): ANY unverified seal is a failed seal (keep is overridden). When the Submit
                    // "succeeded" but pushed no entry (merged into an earlier entry or not recorded), the segment's
                    // edits are applied outside every entry the transaction owns: undo nothing older, report it.
                    if (pre) sealFailed = true;
                    if (ok && pre && !d.drift && d.pushed.empty()) {
                        sealLeftApplied = true; sealNoEntry = true;
                        // R6 (build 41): name the entry the segment most likely went into
                        sealNoEntryTop = host.top(session.history);
                        sealNoEntryTopOurs = sealNoEntryTop && host.labelled(sealNoEntryTop, label);
                    }
                    cur = after;
                    // P1 (build 39): the context is still open when the seal refused early (failed child / join fault):
                    // stay shared so the finish closes (rolls back) the macro BEFORE any older entry is undone.
                    // When the seal Submit failed, close() tried the macro's own undo; if that failed too, the
                    // segment's edits are applied without an entry -> nothing older may be undone (reported).
                    const bool stillOpen = bridge_edit::ctx().aggregate != nullptr;
                    if (!ok && scr.hadMacro && !scr.submitted && !scr.rolledBack && !stillOpen) sealLeftApplied = true;
                    shared = stillOpen;                                        // no context: merged from here on
                    if (!reopened && !pre) sharedWhy = "ambient_reopen_after_seal_failed_merged_from_here";
                }
            }
            if (pre) {
                replies.push_back(std::string("{\"ok\":false,\"executed\":false,\"error\":\"") + pre + "\"}");
                meta.push_back(m);
                if (!failedAt) { failedAt = k + 1; stopReason = pre; }
                // d40 live (build 42): an item refused BEFORE it ran leaves nothing; earlier items' own receipts keep
                // not gating the next item (continue_on_error). A seal failure, drift or fault still ends the filter.
                if (sealFailed || drift || bridge_edit::fault().any) {
                    bridge_edit::txr().filter = false;
                    const size_t parked0 = bridge_edit::parked().size();   // build 43: held receipts back into their slots
                    if (!bridge_edit::fault().any) bridge_edit::unstashOrPark();
                    for (size_t i = parked0; i < bridge_edit::parked().size(); ++i) parkedKinds.push_back(bridge_edit::parked()[i].kind);
                }
                if (!opt.continueOnError || !strncmp(pre, "transaction_time_budget", 23) || drift || bridge_edit::fault().any ||
                    !strcmp(pre, "ambient_seal_not_verified_one_entry")) break;
                else continue;
            }
            bridge_edit::Context& c = bridge_edit::ctx();
            const size_t j0 = c.deferred, e0 = c.emptySubmits, f0 = c.foreignSubmits, x0f = c.failedChildren;
            const bool ambientHadContent = shared && (c.deferred || c.failedChildren);
            const unsigned long long u0 = c.totalExecuteUs;
            c.blockedStep = false; c.joinFault = false;
            if (bracketed && k) {                                             // build 41 (B): own receipts never gate
                // R9 (build 42): only kinds created by items with a project-History effect (their rollback is the History
                // rollback); a kind an outside-History item created keeps its exact-undo receipt until the end.
                std::vector<std::string> earlier, outsideKinds;
                for (const auto& em : meta) {
                    const bool histEffect = (em.joined || em.ownEntries) && !em.failedChildren && !em.joinFault;
                    for (const auto& n : em.createdKinds) (histEffect ? earlier : outsideKinds).push_back(n);
                }
                for (size_t q = earlier.size(); q-- > 0;) for (auto& o : outsideKinds) if (earlier[q] == o) { earlier.erase(earlier.begin() + long(q)); break; }
                bridge_edit::retireEarlierItemReceipts(earlier, betweenRetired);
                // R20 (build 43): an earlier OUTSIDE item's receipt leaves its family slot for the transaction's stash,
                // so a later item of the same family is not refused by its own direct gate; it stays this
                // transaction's until the end (commit destroys it, rollback puts it back and undoes it).
                bridge_edit::PendingList nowPending;
                if (bridge_edit::txr().filter && bridge_edit::stashHook() && pendingNow(nowPending))
                    for (size_t j = 0; j < meta.size(); ++j) {
                        const ItemMeta& em = meta[j];
                        const bool outsideOk = !em.joined && !em.ownEntries && !em.joinFault && !em.failedChildren && j < replies.size() &&
                                               replyOk(replies[j]) && replies[j].find("\"read_only\":true") == std::string::npos;
                        if (!outsideOk) continue;
                        for (const auto& n : em.createdKinds) {
                            bool held = false; for (auto& s : bridge_edit::stashed()) held = held || (s.item == j && s.kind == n);
                            unsigned long long serial = 0; bool live = false;
                            for (const auto& cr : em.createdReceipts) if (cr.first == n)   /* build 46a: this item's own receipt, by number */
                                for (auto& e : nowPending) if (e.first == n && e.second == cr.second && !bridge_edit::wasPending(e.first, e.second)) { live = true; serial = e.second; }
                            if (held || !live || bridge_edit::pureUnknown(n)) continue;
                            bridge_edit::Stashed s; s.kind = n; s.serial = serial; s.item = j;
                            if (bridge_edit::stashHook()(n.c_str(), &s.handle, 0) && s.handle) { bridge_edit::stashed().push_back(s); stashedKinds.push_back(n); }
                        }
                    }
            }
            bridge_edit::PendingList pre0;
            const bool havePre = bracketed && pendingNow(pre0);
            std::string reply;
            LARGE_INTEGER a{}, b{};
            QueryPerformanceCounter(&a);
            m.requestId = transactionSubId(id, ++subSeq);
            bool captured = runOne(m.requestId, op, reply);
            // d42 live (build 45): a retain_ item whose receipt this transaction already owns (retired between items, or
            // held in the transaction's stash) cannot find it -- the receipt is the transaction's, retired with the commit
            // or undone by the rollback. That retain is a clean no-op success, marked read_only (never an outside write).
            // Build 46a (L1): only when the retain names, by RECEIPT NUMBER, a receipt an earlier item of this transaction
            // created and that is now retired between items or held in the stash. A retain with a wrong or foreign number
            // keeps its failure.
            std::string ownedKind;
            if (captured && bracketed && !replyOk(reply) && op.compare(0, 7, "retain_") == 0 && reply.find("receipt") != std::string::npos) {
                const size_t at = op.rfind("receipt=");
                unsigned long long named = 0; bool digits = at != std::string::npos;
                if (digits) { size_t i = at + 8; digits = i < op.size() && isdigit((unsigned char)op[i]);
                    for (; i < op.size() && isdigit((unsigned char)op[i]); ++i) named = named * 10 + unsigned(op[i] - '0');
                    digits = digits && (i == op.size() || op[i] == ':'); }
                for (size_t j = 0; digits && named && j < meta.size() && ownedKind.empty(); ++j)
                    for (const auto& cr : meta[j].createdReceipts) {
                        if (cr.second != named) continue;
                        bool retired = false; for (auto& n : betweenRetired) retired = retired || n == cr.first;
                        bool held = false; for (auto& s : bridge_edit::stashed()) held = held || (s.item == j && s.kind == cr.first && s.serial == named);
                        if (retired || held) { ownedKind = cr.first; break; }
                    }
            }
            if (!ownedKind.empty()) {
                std::string err, safe, owned = "\"" + ownedKind + "\"";
                fieldValue(reply, "error", err);
                for (char ch : err) if (isalnum((unsigned char)ch) || ch == '_') safe.push_back(ch);
                reply = "{\"ok\":true,\"read_only\":true,\"retained\":true,\"retain_noop_owned_by_transaction\":true,\"owned_kinds\":[" + owned +
                        "],\"why\":\"the receipt this retain names belongs to the transaction: the commit retires it, a rollback undoes it\",\"original_error\":\"" + safe + "\"}";
            }
            QueryPerformanceCounter(&b);
            m.itemUs = span(a, b);
            m.executeUs = c.totalExecuteUs - u0;
            m.joined = c.deferred - j0; m.empty = c.emptySubmits - e0; m.foreign = c.foreignSubmits - f0; m.failedChildren = c.failedChildren - x0f;
            m.blocked = c.blockedStep; m.joinFault = c.joinFault;
            joinedTotal += m.joined; failedChildren += m.failedChildren;
            if (bridge_edit::fault().any) {                                   // H5: stop, no further host call
                m.note = "host_fault_state_unknown";
                replies.push_back(captured ? std::move(reply) : std::string("{\"ok\":false,\"executed\":\"unknown\"}"));
                meta.push_back(m);
                if (!failedAt) { failedAt = k + 1; stopReason = "host_fault_state_unknown"; }
                break;
            }
            bridge_edit::PendingList post;
            if (havePre && pendingNow(post))
                for (const auto& e : post) {
                    bool old = false; for (const auto& x : pre0) old = old || (x.first == e.first && x.second == e.second);
                    if (!old) { m.createdKinds.push_back(e.first); m.createdReceipts.emplace_back(e.first, e.second); }
                }
            if (!captured) {
                replies.push_back("{\"ok\":false,\"executed\":\"unknown\",\"error\":\"transaction_item_reply_capture_failed\"}");
                meta.push_back(m);
                if (!failedAt) { failedAt = k + 1; stopReason = "transaction_item_reply_capture_failed"; }
                break;  // the item ran but its reply is lost: never continue past an unknown result
            }
            bool ok = replyOk(reply);
            if (bracketed) {                                                  // H4: what happened to the stack?
                const auto next = bridge_undo_fold::shot(host, session.history, session.preTop, &cur);
                const auto d = bridge_undo_fold::delta(cur, next);
                if (bridge_edit::fault().any) { m.note = "host_fault_state_unknown"; ok = false; }
                else if (d.drift) { drift = true; driftWhy = d.why; m.note = d.why; ok = false; }
                else if (!d.pushed.empty() && shared && (m.joined || m.failedChildren)) {
                    // N9 (build 38): ONE item both joined the ambient macro and pushed its own entry -- the order of the
                    // two inside the item is unknown, so neither undo order is provably right. Treated as drift: stop,
                    // undo nothing, leave the macro applied without an entry (reported).
                    m.ownEntries = d.pushed.size(); ownTotal += d.pushed.size();
                    drift = true; sameItemMix = true; driftWhy = "same_item_joined_and_pushed_order_unknown"; m.note = driftWhy; ok = false;
                }
                else if (!d.pushed.empty()) {
                    m.ownEntries = d.pushed.size();
                    ownTotal += d.pushed.size();
                    // Backstop (unclassified op): an own entry after joined edits that were NOT sealed first. Stop;
                    // the rollback undoes it FIRST (time-order reverse), then the ambient macro. No rerun (N4).
                    if (shared && (ambientHadContent || m.joined || m.failedChildren)) {
                        hazard = true; hazardAt = k + 1; m.orderHazard = true; m.note = "own_history_entry_after_unsealed_joined_writes_unclassified_op"; ok = false;
                        lateOwn.insert(lateOwn.begin(), d.pushed.begin(), d.pushed.end());
                    } else pushed.insert(pushed.begin(), d.pushed.begin(), d.pushed.end());
                }
                cur = next;
            }
            if (m.blocked) { m.note = "history_undo_or_redo_refused_inside_bracketed_transaction"; ok = false; }
            if (m.failedChildren) { m.note = "native_execute_failed_child_kept_out_of_commit"; ok = false; }
            else if (m.joinFault) { m.note = "native_join_failed"; ok = false; }
            // build 43 (f): a read-only op is a transaction item like any other (pre-read / read-back in the same exchange);
            // its reply is marked read_only so it never counts as an outside-History write (R9/R18/M2 lists)
            if (readOnlyOp(op.c_str()) && !m.joined && !m.ownEntries && !m.foreign && m.createdKinds.empty() && reply.size() > 1 &&
                reply[0] == '{' && reply.find("\"read_only\":true") == std::string::npos) reply.insert(1, "\"read_only\":true,");
            replyBytes += reply.size();
            if (replyBytes > (8u << 20)) { m.replyTruncated = true; reply = std::string("{\"ok\":") + (replyOk(reply) ? "true" : "false") + ",\"reply_truncated\":true}"; }
            replies.push_back(std::move(reply));
            meta.push_back(m);
            if (ok) ++okCount;
            else {
                // d40 live (build 42): a CLEAN refusal -- no joined edit, no own entry, no failed child, no join fault,
                // no blocked step, no new receipt, no submit reported, no drift/hazard/fault -- changed nothing, so it
                // must not poison the next item: earlier items' own receipts keep not gating (continue_on_error).
                // Anything else ends the filter as before (earlier receipts block again).
                const ItemMeta& fm = meta.back();
                const std::string& rr = replies.back();
                const bool clean = !fm.joined && !fm.ownEntries && !fm.failedChildren && !fm.joinFault && !fm.blocked && !fm.orderHazard &&
                                   fm.createdKinds.empty() && havePre && !fm.replyTruncated && !drift && !bridge_edit::fault().any &&
                                   rr.find("\"submitted\":true") == std::string::npos && rr.find("\"executed\":\"unknown\"") == std::string::npos &&
                                   rr.find("\"write_attempted\":true") == std::string::npos;   // R19 (build 43): an attempted write is dirty
                if (!clean) {
                    bridge_edit::txr().filter = false;
                    // build 43 (R20 with R19): earlier receipts block again -> the held ones go back into their slots
                    const size_t parked0 = bridge_edit::parked().size();
                    if (!bridge_edit::fault().any) bridge_edit::unstashOrPark();
                    for (size_t i = parked0; i < bridge_edit::parked().size(); ++i) parkedKinds.push_back(bridge_edit::parked()[i].kind);
                }
                if (!failedAt) { failedAt = k + 1; stopReason = m.note ? m.note : "item_reply_not_ok"; }
                if (!opt.continueOnError || drift || bridge_edit::fault().any || meta.back().orderHazard) break;
            }
        }
    } catch (...) {                                                          // M8: never leave without a reply
        internal = true;
        if (!failedAt) { failedAt = replies.size() + 1; stopReason = "transaction_internal_exception"; }
    }
    QueryPerformanceCounter(&t1);
    const ItemMeta* failedMeta = failedAt && failedAt <= meta.size() ? &meta[failedAt - 1] : nullptr;

    // ---- finish -----------------------------------------------------------------------------------------------
    const bool failed = failedAt != 0;
    const char* keepOverridden = nullptr;                                     // M1 / B2: a bad write is never kept
    bool anyFailedChild = false, anyJoinFault = false;                         // P1: any item, not only the first failure
    for (const auto& x : meta) { anyFailedChild |= x.failedChildren != 0; anyJoinFault |= x.joinFault; }
    if (failed && opt.single && !opt.rollback) {
        if (sealFailed) keepOverridden = "ambient_seal_failed";
        else if (hazard) keepOverridden = "order_unsafe_own_entry";
        else if (internal) keepOverridden = "internal_exception";
        else if (anyFailedChild) keepOverridden = "failed_native_child";
        else if (anyJoinFault) keepOverridden = "join_failed";
        else if (failedMeta && failedMeta->blocked) keepOverridden = "self_recovery_undo_was_blocked";
    }
    const bool wantRollback = failed && opt.single && (opt.rollback || keepOverridden);
    bool hostFault = bridge_edit::fault().any;
    bridge_edit::CloseResult cr;
    bridge_undo_fold::UndoExact ue;
    bridge_undo_fold::Outcome fold;
    const char* state = nullptr;
    bool rolledBack = false, undoAvailable = true, projectChanged = false, one = false, ambientLeftApplied = false, noHistory = false;
    unsigned long long foldUs = 0;
    bridge_edit::RetireResult retired;
    std::vector<std::string> covered, uncovered, outsideRetired, outsideUndone, outsideNotUndone;   // R9
    std::vector<std::string> notRollbackable;   // R51 (build 46)
    std::string outsideUndoSteps;   // R30 (build 44): every outside undo in order, newest first, with what happened
    bool projectHistoryRolledBack = false;
    try {                                                                     // N13: the finish never leaves without a reply
        if (hostFault) {                                                      // H5
            state = "unknown_after_host_fault";
            undoAvailable = false;
            tainted() = true;
            bridge_edit::reset(false);
        } else if (opt.single && session.history && !host.sameHistory(session)) {   // M9: never touch a closed project
            state = "project_or_history_changed_during_transaction";
            projectChanged = true;
            undoAvailable = false;
            bridge_edit::reset(false);
        } else if (drift) {                                                   // H4: stop, undo nothing past the drift
            state = "history_changed_by_foreign_actor";
            if (sameItemMix) {                                                // N9: no undo in an unknown order
                ambientLeftApplied = shared && bridge_edit::ctx().aggregate && bridge_edit::ctx().native && bridge_edit::ctx().native->hasAmbientMacro(bridge_edit::ctx().aggregate);
                bridge_edit::reset(!bridge_edit::fault().any);
            } else if (shared) cr = bridge_edit::close(false, nullptr);       // our own un-pushed edits only
            undoAvailable = false;
        } else {
            bridge_undo_fold::UndoExact late;
            if (wantRollback && bracketed && !lateOwn.empty()) late = bridge_undo_fold::undoExactly(host, session.history, lateOwn);   // newest content first
            bridge_undo_fold::StackShot beforeClose;
            if (bracketed) beforeClose = bridge_undo_fold::shot(host, session.history, session.preTop);
            if (wantRollback && sealLeftApplied) {
                // P1: the failed seal left its segment applied without an entry (Submit and the macro's own undo both
                // failed). Undoing anything older would be out of order: nothing is undone, nothing is retired.
                state = sealNoEntry ? "rollback_incomplete_seal_entry_not_recorded_edits_left_applied" : "rollback_incomplete_seal_failed_edits_left_applied";
                undoAvailable = false;
                ambientLeftApplied = true;
                ue.remaining += pushed.size();
                bridge_edit::reset(!bridge_edit::fault().any);
            } else if (wantRollback && late.error) {
                // N9: the late entry is still applied -- undoing the older ambient edits under it would be out of order.
                // Nothing more is undone; the ambient edits stay applied without an entry (reported).
                ue = late; ue.remaining += pushed.size();
                state = "rollback_incomplete";
                undoAvailable = false;
                ambientLeftApplied = shared && bridge_edit::ctx().aggregate && bridge_edit::ctx().native && bridge_edit::ctx().native->hasAmbientMacro(bridge_edit::ctx().aggregate);
                bridge_edit::reset(!bridge_edit::fault().any);
            } else {
                if (shared) cr = bridge_edit::close(!wantRollback, label);
                auto verifyOne = [&]() {                                      // H1 / N5: exactly one new labelled entry
                    const auto after = bridge_undo_fold::shot(host, session.history, session.preTop);
                    const auto d = bridge_undo_fold::delta(beforeClose, after);
                    if (d.drift || d.pushed.size() != 1) return d.pushed.empty() ? "applied_merged_into_an_earlier_entry_or_not_recorded" : "applied_with_unexpected_history_entries";
                    if (!host.labelled(d.pushed[0], label)) return "applied_entry_label_not_verified";
                    pushed.insert(pushed.begin(), d.pushed[0]);
                    return (const char*)nullptr;
                };
                if (wantRollback) {
                    if (cr.rollbackFailedCommitted) {
                        const size_t earlier = pushed.size();                 // R4: entries the transaction pushed before
                        const char* bad = verifyOne();                        // N5: the fallback is checked like H1
                        state = bad ? "rollback_unavailable_applied_not_undoable"
                              : earlier ? "rollback_unavailable_committed_after_earlier_entries_multiple_undo_steps"
                                        : "rollback_unavailable_committed_as_one_entry";
                        if (bad) ambientLeftApplied = true;                   // R3: committed but not verified as an entry
                        // R4 (build 41): with earlier entries one Undo no longer reverts the transaction -> not "available"
                        undoAvailable = !bad && !earlier;
                        if (!bad && earlier) ue.remaining += earlier + 1;
                    } else if (shared && !cr.nativeOk) {
                        state = "rollback_unavailable_applied_not_undoable";  // e.g. a failed child under an unpinned class
                        undoAvailable = false;
                        ambientLeftApplied = true;                            // R3: the macro's undo failed, edits stay
                    } else if (!bracketed) {
                        state = "rollback_unavailable_history_not_bracketable"; undoAvailable = false;
                        // R18 (build 43): during a take nothing is rolled back -- say so when an earlier item stays applied
                        if (takeUnbracketed)
                            for (size_t k = 0; k < meta.size() && k < replies.size(); ++k)
                                if ((replyOk(replies[k]) && replies[k].find("\"read_only\":true") == std::string::npos) ||
                                    replies[k].find("\"take_effect_unknown\":true") != std::string::npos) {   // R26 (build 44)
                                    state = "partially_applied_unbracketed_while_recording"; break;
                                }
                    }
                    else {
                        ue = bridge_undo_fold::undoExactly(host, session.history, pushed);
                        ue.undone += late.undone;
                        rolledBack = !ue.error && host.top(session.history) == session.preTop && !bridge_edit::fault().any;
                        state = rolledBack ? "rolled_back" : "rollback_incomplete";
                        undoAvailable = false;                                // N10: nothing of the transaction to undo
                    }
                } else {
                    state = "committed";
                    if (shared && cr.hadMacro) {
                        if (!cr.submitted) state = "applied_not_undoable_final_submit_failed";
                        else if (const char* bad = verifyOne()) state = bad;
                        if (strcmp(state, "committed")) undoAvailable = false;
                    }
                }
            }
            if (!bridge_edit::fault().any && opt.single && !wantRollback && state && !strcmp(state, "committed") && !session.history) {
                state = "committed_no_project_history";                       // nothing reached a project history
                noHistory = true;
            } else if (!bridge_edit::fault().any && opt.single && !wantRollback && state && !strcmp(state, "committed") && !bracketed) {
                fold = bridge_undo_fold::finish(host, session, false, label);  // count only
                state = fold.counted && fold.entries <= 1 ? "committed" : "applied_history_not_bracketable";
                one = fold.counted && fold.entries <= 1;
                if (takeUnbracketed) { state = "applied_unbracketed_while_recording"; one = false; undoAvailable = false; }
            } else if (!bridge_edit::fault().any && opt.single && !wantRollback && state && !strcmp(state, "committed")) {
                LARGE_INTEGER g0{}, g1{};
                QueryPerformanceCounter(&g0);
                fold = bridge_undo_fold::finish(host, session, true, label);
                QueryPerformanceCounter(&g1);
                foldUs = span(g0, g1);
                one = fold.counted && (fold.entries <= 1 ? (fold.entries == 0 || host.labelled(host.top(session.history), label)) : fold.verified);
                if (!one) state = fold.counted && fold.entries > 1 ? "applied_not_folded_multiple_undo_entries" : "applied_history_entries_not_verified";   // N7
            } else if (!bridge_edit::fault().any && session.history) {
                fold = bridge_undo_fold::finish(host, session, false, label);  // count only (rollback / per_item)
            }
        }
        if (!hostFault && bridge_edit::fault().any) {                        // H5: a fault in a seal / final Submit / rollback
            hostFault = true;
            state = "unknown_after_host_fault";
            undoAvailable = false;
            rolledBack = false;
            one = false;
            tainted() = true;
            bridge_edit::reset(false);
        }
        // N1: a kind is covered only when the transaction's outcome provably covers EVERY item that created it.
        const bool committedOne = state && !strcmp(state, "committed") && one;
        const bool committedAny = state && !strncmp(state, "committed", 9);      // incl. committed_no_project_history
        const bool reverted = state && !strcmp(state, "rolled_back") && rolledBack;
        // R9 (build 42): items whose change lives OUTSIDE the project History (insert bypass/power/move, strip state,
        // plug-in items) are not reached by the History rollback. Their receipts are retired only on COMMIT. On a
        // completed rollback each one is undone through its own receipt undo (bridge_edit::outsideUndoHook), newest
        // item first, BEFORE anything is cleared; an undo that fails or is unavailable keeps that receipt pending and
        // the state becomes rolled_back_partial_outside_history (items listed). Any other outcome keeps them pending.
        auto outsideItem = [&](size_t k) {
            const ItemMeta& m = meta[k];
            return !m.joined && !m.ownEntries && !m.joinFault && !m.failedChildren && k < replies.size() && replyOk(replies[k]) &&
                   replies[k].find("\"read_only\":true") == std::string::npos;
        };
        // R9 follow-through (build 43): the item's OWN receipt undo is the wire it printed as "undo_operation" (insert
        // bypass / power / move, strip slot bypass / power, plug-in loads ...). Its stashed receipt (R20) goes back into
        // the empty slot first; the undo runs as a normal op (earlier receipts of this transaction do not gate it) and
        // counts only if it replied ok AND that kind is no longer pending. A test may override with outsideUndoHook.
        std::string undoError;   // build 46a: why the last undoOutside did not count (reported per step)
        auto undoOutside = [&](size_t k, const std::string& name) -> bool {
            undoError.clear();
            auto& st = bridge_edit::stashed();
            for (size_t i = st.size(); i-- > 0;)
                if (st[i].item == k && st[i].kind == name) {
                    if (!bridge_edit::unstash(st[i])) { undoError = "stashed_receipt_slot_occupied"; return false; }   // keep it
                    st.erase(st.begin() + long(i));
                    break;
                }
            if (bridge_edit::outsideUndoHook()) return bridge_edit::outsideUndoHook()(name.c_str());
            std::string wire;
            // Build 46a (live d44 R9): the item's own undo wire runs as ONE op through runOne (never re-split), so a comma
            // inside it is data -- the insert move undo carries expected_instances=a,b,... and build 44 refused it here
            // without running it (move undo:false, then the older bypass undo could not find its plug-in in slot 0).
            // R53 (build 46): the wire is the reply's TOP-LEVEL "undo_operation" string and must name an allowlisted
            // undo op (allowedUndoWire); a comma inside it is data (46a, live d44 R9).
            if (k >= replies.size() || !topLevelString(replies[k], "undo_operation", wire)) { undoError = "item_printed_no_undo_operation"; return false; }
            if (!allowedUndoWire(wire)) { undoError = "printed_undo_operation_not_an_allowlisted_undo_op"; return false; }
            if (k >= ops.size() || !allowedUndoWireFor(ops[k], wire)) { undoError = "printed_undo_operation_not_the_items_own_family_undo"; return false; }
            const bool filterWas = bridge_edit::txr().filter;
            bridge_edit::txr().filter = true;
            std::string undoReply;
            const bool captured = runOne(transactionSubId(id, ++subSeq), wire, undoReply);
            bridge_edit::txr().filter = filterWas;
            if (!captured) { undoError = "undo_reply_capture_failed"; return false; }
            if (bridge_edit::fault().any) { undoError = "host_fault_state_unknown"; return false; }
            if (!replyOk(undoReply)) { if (!fieldValue(undoReply, "error", undoError) || undoError.empty()) undoError = "undo_reply_not_ok"; return false; }
            bridge_edit::PendingList now;
            if (!pendingNow(now)) { undoError = "pending_inventory_unreadable"; return false; }
            // R47 (build 46a): done = THIS item's receipt (kind + number) is gone. Another receipt of the same kind
            // (e.g. a second clip's original-tempo receipt from another item) does not make this undo "not done".
            for (const auto& cr : meta[k].createdReceipts)
                if (cr.first == name)
                    for (const auto& e : now) if (e.first == cr.first && e.second == cr.second) { undoError = "receipt_still_pending_after_undo"; return false; }
            return true;
        };
        if (reverted && !hostFault && !projectChanged) {
            // R30 (build 44): after a failed newer undo, older undos run only for kinds whose undo re-checks the exact
            // binding (insert bypass / power / move: plug-in, slot identity, channel, CID -- a changed slot refuses);
            // any other kind is not attempted. Every step is reported in outside_undo_steps.
            // Build 46a (R47): the clip original-tempo undo also re-checks its exact binding (its receipt's project pin,
            // clip identity and the tempo it wrote; any change refuses with no write), so it runs after a failed newer undo.
            auto bindingChecked = [](const std::string& n) { return n == "insert_slot_bypass" || n == "insert_slot_power" || n == "insert_slot_move" ||
                                                                    n == "audio_clip_original_tempo"; };
            bool failedNewer = false;
            for (size_t k = meta.size(); k-- > 0;) {
                if (!outsideItem(k)) continue;
                // Build 51 (live build 49 t2: an ACID item that was already 150 answered changed:false and made no receipt,
                // and the rollback was reported partial): an item that changed nothing and created no receipt has nothing
                // to undo -- it is reported as such and never makes the rollback partial.
                if (meta[k].createdKinds.empty() && k < replies.size() && replyChangedNothing(replies[k])) {
                    char step[160];
                    snprintf(step, sizeof step, "%s{\"item\":%zu,\"kind\":null,\"receipt\":null,\"undone\":false,\"attempted\":false,\"nothing_to_undo\":true,\"undo_error\":null}",
                             outsideUndoSteps.empty() ? "" : ",", k + 1);
                    outsideUndoSteps += step;
                    continue;
                }
                bool all = !meta[k].createdKinds.empty();                   // no receipt = no exact undo route
                for (const auto& name : meta[k].createdKinds) {
                    const bool skip = failedNewer && !bindingChecked(name);
                    const bool done = !skip && !bridge_edit::fault().any && undoOutside(k, name);
                    if (done) outsideUndone.push_back(name); else all = false;
                    char step[512];
                    unsigned long long number = 0; for (const auto& made : meta[k].createdReceipts) if (made.first == name) number = made.second;
                    std::string why; if (!done && !skip) for (char ch : undoError) if (isalnum((unsigned char)ch) || ch == '_') why.push_back(ch);
                    if (why.size() > 160) why.resize(160);
                    // build 46a: the receipt number and, for an undo that did not count, the undo's own error
                    snprintf(step, sizeof step, "%s{\"item\":%zu,\"kind\":\"%s\",\"receipt\":\"%llu\",\"undone\":%s,\"attempted\":%s,\"after_failed_newer_undo\":%s,\"undo_error\":%s%s%s}",
                             outsideUndoSteps.empty() ? "" : ",", k + 1, name.c_str(), number, done ? "true" : "false", skip ? "false" : "true",
                             failedNewer ? "true" : "false", why.empty() ? "" : "\"", why.empty() ? "null" : why.c_str(), why.empty() ? "" : "\"");
                    outsideUndoSteps += step;
                    if (!done) failedNewer = true;
                    if (bridge_edit::fault().any) break;
                }
                if (!all) outsideNotUndone.push_back(std::to_string(k + 1));
                if (bridge_edit::fault().any) break;
            }
            if (!outsideNotUndone.empty()) { state = "rolled_back_partial_outside_history"; rolledBack = false; projectHistoryRolledBack = true; }
        }
        // R51 (build 46): an item that applied but whose History entry is not the bridge's (settle disposition
        // AppliedUnowned, "not_individually_rollbackable") and that neither joined the transaction's entry nor pushed an
        // own entry has no route a rollback can take: never counted as rolled back.
        for (size_t k = 0; k < meta.size() && k < replies.size(); ++k)
            if (replies[k].find("\"not_individually_rollbackable\":true") != std::string::npos && !meta[k].joined && !meta[k].ownEntries)
                notRollbackable.push_back(std::to_string(k + 1));
        if (rolledBack && !notRollbackable.empty()) { state = "rolled_back_partial_not_individually_rollbackable"; rolledBack = false; projectHistoryRolledBack = true; }
        for (size_t k = 0; k < meta.size(); ++k) {
            const ItemMeta& m = meta[k];
            const bool historyEffect = (m.joined || m.ownEntries) && !m.failedChildren && !m.joinFault;
            const bool outside = outsideItem(k) && !hostFault;
            bool itemCovered = (committedOne || reverted) && historyEffect;
            if (outside && committedAny) {
                itemCovered = true;                                          // commit: its change stays, as asked
                for (const auto& name : m.createdKinds) {
                    bridge_edit::destroyStashed(k, name);                      // R20: retired with the commit
                    bool have = false; for (auto& x : outsideRetired) have = have || x == name;
                    if (!have) outsideRetired.push_back(name);
                }
            }
            if (outside && reverted)                                         // rollback: covered only if its undo ran
                for (const auto& name : m.createdKinds) {
                    bool undone = false; for (auto& x : outsideUndone) undone = undone || x == name;
                    auto& into = undone ? covered : uncovered;
                    bool have = false; for (auto& x : into) have = have || x == name;
                    if (!have) into.push_back(name);
                }
            else
                for (const auto& name : m.createdKinds) {
                    auto& into = itemCovered ? covered : uncovered;
                    bool have = false; for (auto& x : into) have = have || x == name;
                    if (!have) into.push_back(name);
                }
        }
        for (auto& u : uncovered) for (size_t i = covered.size(); i-- > 0;) if (covered[i] == u) covered.erase(covered.begin() + long(i));
        {   // R20: anything still stashed goes back into its slot (pending, uncovered) or is parked (pending, listed)
            const size_t parked0 = bridge_edit::parked().size();
            bridge_edit::unstashOrPark();
            for (size_t i = parked0; i < bridge_edit::parked().size(); ++i) parkedKinds.push_back(bridge_edit::parked()[i].kind);
        }
        if (opt.single && !hostFault && !projectChanged) retired = bridge_edit::retireTransactionReceipts(covered);   // H3 / N1
    } catch (...) {
        internal = true;
        state = "internal_exception_in_finish_state_unverified";
        undoAvailable = false;
        one = false;
        if (!failedAt) { failedAt = ops.size() + 1; stopReason = state; }
    }
    void* ourEntry = nullptr;                                                  // d40 live (build 42): fold_history_entries input
    if (!hostFault && !bridge_edit::fault().any && one && session.history && state && !strcmp(state, "committed")) {
        void* top = host.top(session.history);
        if (top && top != session.preTop && host.labelled(top, label)) { pruneOwnEntriesAmortized(host, session.history); ourEntry = top; noteOwnEntry(top, label); }
    }
    const bool mergedMode = opt.single && (!everShared || sealed || ownTotal);
    const char* mode = !opt.single ? "per_item" : !everShared ? "merged" : (sealed || ownTotal) ? "shared_sealed_and_folded" : "shared";
    const bool receiptsHeld = !opt.single || hostFault || projectChanged || (retired.inventoryOk && retired.after == retired.before);
    const bool allOk = okCount == ops.size() && !failed && (!opt.single || noHistory || (state && !strcmp(state, "committed") && undoAvailable && one) ||
                       (takeUnbracketed && state && !strcmp(state, "applied_unbracketed_while_recording")));
    const char* bracketError = !opt.single ? nullptr : mergedMode ? fold.error : nullptr;
    // M2: items that reported ok but changed nothing on the project history (MixConsole / plug-in / other state):
    // a rollback does not reach them.
    std::vector<std::string> outside;
    for (size_t k = 0; k < meta.size() && k < replies.size(); ++k)
        if (replyOk(replies[k]) && !meta[k].joined && !meta[k].ownEntries && replies[k].find("\"read_only\":true") == std::string::npos)
            outside.push_back(std::to_string(k + 1));

    fprintf(f, "\"ok\":%s,\"%s\":true,\"count\":%zu,\"run\":%zu,\"ok_count\":%zu,\"failed_at\":",
            allOk ? "true" : "false", kind, ops.size(), replies.size(), okCount);
    if (failedAt) fprintf(f, "%zu", failedAt); else fputs("null", f);
    fprintf(f, ",\"state\":\"%s\",\"single_undo_goal_met\":%s,\"undo_available\":%s,\"items_us\":%llu,\"undo_requested\":\"%s\",\"undo_mode\":\"%s\",\"on_error\":\"%s\","
               "\"keep_overridden\":",
            state ? state : (opt.single ? "none" : "per_item"), (one || noHistory) ? "true" : "false", undoAvailable ? "true" : "false", span(t0, t1),
            opt.single ? "single" : "per_item", mode, opt.rollback ? "rollback" : "keep");
    jsonString(f, keepOverridden);
    fprintf(f, ",\"one_host_undo_bracket\":%s,\"undo_entries\":", one ? "true" : "false");
    if (fold.counted) fprintf(f, "%zu", fold.undoEntries()); else fputs("null", f);
    fputs(",\"pushed_project_history_entries\":", f);
    if (fold.counted) fprintf(f, "%zu", fold.entries); else fputs("null", f);
    fprintf(f, ",\"rolled_back\":%s,\"rollback_undone_entries\":%zu,\"rollback_remaining_entries\":%zu,\"rollback_error\":",
            rolledBack ? "true" : "false", ue.undone, ue.remaining);
    jsonString(f, ue.error);
    fprintf(f, ",\"ambient_edits_left_applied_without_entry\":%s", ambientLeftApplied ? "true" : "false");
    fprintf(f, ",\"project_history_rolled_back\":%s,\"outside_history_undone\":", (rolledBack || projectHistoryRolledBack) ? "true" : "false");   // R9
    jsonList(f, outsideUndone);
    fprintf(f, ",\"outside_undo_steps\":[%s]", outsideUndoSteps.c_str());   // R30 (build 44)
    fputs(",\"outside_history_items_not_undone_receipts_kept\":", f);
    jsonList(f, outsideNotUndone);
    fputs(",\"items_not_individually_rollbackable\":", f);   // R51 (build 46)
    jsonList(f, notRollbackable);
    fputs(",\"outside_receipts_held_between_items\":", f);   // R20 (build 43)
    jsonList(f, stashedKinds);
    fputs(",\"outside_receipts_parked\":", f);
    jsonList(f, parkedKinds);
    // R29 (build 44): a parked receipt is applied and still bridge-undoable via restore_parked_receipt + the family undo
    if (!parkedKinds.empty()) fputs(",\"parked_undo_route\":\"restore_parked_receipt:kind=<kind>:serial=<pending serial> then the family undo op\"", f);
    if (sealNoEntry) {                                                    // R6 (build 41)
        fprintf(f, ",\"seal_no_entry\":{\"current_top_entry\":\"%llx\",\"top_entry_is_this_transactions\":%s,\"warning\":"
                   "\"the sealed segment was submitted but recorded no entry of its own; its edits most likely went into the current top History entry, so ONE manual Undo of that entry may revert both\"}",
                (unsigned long long)(uintptr_t)sealNoEntryTop, sealNoEntryTopOurs ? "true" : "false");
    }
    if (takeUnbracketed) {
        fputs(",\"undo_bracket\":\"unavailable_while_recording\"", f);   // d40 live (build 42)
        std::vector<std::string> applied;                                   // R18 (build 43): what stays applied
        for (size_t k = 0; k < meta.size() && k < replies.size(); ++k)
            if (replyOk(replies[k]) && replies[k].find("\"read_only\":true") == std::string::npos) applied.push_back(std::to_string(k + 1));
        fputs(",\"items_left_applied_while_recording\":", f);
        jsonList(f, applied);
        std::vector<std::string> unknownEffect;                             // R26 (build 44): ok:false, effect unknown
        for (size_t k = 0; k < meta.size() && k < replies.size(); ++k)
            if (replies[k].find("\"take_effect_unknown\":true") != std::string::npos) unknownEffect.push_back(std::to_string(k + 1));
        fputs(",\"items_effect_unknown_while_recording\":", f);
        jsonList(f, unknownEffect);
    }
    if (!bridge_edit::fault().any) emitFoldBlockingReceipts(f, true);   // d42 live (build 44)
    fprintf(f, ",\"rollback_scope\":\"project_history_and_joined_edits_only\",\"items_without_project_history_effect\":");
    jsonList(f, outside);
    fprintf(f, ",\"joined_submits\":%zu,\"failed_native_children\":%zu,\"own_history_entries\":%zu,\"sealed_entries\":%zu,\"final_submit_us\":%llu,"
               "\"final_submit_called\":%s,\"rollback_us\":%llu,\"fold_us\":%llu,\"notify_redraw_us\":null,\"folded\":%s,\"history_label\":",
            joinedTotal, failedChildren, ownTotal, sealed, cr.submitted ? cr.us : 0ULL, cr.submitted ? "true" : "false", cr.rolledBack ? cr.us : 0ULL, foldUs,
            fold.folded ? "true" : "false");
    if (one) jsonString(f, labelUtf8.c_str()); else fputs("null", f);
    fputs(",\"history_entry\":", f);
    if (ourEntry) fprintf(f, "\"%llx\"", (unsigned long long)(uintptr_t)ourEntry); else fputs("null", f);
    fputs(",\"bracket\":", f);
    jsonString(f, !opt.single ? "none" : mergedMode ? "project_history_fold_into_oldest_entry" : "shared_mode1_edit_aggregate");
    fputs(",\"bracket_error\":", f);
    jsonString(f, bracketError);
    fputs(",\"shared_unavailable\":", f);
    jsonString(f, opt.single && !everShared ? (sharedWhy ? sharedWhy : "not_opened") : (opt.single && sharedWhy ? sharedWhy : nullptr));
    fputs(",\"history_drift\":", f);
    jsonString(f, driftWhy);
    fprintf(f, ",\"order_hazard_at_item\":");
    if (hazardAt) fprintf(f, "%zu", hazardAt); else fputs("null", f);
    fputs(",\"host_fault\":", f);
    if (hostFault) {
        const auto& hf = bridge_edit::fault();
        fprintf(f, "{\"code\":\"%08lx\",\"address_rva\":\"%llx\",\"where\":", hf.code, hf.addressRva);
        jsonString(f, hf.where);
        fputs(",\"state_unknown\":\"project content and history after the faulting call; no rollback was attempted; this bridge refuses every write until Cubase restarts\"}", f);
    } else fputs("null", f);
    fprintf(f, ",\"receipts\":{\"before\":%zu,\"after\":%zu,\"invariant_held\":%s,\"retired\":", retired.before, retired.after, receiptsHeld ? "true" : "false");
    jsonList(f, retired.retired);
    {   // R13 (build 42): a kind already retired between items is not "kept pending"
        std::vector<std::string> kept;
        for (auto& u : uncovered) { bool gone = false; for (auto& b : betweenRetired) gone = gone || b == u; if (!gone) kept.push_back(u); }
        fputs(",\"kept_pending_not_provably_covered\":", f);
        jsonList(f, kept);
    }
    fputs(",\"still_pending\":", f);
    jsonList(f, retired.stillPending);
    fputs(",\"retired_between_items\":", f);
    jsonList(f, betweenRetired);
    {
        std::vector<std::string> outsideDone;
        for (auto& o : outsideRetired) for (auto& r : retired.retired) if (o == r) { outsideDone.push_back(o); break; }
        fputs(",\"retired_outside_project_history\":", f);
        jsonList(f, outsideDone);
    }
    fputs("},\"histories\":{\"project\":", f);
    if (fold.counted) fprintf(f, "%zu", fold.undoEntries()); else fputs("null", f);
    fputs(",\"mixconsole\":\"separate_not_counted_not_merged\"},\"item_receipts_left\":", f);
    jsonList(f, bridge_edit::txr().noted);
    fputs(",\"items_timing\":[", f);
    for (size_t k = 0; k < meta.size(); ++k) {
        const ItemMeta& m = meta[k];
        fprintf(f, "%s{\"item_us\":%llu,\"execute_us\":%llu,\"joined_submits\":%zu,\"empty_submits\":%zu,\"own_history_entries\":%zu,\"sealed_before\":%s,\"note\":",
                k ? "," : "", m.itemUs, m.executeUs, m.joined, m.empty, m.ownEntries + m.foreign, m.sealedBefore ? "true" : "false");
        jsonString(f, m.note);
        fputc('}', f);
    }
    fputs("],\"items\":[", f);
    for (size_t k = 0; k < replies.size(); ++k) { if (k) fputc(',', f); fputs(replies[k].c_str(), f); }
    fputs("],\"error\":", f);
    jsonString(f, stopReason ? stopReason : (state && strcmp(state, "committed") && opt.single && !failed ? state : nullptr));
    fputc('}', f);
}

static void registeredParameters(FILE* f, const char* arg) {
    unsigned long long object = 0, offset = 0x28;
    int n = 0;
    if (!arg || sscanf_s(arg, "object=%llx%n", &object, &n) != 1 || !object) { controlError(f, "object_hex_required"); return; }
    if (arg[n]) {
        int m = 0;
        if (sscanf_s(arg + n, ":offset=%llx%n", &offset, &m) != 1 || arg[n + m] || offset > 0x1000 || offset % 8) {
            controlError(f, "offset_hex_multiple_of_8_at_most_0x1000"); return;
        }
    }
    const uintptr_t image = uintptr_t(GetModuleHandleW(nullptr));
    uintptr_t vt = 0, first = 0, last = 0, cap = 0;
    if (!nativeWindowContextRead(uintptr_t(object), &vt, 8) || !nativeWindowContextRead(uintptr_t(object + offset), &first, 8) ||
        !nativeWindowContextRead(uintptr_t(object + offset + 8), &last, 8) || !nativeWindowContextRead(uintptr_t(object + offset + 16), &cap, 8)) {
        controlError(f, "object_memory_unreadable"); return;
    }
    const bool shaped = first && last >= first && cap >= last && (last - first) % 0x28 == 0 && (last - first) / 0x28 <= 512;
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"host_calls\":0,\"object\":\"%llx\",\"object_vtable_rva\":\"%llx\",\"vector_offset\":\"%llx\","
               "\"row_size\":40,\"source\":\"0x46cf2f0 register -> 0x46cd970 push_back {Param*,std::string}\",\"rows\":[",
            shaped ? "true" : "false", object, (unsigned long long)(vt > image ? vt - image : 0), offset);
    if (shaped) {
        size_t shown = 0;
        for (uintptr_t row = first; row < last; row += 0x28) {
            uintptr_t param = 0, sizeWord = 0, capWord = 0, textPtr = 0;
            char name[96]{};
            bool okRow = nativeWindowContextRead(row, &param, 8) && nativeWindowContextRead(row + 0x18, &sizeWord, 8) &&
                         nativeWindowContextRead(row + 0x20, &capWord, 8);
            if (okRow && sizeWord < sizeof(name)) {
                if (capWord < 16) okRow = nativeWindowContextRead(row + 8, name, size_t(sizeWord));
                else okRow = nativeWindowContextRead(row + 8, &textPtr, 8) && nativeWindowContextRead(textPtr, name, size_t(sizeWord));
            } else okRow = false;
            for (char& c : name) if (c && (c < 32 || c > 126)) c = '?';
            if (shown++) fputc(',', f);
            fputs("{\"name\":", f);
            if (okRow) jsonString(f, name); else fputs("null", f);
            uintptr_t pvt = 0;
            unsigned char raw[0x40]{};
            const bool rawOk = param && nativeWindowContextRead(param, &pvt, 8) && nativeWindowContextRead(param, raw, sizeof(raw));
            fprintf(f, ",\"param\":\"%llx\",\"param_vtable_rva\":\"%llx\",\"raw64\":\"", (unsigned long long)param,
                    (unsigned long long)(rawOk && pvt > image ? pvt - image : 0));
            if (rawOk) for (unsigned char b : raw) fprintf(f, "%02x", b);
            fputs("\"}", f);
        }
    }
    fputs("],\"error\":", f);
    jsonString(f, shaped ? nullptr : "no_registered_parameter_vector_at_this_offset");
    fputc('}', f);
}

// d40 live (build 42): fold_history_entries:entries=<hex>,<hex>,...[:label=<hex UTF-8>]
// Folds the top N project-History entries into ONE (the build-35 fold, bridge_undo_fold::finish) so a client batch of
// N transactions -- each needing its own reply -- ends as one Undo with one extra exchange. Named protection: the top N
// entries must be EXACTLY the listed ones (any order), each one an entry a committed transaction of this bridge left
// (history_entry in its reply) still carrying its recorded label; anything else on top -- the user's own step, a
// foreign entry, an entry below ours -- refuses before any host write. Never inside a transaction; never while the
// History is grouped (a recording take) or with receipts pending (finish refuses). Reply: before/after entry counts,
// resulting entry id and label.
// build 43 (coordinator c/f): read_batch:items=<hex op>,<hex op>,... -- read-only ops only (readOnlyOp), run in order in
// ONE exchange, each reply carried in "items"; ${j.field} / ${j.field.k} substitution as in transactions (a later read
// can use an id an earlier read returned). No History session, no receipt filter, no seal: there is nothing to
// bracket. A non-read item refuses the whole batch BEFORE anything runs; a failed read does not stop the batch (its
// reply says so). After a host fault nothing further runs. E.g. one automation lane = points + the Read/Write fields
// + the parameter binding in one exchange.
static void readBatch(FILE* f, unsigned long long id, const char* arg) {
    if (!arg || strncmp(arg, "items=", 6)) { controlError(f, "read_batch_items_hex_list_required"); return; }
    const char* list = arg + 6;
    const char* end = list + strlen(list);
    std::vector<std::string> ops;
    for (const char* p = list; p < end;) {
        const char* comma = static_cast<const char*>(memchr(p, ',', size_t(end - p)));
        const char* stop = comma ? comma : end;
        std::string op;
        if (!hexText(p, stop, op)) { controlError(f, "read_batch_item_hex_invalid"); return; }
        if (!strncmp(op.c_str(), "read_batch", 10) || !readOnlyOp(op.c_str()) || !batchReadableOp(op.c_str())) {   // R31
            fprintf(f, "\"read_batch_refused_item\":%zu,", ops.size() + 1);
            controlError(f, "read_batch_item_is_not_a_read_only_op_send_writes_in_a_transaction"); return;
        }
        ops.push_back(std::move(op));
        if (!comma) break;
        p = comma + 1;
        if (p == end) { controlError(f, "read_batch_empty_trailing_item"); return; }
    }
    if (ops.empty()) { controlError(f, "read_batch_items_hex_list_required"); return; }
    std::vector<std::string> replies;
    std::vector<unsigned long long> us;
    LARGE_INTEGER freq{}; QueryPerformanceFrequency(&freq);
    size_t okCount = 0, bytes = 0;
    ReadScratch scratch;
    bool faulted = false;
    for (size_t k = 0; k < ops.size(); ++k) {
        std::string op = ops[k], reply;
        LARGE_INTEGER a{}, b{}; QueryPerformanceCounter(&a);
        if (const char* e = substitute(op, replies)) reply = std::string("{\"ok\":false,\"executed\":false,\"error\":\"") + e + "\"}";
        else if (!readOnlyOp(op.c_str()) || !batchReadableOp(op.c_str())) reply = "{\"ok\":false,\"executed\":false,\"error\":\"read_batch_substituted_item_is_not_a_read_only_op\"}";
        else if (!readOnce(scratch,id, op, reply)) reply = "{\"ok\":false,\"executed\":\"unknown\",\"error\":\"read_batch_item_reply_capture_failed\"}";
        QueryPerformanceCounter(&b);
        us.push_back(freq.QuadPart ? (unsigned long long)((b.QuadPart - a.QuadPart) * 1000000 / freq.QuadPart) : 0ULL);
        bytes += reply.size();
        if (bytes > (8u << 20)) reply = std::string("{\"ok\":") + (replyOk(reply) ? "true" : "false") + ",\"reply_truncated\":true}";
        if (replyOk(reply)) ++okCount;
        replies.push_back(std::move(reply));
        if (bridge_edit::fault().any) { faulted = true; break; }   // no further host call after a fault
    }
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"read_batch\":true,\"count\":%zu,\"run\":%zu,\"ok_count\":%zu,\"host_fault\":%s,\"items_us\":[",
            okCount == ops.size() ? "true" : "false", ops.size(), replies.size(), okCount, faulted ? "true" : "false");
    for (size_t k = 0; k < us.size(); ++k) fprintf(f, "%s%llu", k ? "," : "", us[k]);
    fputs("],\"items\":[", f);
    for (size_t k = 0; k < replies.size(); ++k) { if (k) fputc(',', f); fputs(replies[k].c_str(), f); }
    fputs("],\"error\":", f);
    jsonString(f, faulted ? "host_fault_state_unknown" : okCount == ops.size() ? nullptr : "some_reads_failed_see_items");
    fputc('}', f);
}

// R29 (build 44): restore_parked_receipt:kind=<kind>:serial=<n> -- put a parked receipt back into its family's empty
// slot so the family's own undo_/retain_ op (receipt=<n>) works again. Bridge state only (no host call, no project
// change); refused while a transaction runs.
static void restoreParkedReceipt(FILE* f, unsigned long long, const char* arg) {
    char kind[96]{};
    unsigned long long serial = 0;
    int n = 0;
    if (!arg || sscanf(arg, "kind=%95[A-Za-z0-9_]:serial=%llu%n", kind, &serial, &n) != 2 || arg[n] || !serial) {
        controlError(f, "restore_parked_receipt_kind_and_serial_required"); return;
    }
    if (bridge_edit::txr().on) { controlError(f, "restore_parked_receipt_refused_inside_a_transaction"); return; }
    const int r = bridge_edit::restoreParked(kind, serial);
    if (r != 1) {
        controlError(f, r == 0 ? "no_parked_receipt_of_this_kind_and_serial"
                     : r == -1 ? "family_slot_holds_another_receipt_undo_or_retain_it_first" : "no_stash_route_for_this_kind");
        return;
    }
    fprintf(f, "\"ok\":true,\"restored\":true,\"kind\":\"%s\",\"receipt\":\"%llu\",\"next\":\"the_family_undo_or_retain_op_with_this_receipt\",\"error\":null}", kind, serial);
}


// d42 live (build 45, item 4): goal "any batch = one Undo". A STANDALONE write that pushes exactly one project-History
// entry (create_tracks, single calls outside a transaction) registers that entry as the bridge's own (pinned row), so
// fold_history_entries can include it. Called by the writeSnapshot wrapper around every standalone, non-read op.
// Only exactly one new entry directly above the previous top is registered; anything else is left alone (reported).
static bool standaloneFoldCandidate(const char* op) {
    return op && strncmp(op, "transaction:", 12) && strncmp(op, "apply_to_set:", 13) && strncmp(op, "fold_history_entries:", 21) &&
           strncmp(op, "read_batch:", 11) && !bridge_edit::txr().on;
}
// L2 (build 46a): an op that pumps the UI between the two reads could let a USER edit become the new top. The
// registration therefore also requires that no user keyboard/mouse input reached Windows during the op
// (GetLastInputInfo tick unchanged): a hand edit needs input, so an entry pushed while input arrived is not pinned.
struct StandaloneTop { bool have = false; void* history = nullptr; void* top = nullptr; bool inputKnown = false; DWORD lastInput = 0; };
static bool standaloneLastInput(DWORD& tick) { LASTINPUTINFO li{}; li.cbSize = sizeof li; if (!GetLastInputInfo(&li)) return false; tick = li.dwTime; return true; }
static StandaloneTop standaloneTopBefore() {
    StandaloneTop t;
    if (bridge_edit::fault().any || tainted()) return t;
    const auto& host = undoHost();
    bridge_undo_fold::Session s;
    host.open(s);
    if (s.history && s.bracketable && !bridge_edit::fault().any) {
        void* node = host.currentNode(s.history);
        void* e = node ? host.nodeEntry(node) : nullptr;
        if (e != reinterpret_cast<void*>(1) && !bridge_edit::fault().any) { t.have = true; t.history = s.history; t.top = e; t.inputKnown = standaloneLastInput(t.lastInput); }
    }
    if (!bridge_edit::fault().any) host.close(s);
    return t;
}
static void appendReplyMembers(FILE* f, const char* members) {
    if (!f || fflush(f) || fseek(f, -1, SEEK_END)) return;
    const int c = fgetc(f);
    if (c != '}' || fseek(f, -1, SEEK_END)) { fseek(f, 0, SEEK_END); return; }
    fputs(members, f);
    fputc('}', f);
}
// Build 57: emit "zero_effect":true on provably zero-host-effect pre-submit refusals (Class A whitelist + no_change_requested with submitted:false).
static void appendProvenZeroEffect(FILE* f) {
    if (!f || fflush(f)) return;
    const long end = ftell(f);
    if (end <= 2 || end > 1048576 || fseek(f, 0, SEEK_SET)) { fseek(f, 0, SEEK_END); return; }
    std::string reply((size_t)end, '\0');
    const size_t got = fread(&reply[0], 1, (size_t)end, f);
    fseek(f, 0, SEEK_END);
    if (got != (size_t)end) return;
    bool okFalse = false, hasSubmitted = false, submittedFalse = false, hasZeroEffect = false;
    std::string err;
    for (const auto& kv : replyTopLevel(reply)) {
        if (kv.first == "ok" && kv.second == "false") okFalse = true;
        else if (kv.first == "submitted") { hasSubmitted = true; if (kv.second == "false") submittedFalse = true; }
        else if (kv.first == "zero_effect") hasZeroEffect = true;
        else if (kv.first == "error" && kv.second.size() >= 2 && kv.second.front() == '"' && kv.second.back() == '"') {
            err = kv.second.substr(1, kv.second.size() - 2);
        }
    }
    if (!okFalse || (hasSubmitted && !submittedFalse) || hasZeroEffect || err.empty()) return;
    static const char* const kProvenZero[] = {
        "SetFx_slot_transport_or_foreground_changed_before_submit",
        "SetFx_slot_transport_or_foreground_changed_before_clear",
        "instrument_parameter_target_changed_before_submit",
        "render_project_or_history_changed_before_submit",
        "normal_left_identity_pin_failed_before_submit",
        "part_geometry_identity_pin_failed_before_submit",
        "strip_load_baseline_changed_before_submit",
        "history_or_aggregate_changed_before_submit",
        "Audio_extend_beyond_clip_bounds",
    };
    bool matched = (!strcmp(err.c_str(), "no_change_requested") && submittedFalse);
    for (const char* code : kProvenZero) if (err == code) { matched = true; break; }
    if (!matched) return;
    appendReplyMembers(f, submittedFalse ? ",\"zero_effect\":true" : ",\"submitted\":false,\"zero_effect\":true");
}
// Build 46 (d44 item 8, product path: write + retain were two exchanges): a standalone WRITE may end in ":retain=1".
// The suffix is stripped before the op parses its wire; after the op, every receipt it NEWLY created is retired
// exactly as bridge stop / the transaction commit retires it (the edit stays).
// R56 (build 47): only when Cubase still holds an undo for the change. A kind whose receipt is the ONLY undo route
// (undoAfterRetainHook says "none", or the kind is unknown to it) is KEPT under retain=1 and reported
// `receipt_is_only_undo`; `:retain=force` retires it anyway (the caller accepts that the edit has no undo left).
// Pure *_unknown kinds are never retired (they are recovery handles).
// Never retired: a receipt of a kind that already had a pending receipt before the op (the retirer clears the whole
// kind), any receipt when the reply is not ok (an unknown/recovery receipt stays a recovery handle), anything after a
// host fault. Inside a transaction the suffix is not stripped (the item's op then refuses its own wire).
static bool retainSuffix(const char* op, std::string& stripped, bool* force = nullptr) {
    static const char kSuffix[] = ":retain=1", kForce[] = ":retain=force";
    const size_t n = op ? strlen(op) : 0, k = sizeof(kSuffix) - 1, kf = sizeof(kForce) - 1;
    if (force) *force = false;
    if (!op || readOnlyOp(op)) return false;
    if (n > kf && !strcmp(op + n - kf, kForce)) { stripped.assign(op, n - kf); if (force) *force = true; return true; }
    if (n <= k || strcmp(op + n - k, kSuffix)) return false;
    stripped.assign(op, n - k);
    return true;
}
static bool replyTopLevelOk(FILE* f) {
    // the reply of THIS request is the whole file (one reply per mailbox file); top level = depth 1 of the object
    if (!f || fflush(f)) return false;
    const long end = ftell(f);
    if (end <= 0 || end > (long)bridge_ceiling::kWireBytes || fseek(f, 0, SEEK_SET)) { fseek(f, 0, SEEK_END); return false; }
    std::string text((size_t)end, '\0');
    const size_t got = fread(&text[0], 1, (size_t)end, f);
    fseek(f, 0, SEEK_END);
    if (got != (size_t)end) return false;
    // 52.1 (R84 latent): the same top-level parser as replyChangedNothing, so whitespace around ':' and values is tolerated.
    bool ok = false, notOk = false;
    for (const auto& kv : replyTopLevel(text)) if (kv.first == "ok") { if (kv.second == "true") ok = true; else notOk = true; }
    return ok && !notOk;
}
static void retainNewReceipts(FILE* f, const bridge_edit::PendingList& before, bool haveBefore, bool force = false) {
    std::string m = force ? ",\"retain_requested\":true,\"retain_force\":true" : ",\"retain_requested\":true,\"retain_force\":false";
    bridge_edit::PendingList after;
    if (!haveBefore || !bridge_edit::pendingHook() || !bridge_edit::pendingHook()(after) || !bridge_edit::retireHook() || bridge_edit::fault().any) {
        m += ",\"retained\":[],\"retain_kept\":null,\"retain_note\":\"pending inventory or retirer unavailable (or a host fault): every receipt kept\"";
        appendReplyMembers(f, m.c_str());
        return;
    }
    const bool ok = replyTopLevelOk(f);
    std::vector<std::string> retained, kept, undoAfter;
    bool onlyUndoKept = false;
    for (const auto& e : after) {
        bool old = false, kindBefore = false;
        for (const auto& b : before) { old = old || b == e; kindBefore = kindBefore || b.first == e.first; }
        if (old) continue;
        bool listed = false; for (const auto& r : retained) listed = listed || r == e.first;
        for (const auto& r : kept) listed = listed || !r.compare(0, e.first.size() + 1, e.first + ":");
        if (listed) continue;
        const char* route = bridge_edit::undoAfterRetainHook() ? bridge_edit::undoAfterRetainHook()(e.first.c_str()) : nullptr;
        const bool onlyUndo = !route || !strcmp(route, "none");
        const char* why = !ok ? ":reply_not_ok" : kindBefore ? ":kind_had_an_earlier_receipt" : bridge_edit::pureUnknown(e.first) ? ":pure_unknown_recovery_handle"
                        : (onlyUndo && !force) ? ":receipt_is_only_undo" : nullptr;
        if (!why && bridge_edit::retireHook()(e.first.c_str())) { retained.push_back(e.first); undoAfter.push_back(e.first + "\":\"" + (route ? route : "none")); }
        else { kept.push_back(e.first + (why ? why : ":no_retirer")); onlyUndoKept = onlyUndoKept || (why && !strcmp(why, ":receipt_is_only_undo")); }
    }
    m += ",\"retained\":[";
    for (size_t i = 0; i < retained.size(); ++i) { m += i ? ",\"" : "\""; m += retained[i]; m += '"'; }
    m += "],\"retain_kept\":[";
    for (size_t i = 0; i < kept.size(); ++i) { m += i ? ",\"" : "\""; m += kept[i]; m += '"'; }
    m += "],\"undo_after_retain\":{";
    for (size_t i = 0; i < undoAfter.size(); ++i) { m += i ? ",\"" : "\""; m += undoAfter[i]; m += '"'; }
    m += "}";
    if (onlyUndoKept)
        m += ",\"retain_refused_reason\":\"receipt_is_only_undo\",\"retain_note\":\"Cubase holds no undo for this change (not a project History entry); the receipt is kept as its only undo. Send :retain=force to retire it anyway.\"";
    if (retained.empty() && kept.empty()) m += ",\"retain_note\":\"the op created no receipt\"";
    appendReplyMembers(f, m.c_str());
}
static void standaloneRegister(FILE* f, const StandaloneTop& before) {
    if (!before.have || bridge_edit::fault().any || bridge_edit::txr().on) return;
    const auto& host = undoHost();
    bridge_undo_fold::Session s;
    host.open(s);
    struct Close { const bridge_undo_fold::Host& h; bridge_undo_fold::Session& s; ~Close() { if (!bridge_edit::fault().any) h.close(s); } } closer{host, s};
    if (!s.history || s.history != before.history || !s.bracketable) return;
    void* node = host.currentNode(s.history);
    void* e = node ? host.nodeEntry(node) : nullptr;
    if (!e || e == reinterpret_cast<void*>(1) || e == before.top || bridge_edit::fault().any) return;
    void* older = host.olderNode(node);
    void* below = older ? host.nodeEntry(older) : nullptr;
    if (below != before.top || bridge_edit::fault().any) {
        appendReplyMembers(f, ",\"fold_entry\":null,\"fold_entry_note\":\"more than one History entry or an unreadable stack: not registered for fold\"");
        return;
    }
    // R89 (build 52): with deferred pruning an UNPINNED row may be stale (its entry freed, the address reused by this new
    // entry). A pinned row holds a reference, so its address cannot be reused. On an unpinned hit prune at once (full walk
    // of the live stack) and look again: only a row that survives is a live bridge row.
    if (const OwnEntry* row = findOwnEntry(e)) {
        if (row->pinned) return;
        pruneOwnEntries(host, s.history);
        if (bridge_edit::fault().any || findOwnEntry(e)) return;               // already a bridge row (its own label token)
    }
    {   // L2 (build 46a)
        DWORD now = 0;
        if (!before.inputKnown || !standaloneLastInput(now) || now != before.lastInput) {
            appendReplyMembers(f, ",\"fold_entry\":null,\"fold_entry_note\":\"user input reached Windows while the op ran (or could not be read): the new History entry may be a hand edit, not registered for fold\",\"fold_input_check_note\":\"only keyboard and mouse input is seen (GetLastInputInfo); an entry made from a MIDI controller, remote device or MIDI learn is not detected\"");
            return;
        }
    }
    if (!host.foldable(e) || bridge_edit::fault().any) {
        appendReplyMembers(f, ",\"fold_entry\":null,\"fold_entry_note\":\"the new History entry is not a stock foldable entry\"");
        return;
    }
    if (!host.retain(e) || bridge_edit::fault().any) return;
    pruneOwnEntriesAmortized(host, s.history);
    noteOwnEntryPinned(e);
    char members[400];
    snprintf(members, sizeof members, ",\"fold_entry\":\"%llx\",\"fold_entry_registered\":true,\"fold_input_check_note\":\"no keyboard or mouse input was seen while the op ran; MIDI controller, remote device or MIDI-learn input is not visible to this check\"", (unsigned long long)(uintptr_t)e);
    appendReplyMembers(f, members);
}
static void foldHistoryEntries(FILE* f, unsigned long long, const char* arg) {
    auto refuse = [&](const char* e) { fputs("\"folded\":false,\"history_command_called\":false,", f); if (!bridge_edit::fault().any) emitFoldBlockingReceipts(f, false); controlError(f, e); };
    if (bridge_edit::txr().on) { refuse("fold_history_entries_refused_inside_transaction_send_it_alone"); return; }
    if (tainted()) { taintReply(f); return; }
    if (!arg || strncmp(arg, "entries=", 8)) { refuse("fold_history_entries_entries_hex_list_required"); return; }
    const char* list = arg + 8;
    const char* end = strchr(list, ':');
    Options opt;
    if (end) {
        if (strncmp(end, ":label=", 7) || strchr(end + 1, ':') || !labelText(end + 7, end + strlen(end), opt)) { refuse("fold_history_entries_only_label_hex_utf8_1_to_200_printable_chars"); return; }
    } else end = list + strlen(list);
    std::vector<void*> want;
    for (const char* p = list; p < end;) {
        const char* comma = static_cast<const char*>(memchr(p, ',', size_t(end - p)));
        const char* stop = comma ? comma : end;
        const std::string h(p, stop);
        if (h.empty() || h.size() > 16 || h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) { refuse("fold_history_entries_entry_ids_hex"); return; }
        void* e = reinterpret_cast<void*>(uintptr_t(std::stoull(h, nullptr, 16)));
        for (void* x : want) if (x == e) { refuse("fold_history_entries_duplicate_entry_id"); return; }
        if (!e) { refuse("fold_history_entries_entry_ids_hex"); return; }
        want.push_back(e);
        if (want.size() > size_t(bridge_ceiling::kRequestItems)) { refuse("fold_history_entries_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT); return; }   // build 45: was 4096
        if (!comma) break;
        p = comma + 1;
    }
    if (want.empty()) { refuse("fold_history_entries_entries_hex_list_required"); return; }
    wchar_t defaultLabel[64]{};
    swprintf_s(defaultLabel, L"MCP batch (%zu steps)", want.size());
    const std::string token = labelToken();                                  // R16 (build 43)
    const std::wstring labelStore = std::wstring(opt.label.empty() ? defaultLabel : opt.label.c_str()) + std::wstring(token.begin(), token.end());
    const wchar_t* label = labelStore.c_str();
    std::string labelUtf8 = opt.labelUtf8;
    if (labelUtf8.empty()) { char b[64]{}; sprintf_s(b, "MCP batch (%zu steps)", want.size()); labelUtf8 = b; }
    labelUtf8 += token;

    bridge_edit::fault() = bridge_edit::Fault{};
    const bridge_undo_fold::Host& host = undoHost();
    bridge_undo_fold::Session session;
    host.open(session);
    struct Close { const bridge_undo_fold::Host& h; bridge_undo_fold::Session& s; ~Close() { if (!bridge_edit::fault().any) h.close(s); } } closer{host, session};
    if (!session.history) { refuse(session.openError ? session.openError : "project_history_unavailable"); return; }
    if (!session.bracketable) { refuse(session.openError ? session.openError : "history_fold_profile_unavailable"); return; }
    pruneOwnEntries(host, session.history);                                   // R16: entries that left the stack are forgotten
    auto count = [&](size_t& n) {
        bridge_undo_fold::Session x; x.history = session.history; x.preTop = nullptr;
        std::vector<void*> all; const char* why = nullptr;
        const bool ok = bridge_undo_fold::locate(host, x, all, why);
        n = all.size();
        return ok;
    };
    size_t before = 0, after = 0;
    if (!count(before)) { refuse("undo_stack_not_readable"); return; }
    std::vector<void*> top;                                                   // newest first
    void* node = host.currentNode(session.history);
    for (size_t k = 0; k < want.size() && node; ++k) {
        void* e = host.nodeEntry(node);
        if (!e || e == reinterpret_cast<void*>(1)) break;
        top.push_back(e);
        node = host.olderNode(node);
    }
    if (bridge_edit::fault().any) { refuse("host_fault_state_unknown"); return; }
    if (top.size() != want.size()) { refuse("fewer_entries_on_the_undo_stack_than_listed"); return; }
    void* below = node ? host.nodeEntry(node) : nullptr;
    if (below == reinterpret_cast<void*>(1)) { refuse("undo_stack_not_readable"); return; }
    for (size_t k = 0; k < top.size(); ++k) {
        bool listed = false; for (void* x : want) listed = listed || x == top[k];
        const OwnEntry* own = findOwnEntry(top[k]);
        if (!listed || !own || !(own->pinned || host.labelled(top[k], own->label.c_str()))) {
            fprintf(f, "\"folded\":false,\"history_command_called\":false,\"blocking_position_from_top\":%zu,\"blocking_entry\":\"%llx\","
                       "\"blocking_entry_listed\":%s,\"blocking_entry_is_ours\":%s,", k + 1, (unsigned long long)(uintptr_t)top[k],
                    listed ? "true" : "false", own ? "true" : "false");
            controlError(f, "top_entry_is_not_one_of_this_bridges_listed_transaction_entries_never_folds_user_entries");
            return;
        }
    }
    if (top.size() == 1) {
        fprintf(f, "\"ok\":true,\"folded\":false,\"history_command_called\":false,\"entries_before\":%zu,\"entries_after\":%zu,\"resulting_entry\":\"%llx\",\"note\":\"one entry: nothing to fold\"}",
                before, before, (unsigned long long)(uintptr_t)top[0]);
        return;
    }
    bridge_undo_fold::Session range = session;                               // fold exactly the N entries above `below`
    range.preTop = below;
    const bridge_undo_fold::Outcome o = bridge_undo_fold::finish(host, range, true, label);
    void* keep = top.back();
    const bool faulted = bridge_edit::fault().any;
    if (!faulted && o.folded) {
        auto& v = ownEntries();
        for (size_t i = v.size(); i-- > 0;) for (size_t k = 0; k + 1 < top.size(); ++k) if (v[i].entry == top[k]) { releaseOwnRow(v[i]); v.erase(v.begin() + long(i)); break; }
        if (o.verified) noteOwnEntry(keep, label);
    }
    const bool counted = !faulted && count(after);
    fprintf(f, "\"ok\":%s,\"folded\":%s,\"history_command_called\":%s,\"verified\":%s,\"entries_listed\":%zu,\"entries_before\":%zu,\"entries_after\":",
            o.verified && !faulted ? "true" : "false", o.folded ? "true" : "false", o.folded ? "true" : "false", o.verified ? "true" : "false", top.size(), before);
    if (counted) fprintf(f, "%zu", after); else fputs("null", f);
    fputs(",\"resulting_entry\":", f);
    if (o.verified && !faulted) fprintf(f, "\"%llx\"", (unsigned long long)(uintptr_t)keep); else fputs("null", f);
    fputs(",\"label\":", f);
    jsonString(f, labelUtf8.c_str());
    fprintf(f, ",\"removed_entries\":%zu,\"emptied_entries_left\":%zu,\"undo_route\":\"one_Cubase_Undo_reverts_the_whole_batch\",", o.removed, o.emptyLeft);
    if (!faulted) emitFoldBlockingReceipts(f, false);
    fputs("\"error\":", f);
    jsonString(f, faulted ? "host_fault_state_unknown" : o.error);
    fputc('}', f);
}

}  // namespace bridge_transaction
