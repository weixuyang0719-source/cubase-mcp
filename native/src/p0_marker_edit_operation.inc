#include "bridge-edit-ambient.hpp"
#include "p0_marker_edit_profile.hpp"
#include <charconv>
#include <optional>
#include <algorithm>

// build 43 (d): defined in project-native-coordinate-query.inc (same pins as inspect_project_native_coordinates)
static bool projectNativeToSeconds(unsigned long long root, double native, double& seconds, const char** why);
// build 45 (item 3): bar.beat[.tick] -> project-native coordinate through the project's own time-signature events
// (also defined in project-native-coordinate-query.inc); the result then goes through projectNativeToSeconds.
static bool projectBarsBeatsToNative(unsigned long long root, long long bar, long long beat, long long tick, double& native, const char** why);

namespace p0_marker_edit {
using p0_marker_inspect::Marker;
using p0_marker_inspect::Track;
using namespace p0_track_rename;
using Frame = std::vector<Track>;
using Time = Result(*)(void*, void*, double, void*);
using Rename = Result(*)(void*, void*, const wchar_t*, void*);
using Membership = Result(*)(void*, void*, void*);

enum class Action { Create, Edit, Delete };
enum class Control { Keep, Undo, Acknowledge };

struct Request {
    Identity identity;
    uintptr_t track = 0;
    uintptr_t event = 0;
    std::optional<double> start, end;
    std::optional<double> startNative, endNative;   // build 43 (d): musical position (project-native coordinate)
    struct BarsBeats { long long bar = 0, beat = 0, tick = 0; };
    std::optional<BarsBeats> startBars, endBars;      // build 45: bar.beat[.tick], 1-based bar and beat, tick in 1/480 quarter
    std::optional<std::wstring> description;
    bool cycle = false;
};

template<class T> static bool numeric(std::string_view value, T& out) {
    const auto p = std::from_chars(value.data(), value.data()+value.size(), out);
    return p.ec == std::errc{} && p.ptr == value.data()+value.size();
}
static bool objectRef(std::string_view value, uintptr_t& ref) {
    const auto p = std::from_chars(value.data(), value.data()+value.size(), ref, 16);
    return ref && p.ec == std::errc{} && p.ptr == value.data()+value.size();
}
static bool description(std::string_view value, std::wstring& out) {
    if (value == "-") { out.clear(); return true; }
    if (value.empty() || value.size()%2) return false;
    std::string utf8;
    utf8.reserve(value.size()/2);
    for (size_t i = 0; i < value.size(); i += 2) {
        unsigned character = 0;
        const char* start = value.data()+i;
        const auto p = std::from_chars(start, start+2, character, 16);
        if (!character || p.ec != std::errc{} || p.ptr != start+2) return false;
        utf8.push_back((char)character);
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), int(utf8.size()), nullptr, 0);
    if (!count) return false;
    out.resize(count);
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), int(utf8.size()), out.data(), count) == count;
}

static bool parse(const char* wire, Request& request, Action action) {
    if (!parseScope(wire, request.identity)) return false;
    std::string_view input(wire);
    bool type = false;
    while (!input.empty()) {
        const auto split = input.find(':');
        const auto section = input.substr(0, split);
        if (split != input.npos && split+1 == input.size()) return false;
        input = split == input.npos ? std::string_view{} : input.substr(split+1);
        const auto eq = section.find('=');
        if (eq == section.npos) return false;
        const auto key = section.substr(0, eq), value = section.substr(eq+1);
        if (key == "track_ref" && !request.track) {
            if (!objectRef(value, request.track)) return false;
        } else if (key == "event_ref" && !request.event && action != Action::Create) {
            if (!objectRef(value, request.event)) return false;
        } else if (key == "type" && !type && action == Action::Create) {
            if (value != "position" && value != "cycle") return false;
            request.cycle = value == "cycle";
            type = true;
        } else if ((key == "start_seconds" || key == "end_seconds") && action != Action::Delete) {
            auto& out = key == "start_seconds" ? request.start : request.end;
            double seconds = 0;
            if (out || !numeric(value, seconds) || !std::isfinite(seconds)) return false;
            out = seconds;
        } else if ((key == "start_project_native" || key == "end_project_native") && action != Action::Delete) {
            // build 43 (d): a musical position in the project tempo map's native coordinate (the unit of
            // inspect_project_native_coordinates), converted by the bridge -- no separate coordinates read needed
            auto& out = key == "start_project_native" ? request.startNative : request.endNative;
            double native = 0;
            if (out || !numeric(value, native) || !std::isfinite(native)) return false;
            out = native;
        } else if ((key == "start_bars_beats" || key == "end_bars_beats") && action != Action::Delete) {
            auto& out = key == "start_bars_beats" ? request.startBars : request.endBars;
            if (out || std::count(value.begin(), value.end(), '.') > 2) return false;
            Request::BarsBeats v;
            long long* fields[3] = {&v.bar, &v.beat, &v.tick};
            size_t at = 0; int n = 0;
            while (n < 3) {
                const auto dot = value.find('.', at);
                const auto part = value.substr(at, dot == value.npos ? value.npos : dot - at);
                if (part.empty() || part.size() > 9) return false;
                for (char c : part) if (c < '0' || c > '9') return false;
                const auto parsed = std::from_chars(part.data(), part.data() + part.size(), *fields[n]);
                if (parsed.ec != std::errc() || parsed.ptr != part.data() + part.size()) return false;
                ++n;
                if (dot == value.npos) break;
                at = dot + 1;
                if (at >= value.size()) return false;
            }
            if (n < 2 || (n == 3 && value.find('.', at) != value.npos) || v.bar < 1 || v.beat < 1) return false;
            out = v;
        } else if (key == "description_utf8_hex" && action != Action::Delete && !request.description) {
            if (!description(value, request.description.emplace())) return false;
        } else return false;
    }
    if (!request.track) return false;
    if ((int(request.start.has_value()) + int(request.startNative.has_value()) + int(request.startBars.has_value())) > 1 ||
        (int(request.end.has_value()) + int(request.endNative.has_value()) + int(request.endBars.has_value())) > 1) return false;   // one unit per endpoint
    const bool hasStart = request.start || request.startNative || request.startBars, hasEnd = request.end || request.endNative || request.endBars;
    if (action == Action::Create) return type && hasStart && (request.cycle == hasEnd);
    return request.event && (action == Action::Delete || hasStart || hasEnd || request.description);
}

struct Bound {
    Ref track, context, event;
};

static bool bind(BridgeUnknown* project, const unsigned char* image, const Request& r, Bound& bound) {
    const auto tree = project_track_tree::captureTracksIteratively(project, false);
    auto target = resolve(project, tree, r.track, image);
    if (!target.event || !target.parent || !vtableMatches(target.event.get(), image+0x60a2bb0) ||
        !slotMatches(target.event.get(), 28, image+0x31a9890)) return false;
    Ref primary(normalLeftPrimary(target.event.get(), image));
    if (!primary || !vtableMatches(primary.get(), image+0x60a26f0)) return false;
    bound.context.reset(slot<Context>(target.parent.get(), 3)(target.parent.get(), primary.get()));
    if (!parentContext(bound.context.get(), (uintptr_t)primary.get(), image)) return false;
    bound.track = std::move(target.event);
    if (!r.event) return true;
    auto* node = find(tree, r.event);
    if (!node || node->parent != r.track || node->path.empty()) return false;
    bound.event = child(bound.track.get(), node->path.back());
    return (uintptr_t)bound.event.get() == r.event;
}

static bool closeSeconds(double a, double b) {
    return std::abs(a-b) <= 1e-9*(std::max)(1.0, std::abs(b));
}

static Track* findTrack(Frame& frame, uintptr_t ref) {
    for (auto& track : frame) if (track.ref == ref) return &track;
    return nullptr;
}

static void normalize(Frame& frame) {
    for (auto& track : frame) {
        std::sort(track.markers.begin(), track.markers.end(),
                  [](const Marker& a, const Marker& b){return a.ref < b.ref;});
    }
}

static bool changeVerified(Frame wanted, Frame actual, uintptr_t track, const Marker& marker, Action action) {
    if (action != Action::Delete) {
        auto match = findTrack(actual, track);
        if (!match) return false;
        const auto i = std::find_if(match->markers.begin(), match->markers.end(),
                                   [&](const Marker& row){return row.ref == marker.ref;});
        if (i == match->markers.end() || !closeSeconds(i->start, marker.start) || !closeSeconds(i->end, marker.end))
            return false;
        i->start = marker.start;
        i->end = marker.end;
    }
    normalize(wanted);
    normalize(actual);
    return actual == wanted;
}

using Allocate = void*(*)(size_t);
using Construct = BridgeUnknown*(*)(void*);
static bool stage(Action action, const Marker& desired, const Marker& prior, Bound& bound, BridgeUnknown* edit,
                  const unsigned char* image, uintptr_t& resultRef) {
    auto* owner = bound.context.get();
    if (action == Action::Delete) {
        return slot<Membership>(edit, 6)(edit, owner, bound.event.get()) == OK;
    }
    Ref detached;
    if (action == Action::Create) {
        auto* memory = ((Allocate)(image+0x4ccb324))(desired.cycle ? 0x88 : 0x80);
        if (!memory) return false;
        detached.reset(((Construct)(image+(desired.cycle ? 0x26f7f60 : 0x26f6d40)))(memory));
        if (!detached || !vtableMatches(detached.get(), image+(desired.cycle ? 0x60a0e88 : 0x60a09a8)) ||
            !slotMatches(detached.get(), 0x3a8/8, image+0x26f8a50)) return false;
        using SetNumber = void(*)(void*, int);
        slot<SetNumber>(detached.get(), 0x3a8/8)(detached.get(), desired.number);
        bound.event = query(detached.get(), genericEventID);
        if (!bound.event || !vtableMatches(bound.event.get(), image+(desired.cycle ? 0x60a1238 : 0x60a0d58))) return false;
    }
    auto* event = bound.event.get();
    if (!slotMatches(event, 11, image+0x31a8710) || !slotMatches(event, 21, image+0x31a8e30) ||
        (desired.cycle && !slotMatches(event, 23, image+0x31a90d0))) return false;
    auto* stageEdit = action == Action::Create ? nullptr : edit;
    if ((action == Action::Create || prior.start != desired.start) &&
        slot<Time>(event, 21)(event, owner, desired.start, stageEdit) != OK) return false;
    const double length = desired.end-desired.start;
    if (desired.cycle && (action == Action::Create || prior.end-prior.start != length) &&
        slot<Time>(event, 23)(event, owner, length, stageEdit) != OK) return false;
    if ((action == Action::Create && !desired.description.empty()) || prior.description != desired.description) {
        if (slot<Rename>(event, 11)(event, owner, desired.description.c_str(), stageEdit) != OK) return false;
    }
    if (action == Action::Create) {
        Marker check;
        if (!p0_marker_inspect::readMarker(event, owner, image, check) || check.number != desired.number ||
            check.description != desired.description || !closeSeconds(check.start, desired.start) ||
            !closeSeconds(check.end, desired.end)) return false;
        if (slot<Membership>(edit, 5)(edit, owner, event) != OK) return false;
        detached.release();  // The aggregate owns the original event reference after Add.
    }
    resultRef = (uintptr_t)event;
    return true;
}

struct Receipt {
    Identity identity;
    unsigned long long request = 0;
    Ref project, entry, prior;
    void* history = nullptr;
    wchar_t label[96]{};
    Frame before, after;
    bool verified = false, read = false, undoAttempted = false;
};
static Receipt markerReceipt;

static void cleanup() { markerReceipt = {}; }
// Build 41 (live d38 A): the marker receipt is now in the pending inventory (status counts it), retirable by a
// transaction, cleared on bridge stop and released when its project is closed.
static unsigned long long pendingSerial() { return markerReceipt.request; }

static void finish(FILE* f, const char* wire, Control action) {
    Identity identity;
    unsigned long long request = 0;
    if (!p0_track_rename::parseControl(wire, identity, request,
          action == Control::Acknowledge ? p0_track_rename::Control::Acknowledge : p0_track_rename::Control::Retain)) {
        refuse(f,"explicit_marker_receipt_scope_required"); return;
    }
    auto& held = markerReceipt;
    if (identity.pid != GetCurrentProcessId() || GetCurrentThreadId()!=bridgeThread ||
        held.request != request || held.identity.root != identity.root || held.identity.pid != identity.pid ||
        !held.project || !tnSame(held.project.get())) {
        refuse(f,"matching_marker_receipt_and_active_project_required"); return;
    }
    if (action == Control::Keep) {
        if (!held.verified || held.undoAttempted) { refuse(f, "verified_marker_edit_required_for_retain"); return; }
        cleanup();
        fputs("\"ok\":true,\"receipt_released\":true,\"native_undo_called\":false}",f);
        return;
    }
    if (action == Control::Acknowledge) {
        if (held.verified && !held.undoAttempted) { refuse(f,"verified_marker_edit_use_retain"); return; }
        cleanup();
        fputs("\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,\"native_undo_called\":false}",f);
        return;
    }
    auto* image = (const unsigned char*)GetModuleHandleW(nullptr);
    Frame fresh;
    if (!held.entry || !held.read || held.undoAttempted || !ownedHistoryLabel(held.entry.get(),held.label) ||
        !exactHistory(held.project.get(),held.history,held.entry.get()) ||
        !p0_marker_inspect::capture(held.project.get(),image,fresh) || fresh != held.after) {
        refuse(f,"marker_edit_no_longer_owns_current_native_history"); return;
    }
    held.undoAttempted = true;
    const bool nativeResult = bridge_edit::step<Flag>(held.history,5);
    fresh.clear();
    const bool restored = nativeResult && exactHistory(held.project.get(),held.history,held.prior.get(),held.entry.get(),true) &&
        p0_marker_inspect::capture(held.project.get(),image,fresh) && fresh==held.before;
    if (restored) cleanup();
    fputs(restored ? "\"ok\":true,\"receipt_released\":true,\"native_undo_called\":true,\"restored_before\":true}" :
        "\"ok\":false,\"receipt_released\":false,\"native_undo_called\":true,\"restored_before\":false}",f);
}

static void run(FILE* f, unsigned long long requestId, const char* wire, Action action) {
    Request r;
    if (!requestId || !parse(wire,r,action) || r.identity.pid!=GetCurrentProcessId() || GetCurrentThreadId()!=bridgeThread) {
        refuse(f,"explicit_current_project_marker_and_fields_required");return;
    }
    for (auto* bars : {&r.startBars, &r.endBars}) {                           // build 45: bars/beats -> project native first
        if (!*bars) continue;
        double native = 0;
        const char* why = nullptr;
        if (!::projectBarsBeatsToNative(r.identity.root, (*bars)->bar, (*bars)->beat, (*bars)->tick, native, &why)) {refuse(f, why ? why : "bars_beats_conversion_failed");return;}
        (bars == &r.startBars ? r.startNative : r.endNative) = native;
    }
    for (auto* endpoint : {&r.startNative, &r.endNative}) {                  // build 43 (d): musical -> seconds first
        if (!*endpoint) continue;
        double seconds = 0;
        const char* why = nullptr;
        if (!::projectNativeToSeconds(r.identity.root, **endpoint, seconds, &why)) {refuse(f, why ? why : "project_native_conversion_failed");return;}
        (endpoint == &r.startNative ? r.start : r.end) = seconds;
    }
    const auto* image = (const unsigned char*)GetModuleHandleW(nullptr);
    Ref project(currentProjectOwned());
    if (markerReceipt.request || !liveBroker || (uintptr_t)project.get()!=r.identity.root ||
        !p0_marker_inspect::exactBuild(image) || !exactWriteBuild(image)) {
        refuse(f,"qualified_active_project_and_no_unresolved_marker_receipt_required");return;
    }
    const char* error=nullptr;
    void* history=checkedProjectHistory(project.get(),&error);
    if (!history || !partLengthHistoryTransitionBinary(history)) {refuse(f,"native_marker_history_required");return;}
    auto* prior=bridge_edit::top<Entry>(history);
    auto* redo=bridge_edit::redo<Entry>(history);
    Ref heldPrior(prior ? partLengthRetainHistoryEntry(prior) : nullptr);
    Frame before;
    Bound bound;
    if ((prior && !heldPrior) || !exactHistory(project.get(),history,prior,redo,true) ||
        !p0_marker_inspect::capture(project.get(),image,before) || !bind(project.get(),image,r,bound)) {
        refuse(f,"complete_marker_track_frame_and_native_context_required");return;
    }
    Frame wanted=before;
    auto* track=findTrack(wanted,r.track);
    if (!track) {refuse(f,"explicit_marker_track_not_found");return;}
    auto current=std::find_if(track->markers.begin(),track->markers.end(),[&](const Marker& row){return row.ref==r.event;});
    Marker priorMarker, desired;
    if (action==Action::Create) {
        desired.cycle=r.cycle;
        desired.start=*r.start;
        desired.end=r.end.value_or(*r.start);
        if (r.description) desired.description=*r.description;
        std::unordered_set<int> taken;
        for (const auto& existing:track->markers) if (existing.cycle==r.cycle) taken.insert(existing.number);
        desired.number=1;
        while (taken.count(desired.number) && desired.number<INT_MAX) ++desired.number;
        if (taken.count(desired.number)) {refuse(f,"marker_id_space_exhausted");return;}
    } else {
        if (current==track->markers.end()) {refuse(f,"explicit_marker_not_found_on_track");return;}
        priorMarker=desired=*current;
        if (action==Action::Delete) track->markers.erase(current);
        else {
            if (r.end && !desired.cycle) {refuse(f,"position_marker_has_no_end");return;}
            desired.start=r.start.value_or(priorMarker.start);
            desired.end=desired.cycle
                ? r.end.value_or(priorMarker.end+(desired.start-priorMarker.start))
                : desired.start;
            if (r.description) desired.description=*r.description;
            if (desired==priorMarker) {fputs("\"ok\":true,\"submitted\":false,\"changed\":false}",f);return;}
            *current=desired;
        }
    }
    if (action!=Action::Delete && desired.cycle && !(desired.end>desired.start)) {refuse(f,"cycle_marker_end_must_follow_start");return;}
    if (action==Action::Create) track->markers.push_back(desired);

    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Mode=Result(*)(void*,int);
    using Submit=void(*)(void*,void*,const wchar_t*);
    BridgeUnknown* raw=nullptr;
    const auto acquired=slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&raw);
    Ref edit(raw);
    Frame check;
    uintptr_t resultRef=r.event;
    if (acquired!=OK || !edit || !vtableMatches(edit.get(),image+0x61d3c30) ||
        !slotMatches(edit.get(),3,image+0x31838a0) || !slotMatches(edit.get(),4,image+0x31838d0) ||
        !slotMatches(edit.get(),5,image+0x31839b0) || !slotMatches(edit.get(),6,image+0x3183bf0) ||
        slot<Mode>(edit.get(),3)(edit.get(),0)!=OK || !midiNoteTimeEditModeZero(edit.get(),image) ||
        !stage(action,desired,priorMarker,bound,edit.get(),image,resultRef) ||
        !p0_marker_inspect::capture(project.get(),image,check) || check!=before ||
        !exactHistory(project.get(),history,prior,redo,true) || !midiNoteTimeEditModeZero(edit.get(),image)) {
        refuse(f,"marker_stage_or_before_state_unverified");return;
    }
    if (action==Action::Create) track->markers.back().ref=desired.ref=resultRef;

    auto& held=markerReceipt;
    held.request=requestId;
    held.identity=r.identity;
    held.project=std::move(project);
    held.prior=std::move(heldPrior);
    held.history=history;
    held.before=std::move(before);
    swprintf_s(held.label,L"Codex marker edit %u %llu",r.identity.pid,requestId);
    bridge_edit::submit(edit.get(),held.project.get(),held.label);
    if (tnSame(held.project.get(),history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        auto top=bridge_edit::top<Entry>(history);
        if (top && top!=prior && ownedHistoryLabel(top,held.label))
            held.entry.reset(partLengthRetainHistoryEntry(top));
    }
    held.read=tnSame(held.project.get(),history) && p0_marker_inspect::capture(held.project.get(),image,held.after);
    held.verified=held.entry && held.read && changeVerified(std::move(wanted),held.after,r.track,desired,action);
    fprintf(f,"\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"independent_readback\":%s,"
              "\"undo_available\":%s,\"mutation_request_id\":%llu,\"event_ref\":\"%llx\",\"marker_id\":%d",
        held.verified?"true":"false",held.verified?"true":"false",held.read?"true":"false",
        held.entry&&held.read?"true":"false",requestId,(unsigned long long)resultRef,desired.number);
    if (action!=Action::Delete && held.read) {
        if (const auto* afterTrack=findTrack(held.after,r.track)) {
            auto it=std::find_if(afterTrack->markers.begin(),afterTrack->markers.end(),
                                 [&](const Marker& row){return row.ref==resultRef;});
            if (it!=afterTrack->markers.end()) {
                fprintf(f,",\"start_seconds\":%.17g",it->start);
                if (it->cycle) fprintf(f,",\"end_seconds\":%.17g",it->end);
            }
        }
    }
    fprintf(f,"%s}",
        // L3 (build 46a): say which origin bars/beats were converted from (the ruler bar offset is not applied)
        (r.startBars||r.endBars)?",\"bars_beats_origin\":\"bar1_at_project_zero_no_ruler_offset\",\"time_signature_events_read_limit\":null,\"time_signature_limit_behaviour\":\"build 46: no fixed event limit (heap storage); only a cyclic list is refused (signature_event_list_too_long_or_cyclic)\",\"ruler_bar_offset_note\":\"the Project Setup bar offset is not applied: its owner path from the project is not identified in this build (static: an int at +0xa8 of the settings record serialised as BarOffset)\"":"");
}
}
