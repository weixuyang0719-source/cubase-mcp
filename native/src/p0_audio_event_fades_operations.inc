#include "bridge-edit-ambient.hpp"
#include "audio-events-paging.hpp"
#include "p0_audio_event_fades_profiles.hpp"
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace p0_audio_event_fades {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using audio_event_payload::Fade;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;
using p0_audio_event_properties::Entry;
using p0_audio_event_properties::ProjectFrame;
using p0_audio_event_properties::Scope;
using p0_audio_event_properties::snapshotTwice;
using p0_audio_event_properties::snapshotTwiceLite;

struct Request {
    Scope scope;
    std::array<bool, 2> set{};
    std::array<double, 2> seconds{};
    std::string stateToken;
};

static bool parse(std::string_view wire, Request& request) {
    using p0_audio_event::take;
    const auto end = wire.find(":fade_in_seconds=");
    if (wire.size() > 320 || end == std::string_view::npos ||
        !p0_audio_event_properties::parseScope(wire.substr(0, end), request.scope)) {
        return false;
    }
    wire.remove_prefix(end + 1);
    std::array<std::string_view, 2> durations{};
    std::string_view shape;
    if (!take(wire, "fade_in_seconds=", durations[0]) || !take(wire, "fade_out_seconds=", durations[1]) ||
        !take(wire, "fade_curve_shape=", shape) || shape != "linear" || wire.substr(0, 6) != "token=") {
        return false;
    }
    for (size_t i = 0; i < durations.size(); ++i) {
        const auto text = durations[i];
        if (text == "keep") continue;
        if (text.empty()) return false;
        auto& seconds = request.seconds[i];
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), seconds);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
            !std::isfinite(seconds) || seconds < 0 || seconds > 1000000) {
            return false;
        }
        request.set[i] = true;
    }
    const auto token = wire.substr(6);
    if ((!request.set[0] && !request.set[1]) || token.size() != 64 ||
        token.find_first_not_of("0123456789abcdef") != std::string_view::npos) {
        return false;
    }
    request.stateToken = token;
    return true;
}

static double secondsPerNative(const Audio& audio) {
    // The vendor fade length participates in the same scalar arithmetic as the
    // clip offset and duration. Use the effective descriptor of this event.
    double value = 0;
    if (!audio.durationDescriptorObserved || audio.durationDescriptor.kind != 10) return 0;
    memcpy(&value, &audio.durationDescriptor.payload8, sizeof(value));
    return std::isfinite(value) && value > 0 ? value : 0;
}

static bool linked(const Audio& audio, uintptr_t image) {
    const auto event = reinterpret_cast<void*>(audio.payload.primary);
    using Link = void* (*)(void*);
    return reinterpret_cast<Link>(image + 0x1e2b1c0)(event) ||
        reinterpret_cast<Link>(image + 0x1e2b1e0)(event);
}

static bool ordinary(const Fade& fade, bool out) {
    return fade.complete && (!fade.id || (fade.raw == idleWrapperCoefficient && !fade.curve[1] &&
        matchesShape(fade.linear[0], out)));
}

static void emitFades(FILE* f, const Audio& audio, uintptr_t image) {
    const double scale = secondsPerNative(audio);
    fprintf(f, "{\"event_ref\":\"%llx\",\"state_token\":\"%s\",\"crossfade_linked\":%s",
        static_cast<unsigned long long>(audio.id), audio_event_geometry::token(audio).c_str(),
        truth(linked(audio, image)));
    constexpr const char* sides[] = {"in", "out"};
    for (unsigned i = 0; i < 2; ++i) {
        const auto& fade = audio.payload.fades[i];
        const bool linear = matchesShape(fade.linear[0], i == 1);
        fprintf(f, ",\"fade_%s_seconds\":", sides[i]);
        if (!fade.curve[0]) fputs("0", f);
        else if (linear && scale > 0 && std::isfinite(fade.linear[0].length * scale)) {
            fprintf(f, "%.17g", fade.linear[0].length * scale);
        } else fputs("null", f);
        fprintf(f, ",\"fade_%s_curve_shape\":", sides[i]);
        if (linear) fputs("\"linear\"", f); else fputs("null", f);
    }
    fputc('}', f);
}

// build 43 (coordinator a/b): every Audio event of the project in ONE read -- geometry rows (event_id, event_path,
// state_token, ...) AND fades -- from two stable full graph captures; no event_path or event_id needed (tree +
// geometry + fades in one exchange, nothing stale after duplicates/moves). Read only.
// Wire: expected_pid=<pid>:expected_root=<hex>[:offset=<K>][:limit=<L>][:track=<hex parent event_ref>]
//       [:from_s=<seconds>][:to_s=<seconds>][:fields=both|geometry|fades]
// build 44 (R25): no size refusal -- large projects page (offset/limit over the filtered rows, in capture order) and
// filter (track = the event's parent node id; from_s/to_s = rows overlapping [from_s, to_s) by project seconds;
// fields = which halves to emit). The capture itself always reads the whole project (two stable snapshots), so the
// state tokens of a page are as fresh as a full read. next_offset is null on the last page.
struct AllOptions { size_t offset = 0, limit = SIZE_MAX; unsigned long long track = 0, expectedCapture = 0; bool hasExpectedCapture = false; double from = -INFINITY, to = INFINITY; bool geometry = true, fades = true; };
// R38 (build 45): one token over the whole capture -- every node (id, parent, vtable) in walk order and every Audio
// event's state token. A later page sends it back as expected_capture=; a different capture refuses the page.
// build 46a: the token itself lives in audio-events-paging.hpp (shared with fortysixth_paging_token_test.cpp).
static unsigned long long captureToken(const Graph& g) {
    return audio_events_paging::captureToken(g, [](const Audio& a) { return audio_event_geometry::token(a); });
}
static bool parseAllOptions(const char* p, AllOptions& o) {
    while (*p) {
        if (*p != ':') return false;
        ++p;
        const char* end = strchr(p, ':');
        const std::string item(p, end ? size_t(end - p) : strlen(p));
        p = end ? end : p + item.size();
        const size_t eq = item.find('=');
        if (eq == std::string::npos || eq + 1 == item.size()) return false;
        const std::string k = item.substr(0, eq), v = item.substr(eq + 1);
        char* stop = nullptr;
        if (k == "offset") { o.offset = (size_t)strtoull(v.c_str(), &stop, 10); }
        else if (k == "limit") { o.limit = (size_t)strtoull(v.c_str(), &stop, 10); if (!o.limit) return false; }
        else if (k == "track") { o.track = strtoull(v.c_str(), &stop, 16); if (!o.track) return false; }
        else if (k == "expected_capture") { if (o.hasExpectedCapture) return false; o.expectedCapture = strtoull(v.c_str(), &stop, 16); o.hasExpectedCapture = o.expectedCapture != 0; if (!o.hasExpectedCapture) return false; }
        else if (k == "from_s") { o.from = strtod(v.c_str(), &stop); if (!std::isfinite(o.from)) return false; }
        else if (k == "to_s") { o.to = strtod(v.c_str(), &stop); if (!std::isfinite(o.to)) return false; }
        else if (k == "fields") { o.geometry = v != "fades"; o.fades = v != "geometry"; if (v != "both" && v != "geometry" && v != "fades") return false; continue; }
        else return false;
        if (!stop || *stop) return false;
    }
    return o.from < o.to;
}
static void inspectAll(FILE* f, const char* wire) {
    const auto handlerStarted = std::chrono::steady_clock::now();   // R39: elapsed_ms in the reply
    unsigned pid = 0;
    unsigned long long root = 0;
    int n = 0;
    AllOptions opt;
    if (!wire || sscanf(wire, "expected_pid=%u:expected_root=%llx%n", &pid, &root, &n) != 2 || !parseAllOptions(wire + n, opt) || !root ||
        pid != GetCurrentProcessId() || !liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight) {
        controlError(f, "explicit_current_pid_and_root_required_options_offset_limit_track_from_s_to_s_fields");
        return;
    }
    Scope scope{};
    scope.pid = pid;
    scope.root = (uintptr_t)root;
    ProjectFrame project;
    project.takeOk = true;   // a read: a History grouped by a recording take does not block it
    if (!profile(project.runtime.image) || !audioGeometryBinary(project.host()) || !project.open(scope)) {
        controlError(f, project.error ? project.error : "exact_native_audio_profile_required");
        return;
    }
    // build 46 (coordinator: the Python client never sends the token): a later page REQUIRES expected_capture=, so a
    // row deleted/added between pages can never be skipped or repeated silently. Refused before any capture.
    if (audio_events_paging::unguardedLaterPage(opt.offset, opt.hasExpectedCapture)) {
        fprintf(f, "\"ok\":false,\"read_only\":true,\"error\":\"%s\",\"offset\":%zu,\"paging_note\":\"send expected_capture=<capture_token of the offset-0 page> with every later page\",\"elapsed_ms\":%.3f}",
                audio_events_paging::kLaterPageNeedsToken, opt.offset,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - handlerStarted).count());
        return;
    }
    Graph frame, second;
    // R38: the first page takes two stable captures; a later page (expected_capture=) takes ONE and must match the
    // first page's token exactly -- equality with a stable capture is the stability proof, at half the cost.
    if (opt.hasExpectedCapture) {
        if (!audio_event_geometry::captureGraphLite(project.project.value, project.host(), second, 0) || !project.unchangedHistory()) {
            controlError(f, second.error ? second.error : "complete_typed_audio_snapshot_required");
            return;
        }
        const unsigned long long now = captureToken(second);
        if (now != opt.expectedCapture) {
            fprintf(f, "\"ok\":false,\"read_only\":true,\"error\":\"project_changed_between_pages_restart_at_offset_0\",\"expected_capture\":\"%llx\",\"capture_token\":\"%llx\",\"elapsed_ms\":%.3f}",
                    opt.expectedCapture, now, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - handlerStarted).count());
            return;
        }
    } else if (!snapshotTwiceLite(project, frame, second, 0)) {
        controlError(f, frame.error ? frame.error : second.error ? second.error : "stable_typed_audio_snapshots_required");
        return;
    }
    std::unordered_map<uintptr_t, uintptr_t> parentOf;
    parentOf.reserve(second.nodes.size());
    for (const auto& node : second.nodes) parentOf.emplace(node.id, node.parent);
    std::vector<size_t> rows;
    for (size_t i = 0; i < second.audio.size(); ++i) {
        const auto& a = second.audio[i];
        if (opt.track && parentOf[a.id] != (uintptr_t)opt.track) continue;
        if (!(a.formalEnd > opt.from && a.context.parentStart < opt.to)) continue;
        rows.push_back(i);
    }
    const size_t first = (std::min)(opt.offset, rows.size());
    const size_t last = opt.limit == SIZE_MAX ? rows.size() : (std::min)(rows.size(), first + (std::min)(opt.limit, rows.size() - first));
    fprintf(f, "\"ok\":true,\"read_only\":true,\"two_complete_snapshots_stable\":%s,\"capture_token\":\"%llx\",\"capture_matches_expected\":%s,\"audio_events\":[",
            opt.hasExpectedCapture ? "false" : "true", captureToken(second), opt.hasExpectedCapture ? "true" : "null");
    audio_event_geometry::LayerGraphScope layerScope(&second);   // build 49: rows carry their layer
    for (size_t k = first; k < last; ++k) {
        const auto& a = second.audio[rows[k]];
        fprintf(f, "%s{\"parent_event_ref\":\"%llx\"", k > first ? "," : "", (unsigned long long)parentOf[a.id]);
        if (opt.geometry) { fputs(",\"geometry\":", f); audio_event_geometry::emitAudio(f, a); }
        if (opt.fades) { fputs(",\"fades\":", f); emitFades(f, a, project.runtime.image); }
        fputc('}', f);
    }
    fprintf(f, "],\"observed_Audio_events\":%zu,\"observed_MIDI_Parts\":%zu,\"matching_rows\":%zu,\"offset\":%zu,\"returned\":%zu,\"next_offset\":",
            second.audio.size(), second.midi.size(), rows.size(), first, last - first);
    if (last < rows.size()) fprintf(f, "%zu,", last); else fputs("null,", f);
    fprintf(f, "\"elapsed_ms\":%.3f,", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - handlerStarted).count());
    audio_event_geometry::emitCaptureDiagnostics(f, opt.hasExpectedCapture ? second : frame, second);
    fputc('}', f);
}

static void inspect(FILE* f, const char* wire) {
    Scope scope;
    if (!wire || !p0_audio_event_properties::parseScope(wire, scope) || scope.pid != GetCurrentProcessId() ||
        !liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        controlError(f, "explicit_current_audio_fade_pid_root_and_event_required");
        return;
    }
    ProjectFrame project;
    if (!profile(project.runtime.image) || !audioGeometryBinary(project.host()) || !project.open(scope)) {
        controlError(f, project.error ? project.error : "exact_native_audio_fade_profile_required");
        return;
    }
    Graph frame, second;
    if (!snapshotTwiceLite(project, frame, second, scope.event)) {
        controlError(f, frame.error ? frame.error : "stable_typed_audio_fade_snapshots_required");
        return;
    }
    const auto audio = audio_event_geometry::find(frame, scope.event);
    if (!audio) {
        controlError(f, "audio_fade_event_unavailable");
        return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"properties\":", f);
    emitFades(f, *audio, project.runtime.image);
    fputc(',', f);
    audio_event_geometry::emitCaptureDiagnostics(f, frame, second);
    fputc('}', f);
}

struct Change {
    size_t side = 0;
    double nativeLength = 0;
    std::shared_ptr<BridgeUnknown> detached;
    Linear curve;
    uintptr_t command = 0;
};

static std::shared_ptr<BridgeUnknown> own(BridgeUnknown* entry) {
    return {entry, [](BridgeUnknown* p) { if (p) p->release(); }};
}

static bool prepare(Change& change, uintptr_t image) {
    if (change.nativeLength == 0) return true;
    using Factory = BridgeUnknown* (*)(double);
    const bool out = change.side == 1;
    change.detached = own(reinterpret_cast<Factory>(image + (out ? 0x1f39260 : 0x1f391b0))(change.nativeLength));
    if (!change.detached) return false;
    change.curve = captureLinear(audio_event_geometry::read, nullptr,
        reinterpret_cast<uintptr_t>(change.detached.get()), image);
    return matchesShape(change.curve, out) && change.curve.length == change.nativeLength;
}

static bool commandMatches(uintptr_t image, const Change& change, const p0_audio_event::RemoveCommand& roles) {
    const uintptr_t vtable = change.side == 1 ? 0x5f99578 : 0x5f99140;
    uint16_t flags = 0;
    const auto native = change.command;
    return pointer(native, image + vtable) && pointer(native + 0x10, image + vtable + 0x108) &&
        read(native + 0x20, flags) && flags == 1 &&
        pointer(native + 0x28, roles.event) && pointer(native + 0x30, roles.owner) &&
        pointer(native + 0x38, reinterpret_cast<uintptr_t>(change.detached.get()));
}

static bool queue(BridgeUnknown* edit, uintptr_t image, Change& change, const p0_audio_event::RemoveCommand& roles) {
    using Allocate = void* (*)(size_t);
    using Ctor = void* (*)(void*, void*, void*, void*);
    using Queue = void (*)(void*, void*);
    const auto memory = reinterpret_cast<Allocate>(image + 0x4ccb324)(0x40);
    if (!memory) return false;
    // The command owns a curve reference. Keep the prepared reference for readback.
    if (change.detached) change.detached->addRef();
    const auto command = reinterpret_cast<Ctor>(image + (change.side == 1 ? 0x1e40360 : 0x1e3fdf0))
        (memory, reinterpret_cast<void*>(roles.event), reinterpret_cast<void*>(roles.owner), change.detached.get());
    MidiDynamicRef entry(reinterpret_cast<BridgeUnknown*>(memory));
    change.command = reinterpret_cast<uintptr_t>(command);
    if (command != memory || !commandMatches(image, change, roles)) return false;
    const auto aggregate = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(edit) - 0x10);
    reinterpret_cast<Queue>(image + 0x3183740)(aggregate, command);
    entry.value = nullptr;
    return true;
}

static bool queued(BridgeUnknown* edit, uintptr_t image, const std::vector<Change>& changes,
                   const p0_audio_event::RemoveCommand& roles) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0, tail = 0;
    int count = 0;
    if (!audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) ||
        !read(primary + 0x28, macro) || !pointer(macro, image + 0x5ee1460) ||
        !pointer(macro + 0x10, image + 0x5ee1568) || !pointer(macro + 0x30, image + 0x5f36738) ||
        !read(macro + 0x40, count) || count != static_cast<int>(changes.size()) ||
        !read(macro + 0x48, node) || !read(macro + 0x50, tail)) {
        return false;
    }
    uintptr_t previous = 0;
    for (const auto& change : changes) {
        uintptr_t next = 0;
        if (!node || !pointer(node + 0x10, previous) || !pointer(node + 8, change.command) ||
            !commandMatches(image, change, roles) || !read(node, next)) {
            return false;
        }
        previous = node;
        node = next;
    }
    return !node && previous == tail;
}

static bool fadeEffect(const Graph& before, const Graph& after, uintptr_t image, const Audio& source,
                       const std::vector<Change>& changes) {
    auto projected = after;
    const auto event = std::find_if(projected.audio.begin(), projected.audio.end(),
        [&](const Audio& item) { return item.id == source.id; });
    if (event == projected.audio.end() || linked(*event, image)) return false;
    for (const auto& change : changes) {
        auto& fade = event->payload.fades[change.side];
        if (!ordinary(fade, change.side == 1)) return false;
        if (change.detached) {
            if (fade.curve[0] != reinterpret_cast<uintptr_t>(change.detached.get()) ||
                !sameLinear(fade.linear[0], change.curve)) return false;
        } else if (fade.id || fade.curve[0]) {
            return false;
        }
        fade = source.payload.fades[change.side];
    }
    return audio_event_geometry::same(before, projected);
}

static void editFades(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    const auto fail = [&](const char* error) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"receipt_preserved\":false,\"automatic_retry\":false,\"error\":", f);
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !parse(wire, request) || request.scope.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_fade_lengths_linear_shape_and_state_token_required");
        return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_audio_fade_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioEdits;
    audio_event_geometry::CaptureCacheScope captureReuse(request.scope.event);
    ProjectFrame project;
    project.takeOk = true;   // build 43: a take records -> content read-back
    const auto image = project.runtime.image;
    const auto host = project.host();
    if (!profile(image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, image) || !project.open(request.scope)) {
        fail(project.error ? project.error : "exact_native_audio_fade_profile_required");
        return;
    }
    const auto stable = [&]() { return project.unchangedHistory() && !project.runtime.pending().any(); };
    auto before = std::make_shared<Graph>();
    if (!stable() || !snapshotTwice(project, *before)) {
        fail(before->error ? before->error : "fresh_audio_fade_graph_and_empty_receipts_required");
        return;
    }
    const auto audio = audio_event_geometry::find(*before, request.scope.event);
    if (!audio || audio_event_geometry::token(*audio) != request.stateToken ||
        (audio->payload.flags & 0x4000) || linked(*audio, image)) {
        fail("fresh_unlocked_audio_event_without_crossfade_links_required");
        return;
    }
    const double scale = secondsPerNative(*audio);
    audio_context_probe::Target target;
    p0_audio_event::RemoveCommand roles;
    const p0_audio_event::Request scope{request.scope.pid, request.scope.root, {}};
    if (!(scale > 0) || !p0_audio_event::resolve(project.project.value, *before, *audio, scope, host, target, roles)) {
        fail("exact_direct_audio_track_context_and_effective_sample_duration_required");
        return;
    }
    std::vector<Change> changes;
    for (size_t i = 0; i < request.set.size(); ++i) {
        if (!request.set[i]) continue;
        const double rawLength = request.seconds[i] / scale;
        const auto& fade = audio->payload.fades[i];
        if (!std::isfinite(rawLength) || rawLength < 0 || rawLength > audio->payload.rawLength ||
            !ordinary(fade, i == 1)) {
            fail("only_linear_fades_within_the_current_clip_span_and_no_saved_curve_supported");
            return;
        }
        const double oldLength = fade.id ? fade.linear[0].length : 0;
        if (rawLength == oldLength) continue;
        Change change;
        change.side = i;
        change.nativeLength = rawLength;
        if (!prepare(change, image)) {
            fail("native_detached_linear_curve_readback_failed");
            return;
        }
        changes.push_back(std::move(change));
    }
    if (changes.empty() && stable()) {
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"effect_verified\":true,\"changed\":false,"
            "\"receipt_preserved\":false,\"automatic_retry\":false,\"after\":", f);
        emitFades(f, *audio, image);
        fputc('}', f);
        return;
    }
    const auto historyPin = own(nlPinHistory(project.history, host));
    const auto previousPin = own(project.top ? partLengthRetainHistoryEntry(project.top) : nullptr);
    if (changes.empty() || !historyPin || (project.top && !previousPin)) {
        fail("exact_audio_fade_history_references_required");
        return;
    }
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    MidiDynamicRef edit(nullptr);
    if (!stable() || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer(reinterpret_cast<uintptr_t>(edit.value), image + 0x61d3c30) ||
        slot<Result (*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host, true)) {
        fail("private_empty_mode_zero_audio_edit_required");
        return;
    }
    for (auto& change : changes) {
        if (!queue(edit.value, image, change, roles)) {
            fail("native_audio_curve_command_queue_failed");
            return;
        }
    }
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!queued(edit.value, image, changes, roles) || !captureGraph(project.project.value, host, check) ||
        !audio_event_geometry::same(*before, check) || linked(*audio, image) || !stable()) {
        fail("audio_fade_queue_or_current_project_changed_before_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event linear fades %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Fades;
    receipt.root = request.scope.root;
    receipt.target = request.scope.event;
    receipt.history = reinterpret_cast<uintptr_t>(project.history);
    receipt.previous = reinterpret_cast<uintptr_t>(project.top);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = previousPin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.project.value, label); }   // build 54.1: cache off during Submit

    const auto top = project.stillActive() ? bridge_edit::top<Entry>(project.history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != project.top && supportedHistoryEntry(top) && partLengthHistoryEntryState(top, 1) &&
        ownedHistoryLabel(top, label)) {
        receipt.entryPin = own(partLengthRetainHistoryEntry(top));
    }
    const bool complete = captureGraph(project.project.value, host, *after) &&
        captureGraph(project.project.value, host, check) && audio_event_geometry::same(*after, check) &&
        project.stillActive() && bridge_edit::top<Entry>(project.history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const bool effect = complete && fadeEffect(*before, *after, image, *audio, changes);
    const bool owned = audio_event_geometry::owned(project.project.value, project.history, true);
    receipt.verified = effect && owned;
    // build 46a (live d44 D8b): during a take the History group is the take's, never the bridge's -- even when the top
    // entry carries our label (build 44 took the non-take path then and answered "unverified" with no take keys).
    if (project.take) {
        // verified content -> applied, no receipt; unchanged -> Cubase did not apply it: passed through, no receipt
        const bool unchanged = complete && audio_event_geometry::same(*before, *after);
        fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%zu,\"effect_verified\":%s,"
            "\"native_history_owned\":false,\"complete_and_stable_after\":%s,\"automatic_retry\":false,\"audio_fades_request_id\":%llu,\"after\":",
            truth(effect), changes.size(), truth(effect), truth(complete), requestId);
        if (effect) emitFades(f, *audio_event_geometry::find(*after, audio->id), image); else fputs("null", f);
        bridge_edit::takeReplyFields(f, effect, unchanged, true);
        audio_event_geometry::emitCaptureSteps(f);
        fputc('}', f);
        if (effect || unchanged) audio_event_geometry::clear();
        return;
    }

    const auto settled = audio_event_geometry::settleByContent(effect, owned, complete, before.get(), complete ? after.get() : nullptr);   // build 46a
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_and_stable_after\":%s,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"audio_fades_request_id\":%llu,"
        "\"owned_entry\":\"%llx\",\"after\":", truth(audio_event_geometry::settledOk(settled)), changes.size(), truth(effect),
        truth(owned), truth(complete), truth(audio_event_geometry::settledKeepsReceipt(settled)), requestId, static_cast<unsigned long long>(receipt.entry));
    if (effect) emitFades(f, *audio_event_geometry::find(*after, audio->id), image); else fputs("null", f);
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_audio_fade_effect_or_history_unverified");
    audio_event_geometry::emitSettled(f, settled);
    audio_event_geometry::emitCaptureSteps(f);
    fputc('}', f);
    audio_event_geometry::finishSettled(settled);
}

static void control(FILE* f, const char* wire, const char* operation) {
    audio_geometry_owned_retain::Request request;
    const auto& receipt = audio_event_geometry::receipt;
    const bool parsed = audio_geometry_owned_retain::parse(wire, request)
        || (!strcmp(operation, "inspect") && !receipt.entry && p0_audio_event::inspectUnknown(wire, request));
    if (!parsed || request.pid != GetCurrentProcessId() || p0_audio_event::deletionInFlight ||
        !bridgeThread || GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Fades ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_fades_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Fades);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Fades || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_fades_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_fades
