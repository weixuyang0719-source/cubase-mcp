#pragma once
// RE-P0-02 headless Render in Place (Ticket 4): wire grammar and result contract.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <string_view>
#include "p0_project_lifecycle_wire.hpp"
#include "p0_mixdown_headless_wire.hpp"

namespace p0_rip_headless_wire {
using p0_project_lifecycle_wire::hexDecode;
using p0_project_lifecycle_wire::parsePid;
using p0_project_lifecycle_wire::parseRoot;

enum class Action { Start, Retain, Undo, Reconcile };

struct StartObservation {
    bool submitted = false;
    bool ownedHistoryEntry = false;
    bool trackTreeRead = false;
    bool productTracks = false;
    bool productTracksAudio = false;
    bool sourceTrackPresent = false;
    bool floatWaveFiles = false;
};

// Only a complete render owns a receipt that can block a subsequent start.
inline const char* startError(const StartObservation& observed) {
    if (!observed.submitted) return "stock_render_service_returned_false";
    if (!observed.ownedHistoryEntry) return "no_new_owned_history_entry";
    if (!observed.trackTreeRead) return "project_track_tree_unreadable_after_render";
    if (!observed.productTracks) return "no_product_track_observed";
    if (!observed.productTracksAudio) return "product_track_not_MAudioTrackEvent";
    if (!observed.sourceTrackPresent) return "source_track_missing_after_render";
    if (!observed.floatWaveFiles) return "no_32bit_float_product_file_in_output_dir";
    return nullptr;
}

struct Request {
    Action action = Action::Start;
    uint32_t pid = 0;
    uintptr_t root = 0;
    uintptr_t sourceTrack = 0;
    int renderType = -1;
    bool muteSourceEvents = false;
    std::string outputDirUtf8;
    unsigned long long receipt = 0;
};

inline bool parseFlag(std::string_view v, bool& out) {
    if (v == "0") { out = false; return true; }
    if (v == "1") { out = true; return true; }
    return false;
}

// start_render_in_place:expected_pid=<dec>:expected_root=<hex>:source_track_ref=<hex>
//   :render_type=dry|channel_settings|complete_signal_path|complete_signal_path_master_fx
//   :events=separate:sample_format=32f:mute_source_events=0|1:output_dir_hex=<utf8 hex>:range=full_source
// retain_|undo_|reconcile_render_in_place:expected_pid=<dec>:expected_root=<hex>:receipt=<dec>
inline const char* parse(Action action, const char* arg, Request& out) {
    out = Request{};
    out.action = action;
    if (!arg || !*arg || strlen(arg) > 4 * 32767) return "invalid_render_in_place_wire";
    unsigned seen = 0;
    std::string_view rest(arg);
    while (!rest.empty()) {
        const size_t end = rest.find(':');
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (end != std::string_view::npos && rest.empty()) return "invalid_render_in_place_wire";
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == item.size()) return "invalid_render_in_place_wire";
        const std::string_view key = item.substr(0, eq), v = item.substr(eq + 1);
        const bool start = action == Action::Start;
        unsigned bit = 0;
        if (key == "expected_pid") { bit = 1; if (!parsePid(v, out.pid)) return "invalid_expected_pid"; }
        else if (key == "expected_root") { bit = 2; if (!parseRoot(v, out.root)) return "invalid_expected_root"; }
        else if (start && key == "source_track_ref") { bit = 4; if (!parseRoot(v, out.sourceTrack)) return "invalid_source_track_ref"; }
        else if (start && key == "render_type") {
            bit = 8;
            if (v == "dry") out.renderType = 0;
            else if (v == "channel_settings") out.renderType = 1;
            else if (v == "complete_signal_path") out.renderType = 2;
            else if (v == "complete_signal_path_master_fx") out.renderType = 3;
            else return "invalid_render_type";
        } else if (start && key == "events") {
            bit = 16;
            if (v != "separate") return "only_separate_events_supported_by_stock_service";
        } else if (start && key == "sample_format") {
            bit = 32;
            if (v != "32f") return "only_32f_render_format_supported";
        } else if (start && key == "mute_source_events") { bit = 64; if (!parseFlag(v, out.muteSourceEvents)) return "invalid_mute_source_events"; }
        else if (start && key == "output_dir_hex") { bit = 128; if (!hexDecode(v, out.outputDirUtf8)) return "invalid_output_dir_hex"; }
        else if (start && key == "range") {
            bit = 256;
            // start/end < 0 disables clamping (pinned 0x2035489); other units are not verified.
            if (v != "full_source") return "only_full_source_range_supported";
        } else if (!start && key == "receipt") {
            bit = 4;
            unsigned long long n = 0;
            if (!p0_mixdown_headless_wire::parseUnsigned(v, 0xffffffffffffull, n) || !n) return "invalid_receipt";
            out.receipt = n;
        } else return "unknown_render_in_place_key";
        if (seen & bit) return "duplicate_render_in_place_key";
        seen |= bit;
    }
    const unsigned required = action == Action::Start ? 511u : 7u;
    if ((seen & required) != required) return "missing_render_in_place_key";
    return nullptr;
}

}  // namespace p0_rip_headless_wire
