#include "bridge-edit-ambient.hpp"
#include <unordered_set>

namespace p0_marker_inspect {
using namespace p0_track_rename;

struct Marker {
    uintptr_t ref = 0;
    int number = 0;
    bool cycle = false;
    double start = 0;
    double end = 0;
    std::wstring description;

    bool operator==(const Marker& other) const {
        return ref == other.ref && number == other.number && cycle == other.cycle &&
            start == other.start && end == other.end && description == other.description;
    }
};

struct Track {
    uintptr_t ref = 0;
    std::wstring name;
    std::vector<Marker> markers;

    bool operator==(const Track& other) const {
        return ref == other.ref && name == other.name && markers == other.markers;
    }
};

static bool exactBuild(const unsigned char* image) {
    // MMarkerEvent / MRangeMarkerEvent construction, shared index / text accessors,
    // and the native context-aware generic time getters.
    return bytes(image, 0x26f6d58, ::compat_pins::tokens.k1488) &&
           bytes(image, 0x26f7f73, ::compat_pins::tokens.k1489) &&
           bytes(image, 0x26f85f0, ::compat_pins::tokens.k1490) &&
           bytes(image, 0x26f8600, ::compat_pins::tokens.k1491) &&
           bytes(image, 0x31a8d80, ::compat_pins::tokens.k1492) &&
           bytes(image, 0x31a9020, ::compat_pins::tokens.k1492);
}

static bool readMarker(BridgeUnknown* generic, BridgeUnknown* owner, const unsigned char* image, Marker& marker) {
    const bool point = vtableMatches(generic, image + 0x60a0d58);
    const bool cycle = vtableMatches(generic, image + 0x60a1238);
    if (!point && !cycle) return false;
    Ref primary(normalLeftPrimary(generic, image));
    if (!primary || (uintptr_t)primary.get() + 0x20 != (uintptr_t)generic ||
        !vtableMatches(primary.get(), image + (cycle ? 0x60a0e88 : 0x60a09a8)) ||
        !slotMatches(primary.get(), 0x1b8 / 8, image + 0x26f8600) ||
        !slotMatches(generic, 10, image + 0x1b72cb0) ||
        !slotMatches(generic, 20, image + 0x31a8d80) ||
        (cycle && !slotMatches(generic, 22, image + 0x31a9020))) return false;
    auto* textStorage = (BridgeUnknown*)((unsigned char*)primary.get() + 0x58);
    if (!vtableMatches(textStorage, image + 0x5ec8c78)) return false;
    auto* number = (BridgeUnknown*)((unsigned char*)primary.get() + 0x40);
    if (!vtableMatches(number, image + (cycle ? 0x60a1340 : 0x60a0e60)) ||
        !slotMatches(number, 3, image + 0x26f85f0)) return false;
    using Number = int(*)(void*);
    using Text = const wchar_t*(*)(void*);
    using Time = double(*)(void*, void*);
    marker.ref = (uintptr_t)generic;
    marker.number = slot<Number>(number, 3)(number);
    marker.cycle = cycle;
    marker.start = slot<Time>(generic, 20)(generic, owner);
    marker.end = cycle ? marker.start + slot<Time>(generic, 22)(generic, owner) : marker.start;
    if (!std::isfinite(marker.start) || !std::isfinite(marker.end) || marker.end < marker.start) return false;
    auto text = slot<Text>(generic, 10)(generic);
    if (!text) return false;
    while (readableNative(text, sizeof(*text))) {
        const auto c = *text++;
        if (!c) return true;
        marker.description.push_back(c);
    }
    return false;
}

static bool capture(BridgeUnknown* project, const unsigned char* image, std::vector<Track>& result) {
    auto tree = project_track_tree::captureTracksIteratively(project, false);
    if (!tree.complete) return false;
    using Iter = BridgeUnknown*(*)(void*);
    using End = bool(*)(void*);
    using Next = BridgeUnknown*(*)(void*);
    for (const auto& node : tree.nodes) {
        if (node.vt != (uintptr_t)(image + 0x60a2bb0)) continue;
        auto target = resolve(project, tree, node.id, image);
        if (!node.track || !target.event || !target.parent) return false;
        Ref primary(normalLeftPrimary(target.event.get(), image));
        if (!primary || !vtableMatches(primary.get(), image + 0x60a26f0)) return false;
        Ref context(slot<Context>(target.parent.get(), 3)(target.parent.get(), primary.get()));
        if (!parentContext(context.get(), (uintptr_t)primary.get(), image) ||
            !slotMatches(target.event.get(), 28, image + 0x31a9890)) return false;
        Ref iterator(slot<Iter>(target.event.get(), 28)(target.event.get()));
        if (!iterator) return false;
        auto& track = result.emplace_back();
        track.ref = node.id;
        track.name = node.name;
        std::unordered_set<uintptr_t> seen;
        while (!slot<End>(iterator.get(), 4)(iterator.get())) {
            auto* child = slot<Next>(iterator.get(), 3)(iterator.get());
            if (!child) return false;
            Ref generic(query(child, genericEventID));
            if (!generic || !seen.insert((uintptr_t)generic.get()).second ||
                !readMarker(generic.get(), context.get(), image, track.markers.emplace_back())) return false;
        }
    }
    return true;
}

static void inspect(FILE* reply, const char* request) try {
    Identity identity;
    // Reuse the scoped wire; the nullary observer has no trailing parameters.
    std::string scoped = std::string(request) + ":read";
    const char* argument = scoped.c_str();
    if (!parseScope(argument, identity) || strcmp(argument, "read") ||
        GetCurrentThreadId() != bridgeThread || identity.pid != GetCurrentProcessId()) {
        controlError(reply, "explicit_current_PID_and_project_root_required"); return;
    }
    Ref project(currentProjectOwned());
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    if ((uintptr_t)project.get() != identity.root || !exactBuild(image)) {
        controlError(reply, "active_project_and_qualified_marker_binary_required"); return;
    }
    const char* error = nullptr;
    auto* history = checkedProjectHistory(project.get(), &error);
    if (!history || !epiHistoryProfile(history)) {
        controlError(reply, "qualified_project_history_required"); return;
    }
    const auto undo = bridge_edit::top<Entry>(history);
    const auto redo = bridge_edit::redo<Entry>(history);
    std::vector<Track> first, second;
    if (!capture(project.get(), image, first) || !capture(project.get(), image, second) ||
        first != second || !exactHistory(project.get(), history, undo, redo, true)) {
        controlError(reply, "complete_stable_project_marker_frame_required"); return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"tracks\":[", reply);
    bool comma = false;
    for (const auto& track : second) {
        fprintf(reply, "%s{\"track_ref\":\"%llx\",\"name\":", comma ? "," : "", (unsigned long long)track.ref);
        comma = true;
        emitRenameWideJson(reply, track.name.c_str());
        fputs(",\"markers\":[", reply);
        for (size_t i = 0; i < track.markers.size(); ++i) {
            const auto& marker = track.markers[i];
            fprintf(reply, "%s{\"marker_id\":%d,\"index\":%zu,\"event_ref\":\"%llx\",\"type\":\"%s\","
                "\"start_seconds\":%.17g,\"end_seconds\":", i ? "," : "", marker.number, i,
                (unsigned long long)marker.ref, marker.cycle ? "cycle" : "position", marker.start);
            if (marker.cycle) fprintf(reply, "%.17g", marker.end); else fputs("null", reply);
            fputs(",\"name\":", reply);
            emitRenameWideJson(reply, marker.description.c_str());
            fputs(",\"description\":", reply);
            emitRenameWideJson(reply, marker.description.c_str());
            fputc('}', reply);
        }
        fputs("]}", reply);
    }
    fputs("],\"transport_changed\":false,\"selection_changed\":false}", reply);
} catch (const std::bad_alloc&) {
    controlError(reply, "marker_snapshot_allocation_failed");
} catch (const std::length_error&) {
    controlError(reply, "marker_snapshot_size_unrepresentable");
}
}
