#include "p0_smf_disk.hpp"
#include <charconv>

namespace p0_smf_export {
using p0_track_rename::Identity;
using p0_track_rename::Ref;
using p0_smf::Bytes;
using p0_smf::Event;
using p0_smf::Tick;

struct Request {
    Identity identity;
    uintptr_t part = 0;
    std::string partPath;
    std::wstring destination;
};

static bool parse(const char* argument, Request& request) {
    if (!p0_track_rename::parseScope(argument, request.identity)) return false;
    const std::string_view wire(argument);
    constexpr std::string_view path = "part_path=", part = ":part_id=", output = ":dest_path_utf8_hex=";
    if (wire.substr(0, path.size()) != path) return false;
    const auto partAt = wire.find(part), outputAt = wire.find(output);
    if (partAt == wire.npos || outputAt == wire.npos || partAt <= path.size() || outputAt <= partAt + part.size()) return false;
    request.partPath = std::string(wire.substr(path.size(), partAt - path.size()));
    const auto identity = wire.substr(partAt + part.size(), outputAt - partAt - part.size());
    const auto result = std::from_chars(identity.data(), identity.data() + identity.size(), request.part, 16);
    if (!request.part || result.ec != std::errc{} || result.ptr != identity.data() + identity.size() ||
        identity.find_first_not_of("0123456789abcdef") != identity.npos || identity.front() == '0') return false;
    request.destination = p0_smf_disk::decodePath(wire.substr(outputAt + output.size()));
    return !request.destination.empty();
}

struct Timeline {
    void* map;
    unsigned rounded = 0;

    bool tick(double seconds, Tick& out) {
        if (!std::isfinite(seconds)) return false;
        const double native = slot<NativeTimeCall>(map, 5)(map, seconds);
        const double whole = std::round(native);
        if (!std::isfinite(native) || whole < 0 || whole >= 0x1.0p53) return false;
        if (std::abs(native - whole) > 1e-9) ++rounded;
        out = static_cast<Tick>(whole);
        return true;
    }
};

static bool payload(const part_endpoint_batch::DynamicCapture& capture, Timeline& time, p0_smf::Track& track) {
    if (!capture.complete || !time.tick(capture.end.endpoint.scalar, track.end)) return false;
    const auto& notes = capture.frame->part.all;
    for (size_t i = 0; i < capture.events.size(); ++i) {
        const auto& point = capture.events[i];
        const auto& row = notes.read.rows[i];
        const auto* native = midiUnifiedExtra(notes, point.id);
        if (!native || row.eventId != point.id) return false;
        Event event;
        if (!time.tick(point.start.endpoint.scalar, event.tick)) return false;
        if (native->kind == MidiUnifiedSysex) {
            if (native->sysex.size() < 2 || native->sysex.front() != 0xf0 || native->sysex.back() != 0xf7) return false;
            event.status = 0xf0;
            event.data.assign(native->sysex.begin() + 1, native->sysex.end());
        } else {
            if (native->channel < 0 || native->channel > 15) return false;
            const auto channel = static_cast<uint8_t>(native->channel);
            if (native->kind == MidiUnifiedNote) {
                Tick end = 0;
                if (row.pitch < 0 || row.pitch > 127 || row.velocity < 1 || row.velocity > 127 ||
                    native->releaseVelocity < 0 || native->releaseVelocity > 127 ||
                    !point.durationApplicable || !time.tick(point.end.endpoint.scalar, end) || end <= event.tick) return false;
                const auto pitch = static_cast<uint8_t>(row.pitch);
                event.status = 0x90 | channel;
                event.data = {pitch, static_cast<uint8_t>(row.velocity)};
                track.events.push_back({end, static_cast<uint8_t>(0x80 | channel), 0,
                    {pitch, static_cast<uint8_t>(native->releaseVelocity)}});
                track.end = (std::max)(track.end, end);
            } else if (native->kind == MidiUnifiedCC) {
                if (row.controller < 0 || row.controller > 127 || row.controllerValue < 0 || row.controllerValue > 127) return false;
                event.status = 0xb0 | channel;
                event.data = {static_cast<uint8_t>(row.controller), static_cast<uint8_t>(row.controllerValue)};
            } else {
                int value = 0;
                if (!midi_family_batch::canonicalValue(*native, value)) return false;
                const auto data = static_cast<uint8_t>(value & 0x7f);
                if (native->kind == MidiUnifiedProgram) {
                    event.status = 0xc0 | channel;
                    event.data = {data};
                } else if (native->kind == MidiUnifiedPressure) {
                    event.status = 0xd0 | channel;
                    event.data = {data};
                } else if (native->kind == MidiUnifiedPitchBend) {
                    event.status = 0xe0 | channel;
                    event.data = {data, static_cast<uint8_t>(value >> 7)};
                } else if (native->kind == MidiUnifiedPolyPressure && native->typedWord < 128) {
                    event.status = 0xa0 | channel;
                    event.data = {static_cast<uint8_t>(native->typedWord), data};
                } else {
                    return false;
                }
            }
        }
        track.end = (std::max)(track.end, event.tick);
        track.events.push_back(std::move(event));
    }
    std::stable_sort(track.events.begin(), track.events.end(), [](const Event& a, const Event& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        return (a.status & 0xf0) == 0x80 && (b.status & 0xf0) != 0x80;
    });
    return true;
}

static void run(FILE* reply, unsigned long long id, const char* argument) try {
    Request request;
    if (!id || !parse(argument, request) || request.identity.pid != GetCurrentProcessId() ||
        GetCurrentThreadId() != bridgeThread) { controlError(reply, "canonical_project_part_and_new_midi_destination_required"); return; }
    auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    Ref project(currentProjectOwned());
    NativeProjectActivationRuntime runtime;
    const auto scope = runtime.snapshot();
    if ((uintptr_t)project.get() != request.identity.root || !scope.available || scope.busy || scope.blocked ||
        scope.activeRoot != request.identity.root || runtime.brokerRoot() != request.identity.root ||
        !runtime.brokerAvailable() || !p0_track_rename::bytes(image, 0x31cf795, ::compat_pins::tokens.k1622) ||
        !endpointAdditionBinary(image) || !normalLeftProfile(image) ||
        !nativeTimeRoundtripBinary(nullptr, timeSnapshotCandidateRead, (uintptr_t)image)) {
        controlError(reply, "qualified_project_and_480_ppqn_native_profile_required"); return;
    }
    const char* error = nullptr;
    void* history = checkedProjectHistory(project.get(), &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || slot<p0_track_rename::Flag>(history, 14)(history)) {
        controlError(reply, "idle_project_history_required"); return;
    }
    void* top = slot<p0_track_rename::Entry>(history, 7)(history);
    void* redo = slot<p0_track_rename::Entry>(history, 8)(history);
    auto tempo = tempoMapFindOwner(image);
    struct ReleaseOwner {
        decltype(tempo)& owner;
        ~ReleaseOwner() { releaseTempoMapOwnerFind(owner); }
    } releaseTempo{tempo};
    void *table = nullptr, *inverse = nullptr;
    if (!tempo.ok || tempo.project != request.identity.root ||
        !nativePointerAt((void*)tempo.map, 0, &table) || table != image + tempoOwnerMapVtableRva ||
        !nativePointerAt(table, 0x28, &inverse) || inverse != image + 0x31dc430) {
        controlError(reply, "exact_project_tempo_map_inverse_required"); return;
    }
    auto beforeTempo = std::make_unique<TempoNativeFrame>();
    auto afterTempo = std::make_unique<TempoNativeFrame>();
    float fastBpm = 0, finalFastBpm = 0;
    uint8_t mode = 0, finalMode = 0;
    const auto tempoGeneric = (BridgeUnknown*)tempo.generic;
    if (!captureTempoNativeFrame(tempoGeneric, image, *beforeTempo) ||
        !nativeWindowContextRead(tempo.map + tempoMapFastBpmOffset, &fastBpm, sizeof(fastBpm)) ||
        !nativeWindowContextRead(tempo.map + tempoMapFastModeOffset, &mode, sizeof(mode))) {
        controlError(reply, "complete_tempo_frame_required"); return;
    }
    part_endpoint_batch::DynamicTarget target;
    target.path = request.partPath;
    if (!part_endpoint_batch::acquire(project.get(), image, target) || target.part != request.part) {
        controlError(reply, "explicit_midi_part_not_resolved"); return;
    }
    part_endpoint_batch::capture(project.get(), image, target, target.first, false, false);
    part_endpoint_batch::capture(project.get(), image, target, target.second, false, false);
    p0_smf::File file{0,480,{{}}};
    Timeline time{(void*)tempo.map};
    Bytes bytes;
    p0_smf::File independentlyDecoded;
    if (!target.first.complete || !part_endpoint_batch::sameFrames(target.first, target.second) ||
        !payload(target.second, time, file.tracks.front()) || !p0_smf::write(file, bytes) ||
        bytes.size() > ULONG_MAX || !p0_smf::read(p0_smf::view(bytes), independentlyDecoded) ||
        !(file == independentlyDecoded)) {
        controlError(reply, "complete_encodable_midi_part_required"); return;
    }
    const auto digest = piano_time::digest(std::string(p0_smf::view(bytes)));
    auto freshTempo = tempoMapFindOwner(image);
    const bool sameTempo = freshTempo.ok && freshTempo.project == tempo.project &&
        freshTempo.map == tempo.map && freshTempo.generic == tempo.generic;
    releaseTempoMapOwnerFind(freshTempo);
    if (digest.size() != 64 || !sameTempo || !captureTempoNativeFrame(tempoGeneric, image, *afterTempo) ||
        !tempoNativeFramesEqual(*beforeTempo, *afterTempo) ||
        !nativeWindowContextRead(tempo.map + tempoMapFastBpmOffset, &finalFastBpm, sizeof(finalFastBpm)) ||
        !nativeWindowContextRead(tempo.map + tempoMapFastModeOffset, &finalMode, sizeof(finalMode)) ||
        fastBpm != finalFastBpm || mode != finalMode || !nativeActivationSameRegistry(scope, runtime.snapshot()) ||
        runtime.brokerRoot() != request.identity.root || !runtime.brokerAvailable() ||
        !p0_track_rename::exactHistory(project.get(), history, top, redo, true)) {
        controlError(reply, "project_or_time_map_changed_before_midi_publish"); return;
    }
    bool moved = false;
    error = p0_smf_disk::publish(request.identity.pid, id, request.destination, bytes, moved);
    fprintf(reply, "\"ok\":%s,\"effect_verified\":%s,\"file_published\":%s,\"project_edited\":false,"
        "\"after\":{\"file_verified\":%s,\"byte_count\":%zu,\"midi_event_count\":%zu,\"sha256\":",
        error ? "false" : "true", error ? "false" : "true", moved ? "true" : "false",
        error ? "false" : "true", moved ? bytes.size() : 0, file.tracks.front().events.size());
    jsonString(reply, error ? nullptr : digest.c_str());
    fprintf(reply, ",\"format\":0,\"ppqn\":480,\"rounded_tick_count\":%u,\"tempo_map_exported\":false,"
        "\"meter_map_exported\":false,\"scope\":\"explicit_Part_stored_MIDI_1_0_events\"},\"error\":", time.rounded);
    jsonString(reply, error);
    fputc('}', reply);
} catch (const std::bad_alloc&) {
    controlError(reply, "midi_export_allocation_failed");
} catch (const std::length_error&) {
    controlError(reply, "midi_export_size_unrepresentable");
}
}
