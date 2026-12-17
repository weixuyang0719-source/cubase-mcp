#pragma once
#include "p0_insert_preset_core.hpp"
#include "plugin-target-guard.hpp"
#include <cstdio>
#include <string>
#include <string_view>

namespace p0_background_plugin_load {

// Clear (deploy 25): the selector's own "No Effect" / "No VST Instrument" choice = SetFx with an empty
// CID and skipDiscardQuestion, on a slot the caller names together with the class it expects to remove.
// Editor (deploy 27): the slot's own "edit" member (APluginSlot +0x3e8, field tag 0x1005, name "edit") is the
// state behind the "e" button; open = 1, close = 0, written through the same edit bracket + normalized setter
// the live-proven power ("on", +0x348) write uses.
enum class Action { Load, Retain, Undo, Clear, EditorOpen, EditorClose };
enum class Placement { AsIs, Offscreen };
enum class TargetKind { Insert, Instrument };

struct Request {
    p0_insert_slots::Request scope;
    Action action = Action::Load;
    TargetKind kind = TargetKind::Insert;
    unsigned long long trackRef = 0;
    Placement placement = Placement::AsIs;
    bool requireEmpty = false;
    // D151 (plugin_target_identity_v1): Clear only, optional. Standard FUnknown identity of the device the caller
    // means to remove (the node token of its plugin_id). 0 = not given: the slot's current plug-in of class `cid`.
    unsigned long long expectedInstance = 0;
};

inline bool parse(std::string_view text, Request& request) {
    using p0_insert_preset::consume;
    using p0_insert_preset::hexField;
    using p0_insert_preset::number;
    if (text.empty() || text.size() >= 340 || text.back() == ':') return false;
    const auto delim = text.find(':');
    if (delim == text.npos) return false;
    const auto operation = text.substr(0, delim);
    text.remove_prefix(delim + 1);
    if (operation == "insert_plugin" || operation == "insert_plugin_suppress_editor_window") {
        request.kind = TargetKind::Insert;
    } else if (operation == "load_instrument" || operation == "load_instrument_suppress_editor_window") {
        request.kind = TargetKind::Instrument;
    } else if (operation == "retain_scoped_plugin_load" || operation == "undo_scoped_plugin_load") {
        request.action = operation == "retain_scoped_plugin_load" ? Action::Retain : Action::Undo;
    } else if (operation == "clear_scoped_plugin_slot") {
        request.action = Action::Clear;
    } else if (operation == "open_plugin_editor" || operation == "close_plugin_editor") {
        request.action = operation == "open_plugin_editor" ? Action::EditorOpen : Action::EditorClose;
    } else return false;

    auto& scope = request.scope;
    std::string_view field;
    if (!consume(text, "expected_pid=", field) || !number(field, 10, scope.pid) || !scope.pid ||
        !consume(text, "expected_root=", field) || !number(field, 16, scope.root) || !scope.root ||
        !consume(text, "track_id=", field)) return false;
    const auto dash = field.find('-');
    if (dash == field.npos || !number(field.substr(0, dash), 16, scope.epoch) || !scope.epoch ||
        !number(field.substr(dash + 1), 10, scope.serial) || !scope.serial) return false;

    if (request.action != Action::Load) {
        if (!consume(text, "section=", field)) return false;
        if (field == "Inserts") request.kind = TargetKind::Insert;
        else if (field == "Synth") request.kind = TargetKind::Instrument;
        else return false;
    }
    if (request.kind == TargetKind::Insert) {
        unsigned index = 0;
        if (!consume(text, "slot=", field) || !number(field, 10, index) || index > 15) return false;
        scope.index = int(index);
    } else if (!consume(text, "track_ref=", field) || !number(field, 16, request.trackRef) || !request.trackRef) return false;

    if (request.action == Action::Retain || request.action == Action::Undo)
        return consume(text, "receipt=", field) && number(field, 10, scope.receipt) && scope.receipt && text.empty();
    if (!consume(text, "cid=", field) || !hexField(field, 32, 32)) return false;
    memcpy(scope.cid, field.data(), field.size());
    // Clear: the caller must acknowledge that the removed plug-in's settings are discarded (the host's own
    // "discard changes?" question is skipped, exactly as the selector does when the answer is known).
    // D151: `discard_state=1[:expected_instance=<hex>]`. The class id says WHICH KIND is removed; a same-class
    // instance loaded since the caller looked has the same class id. A caller that addressed one instance (a
    // plugin_id) names its node here and the clear is refused before SetFx when the slot holds another device.
    // Removal by channel/slot ("whatever is there now") simply omits the field. Old form unchanged.
    if (request.action == Action::Clear) {
        if (text == "discard_state=1") return true;
        static constexpr std::string_view guarded = "discard_state=1:expected_instance=";
        if (text.size() <= guarded.size() || text.substr(0, guarded.size()) != guarded) return false;
        const auto token = text.substr(guarded.size());
        return plugin_target_guard::hexToken(token.data(), token.data() + token.size(), request.expectedInstance);
    }
    if (request.action == Action::EditorOpen) {
        if (text == "placement=asis") { request.placement = Placement::AsIs; return true; }
        if (text == "placement=offscreen") { request.placement = Placement::Offscreen; return true; }
        return false;
    }
    if (request.action == Action::EditorClose)
        return consume(text, "editor_receipt=", field) && number(field, 10, scope.receipt) && scope.receipt && text.empty();
    if(operation=="insert_plugin_suppress_editor_window" && text=="suppress_editor_window=1:require_empty=1"){
        request.requireEmpty=true;
        return true;
    }
    return text == "suppress_editor_window=1";
}

// Build 55 (Round 22 item 4a): the load ops take an optional LAST field `:with_parameters=all|<1..256>`; after a
// verified load the reply carries "parameters" = the inspect_plugin_parameter_values table (ids=all, display text) of
// the instance just loaded, read through the same gates in the same exchange. Stripped before parse(); 0 = absent.
// false = malformed or not a load op.
inline bool takeWithParameters(std::string& operation, int& limit) {
    limit = 0;
    static const char key[] = ":with_parameters=";
    const size_t at = operation.rfind(key);
    if (at == std::string::npos) return true;
    if (operation.compare(0, 37, "insert_plugin_suppress_editor_window:") && operation.compare(0, 39, "load_instrument_suppress_editor_window:")) return false;
    const std::string v = operation.substr(at + sizeof(key) - 1);
    if (v == "all") limit = 256;
    else {
        if (v.empty() || v.size() > 3 || v.find_first_not_of("0123456789") != std::string::npos || v[0] == '0') return false;
        limit = std::stoi(v);
        if (limit < 1 || limit > 256) return false;
    }
    operation.resize(at);
    return true;
}
inline std::string parameterWire(const Request& request, int limit) {
    char head[160]{};
    snprintf(head, sizeof(head), "%llx-%u:section=%s:slot=%d:child=0:ids=all:offset=0:limit=%d",
             (unsigned long long)request.scope.epoch, (unsigned)request.scope.serial,
             request.kind == TargetKind::Insert ? "Inserts" : "Instrument", request.kind == TargetKind::Insert ? request.scope.index : 0, limit);
    return head;
}

inline bool sameScope(const Request& a, const Request& b) {
    return a.kind == b.kind && a.trackRef == b.trackRef && p0_insert_slots::sameScope(a.scope, b.scope);
}

} // namespace p0_background_plugin_load
