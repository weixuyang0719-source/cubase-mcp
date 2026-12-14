#pragma once
#include "instrument-preset-state-core.hpp"
#include "p0_insert_slots_core.hpp"
#include <charconv>
#include <string_view>

namespace p0_insert_preset {

enum class Action { Inspect, Capture, ApplyDirty, Restore, Settle, Retain, Undo };
enum class Section { Inserts, Strips };
enum class ControllerState { Serialized, ComponentOnly, UnsupportedOrUnstable };

inline ControllerState controllerState(uint32_t result, bool clean, size_t bytes, int64_t position) {
    if (result == 0 && clean) return ControllerState::Serialized;
    if (result == 0x80004001u && clean && !bytes && !position) return ControllerState::ComponentOnly;
    return ControllerState::UnsupportedOrUnstable;
}

struct Request {
    p0_insert_slots::Request scope;
    Action action = Action::Inspect;
    Section section = Section::Inserts;
    std::string pathHex, sha, archiveHex;
    bool keep = false;
};

inline bool consume(std::string_view& text, std::string_view key, std::string_view& value) {
    if (text.size() <= key.size() || text.substr(0, key.size()) != key) return false;
    const size_t term = text.find(':', key.size());
    value = text.substr(key.size(), term == text.npos ? term : term - key.size());
    text = term == text.npos ? std::string_view{} : text.substr(term + 1);
    return !value.empty();
}

template<class UInt> bool number(std::string_view text, int base, UInt& result) {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) return false;
    if (base == 16 && text.find_first_not_of("0123456789abcdef") != text.npos) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result, base);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

inline bool hexField(std::string_view field, size_t minimum, size_t maximum) {
    return field.size() >= minimum && field.size() <= maximum && field.size() % 2 == 0 &&
           field.find_first_not_of("0123456789abcdefABCDEF") == field.npos;
}

inline bool parse(std::string_view wire, Request& request) {
    if (wire.empty() || wire.size() >= 4096 || wire.back() == ':') return false;
    std::string_view field;
    constexpr std::string_view operation = "insert_plugin_preset_state:";
    constexpr std::string_view retain = "retain_insert_plugin_preset_state:";
    constexpr std::string_view undo = "undo_insert_plugin_preset_state:";
    if (wire.substr(0, operation.size()) == operation) {
        wire.remove_prefix(operation.size());
        if (!consume(wire, "action=", field)) return false;
        if (field == "inspect") request.action = Action::Inspect;
        else if (field == "capture") request.action = Action::Capture;
        else if (field == "apply_dirty") request.action = Action::ApplyDirty;
        else if (field == "restore") request.action = Action::Restore;
        else if (field == "settle") request.action = Action::Settle;
        else return false;
    } else if (wire.substr(0, retain.size()) == retain) {
        wire.remove_prefix(retain.size());
        request.action = Action::Retain;
    } else if (wire.substr(0, undo.size()) == undo) {
        wire.remove_prefix(undo.size());
        request.action = Action::Undo;
    } else return false;

    auto& scope = request.scope;
    if (!consume(wire, "expected_pid=", field) || !number(field, 10, scope.pid) || !scope.pid ||
        !consume(wire, "expected_root=", field) || !number(field, 16, scope.root) || !scope.root ||
        !consume(wire, "track_id=", field)) return false;
    const auto dash = field.find('-');
    if (dash == field.npos || !number(field.substr(0, dash), 16, scope.epoch) || !scope.epoch ||
        !number(field.substr(dash + 1), 10, scope.serial) || !scope.serial ||
        !consume(wire, "section=", field)) return false;
    if (field == "Inserts") request.section = Section::Inserts;
    else if (field == "Strips") request.section = Section::Strips;
    else return false;
    unsigned index = 0;
    if (!consume(wire, "slot=", field) || !number(field, 10, index) ||
        index > (request.section == Section::Inserts ? 15u : 5u)) return false;
    scope.index = int(index);

    if (request.action == Action::Capture) {
        if (!consume(wire, "expected_cid=", field) || !hexField(field, 32, 32)) return false;
        memcpy(scope.cid, field.data(), field.size());
        if (!consume(wire, "expected_instance=", field) || !number(field, 16, scope.instance) || !scope.instance ||
            !consume(wire, "archive_hex=", field) || !hexField(field, 6, 3400)) return false;
        request.archiveHex.assign(field);
    } else if (request.action != Action::Inspect) {
        if (!consume(wire, "receipt=", field) || !number(field, 10, scope.receipt) || !scope.receipt) return false;
        if (request.action == Action::ApplyDirty) {
            if (!consume(wire, "path_hex=", field) || !hexField(field, 6, 3400)) return false;
            request.pathHex.assign(field);
            if (!consume(wire, "file_sha256=", field) || !instrument_preset_state::validHash(std::string(field))) return false;
            request.sha.assign(field);
        } else if (request.action == Action::Settle) {
            if (!consume(wire, "keep=", field) || (field != "0" && field != "1")) return false;
            request.keep = field == "1";
        }
    }
    return wire.empty();
}

inline bool sameScope(const Request& a, const Request& b) {
    return a.section == b.section && p0_insert_slots::sameScope(a.scope, b.scope);
}

template<class Ops, class Journal>
instrument_preset_state::Outcome apply(Ops& ops, instrument_preset_state::Receipt& receipt,
                                        const instrument_preset_state::Preset& preset, bool componentOnly, Journal& journal) {
    if (componentOnly && preset.hasCont) {
        instrument_preset_state::Outcome out;
        out.error = "controller_Cont_chunk_has_no_restorable_original_on_this_plugin";
        return out;
    }
    return instrument_preset_state::apply(ops, receipt, preset, journal, true);
}

template<class Ops, class Journal>
instrument_preset_state::Outcome restore(Ops& ops, instrument_preset_state::Receipt& receipt,
                                          bool componentOnly, Journal& journal) {
    using namespace instrument_preset_state;
    if (!componentOnly) return instrument_preset_state::restore(ops, receipt, journal);
    if (!receipt.everSetter || receipt.restoreAttempts || !receipt.expectedKnown ||
        (receipt.phase != Receipt::Applied && receipt.phase != Receipt::ApplyPartialKnown)) {
        Outcome out;
        out.error = "exact_known_owned_effect_single_restore_required_no_replay";
        return out;
    }
    return submit(ops, receipt, receipt.original.state.comp, nullptr, true, journal, true);
}

} // namespace p0_insert_preset
