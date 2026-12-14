#include "p0_smf_import_plan.hpp"

namespace p0_smf_import {
using p0_track_rename::Identity;
using p0_track_rename::Ref;
using ProjectTick = p0_smf::Tick;

template<class T>
static bool number(std::string_view field, T& value) {
    if (field.empty() || (field.size() > 1 && field.front() == '0')) return false;
    const auto result = std::from_chars(field.data(), field.data() + field.size(), value);
    return result.ec == std::errc{} && result.ptr == field.data() + field.size();
}

static bool take(std::string_view& wire, std::string_view prefix, std::string_view& field) {
    if (wire.substr(0, prefix.size()) != prefix) return false;
    wire.remove_prefix(prefix.size());
    field = wire.substr(0, wire.find(':'));
    wire.remove_prefix(field.size());
    return !field.empty();
}

struct Import {
    Identity identity;
    family_existing_insert::Request native{};
    unsigned sourceTrack = 0;
    ProjectTick origin = 0;
    std::wstring path;
};

static bool parse(const char* argument, Import& request) {
    if (!p0_track_rename::parseScope(argument, request.identity)) return false;
    std::string_view wire(argument), path, part, track, origin, source;
    if (!take(wire, "part_path=", path) || !take(wire, ":part_id=", part) ||
        !take(wire, ":source_track=", track) || !take(wire, ":project_tick=", origin) ||
        !take(wire, ":source_path_utf8_hex=", source) || !wire.empty() ||
        !number(track, request.sourceTrack) || !number(origin, request.origin)) return false;
    auto& native = request.native;
    native.scope.pid = request.identity.pid;
    native.scope.root = request.identity.root;
    native.exclusive = true;
    std::string target = "part_path=" + std::string(path) + ":part_id=" + std::string(part);
    MidiNoteReadArgument parsed;
    if (!midiNoteReadArgument(target.c_str(), &parsed) || !parsed.hasPartId || !parsed.hasPartPath ||
        !parsed.partId || parsed.partPathLength > std::size(native.insert.path)) return false;
    native.insert.partId = parsed.partId;
    native.insert.pathCount = parsed.partPathLength;
    std::copy_n(parsed.partPath, parsed.partPathLength, native.insert.path);
    request.path = p0_smf_disk::decodePath(source);
    return !request.path.empty();
}

struct Tempo {
    const unsigned char* image;
    TempoMapOwnerFind owner;
    std::unique_ptr<TempoNativeFrame> before = std::make_unique<TempoNativeFrame>();
    std::unique_ptr<TempoNativeFrame> check = std::make_unique<TempoNativeFrame>();
    float bpm = 0;
    uint8_t mode = 0;
    NativeTimeCall secondsAt = nullptr;

    explicit Tempo(const unsigned char* binary) : image(binary), owner(tempoMapFindOwner(binary)) {}
    ~Tempo() { releaseTempoMapOwnerFind(owner); }

    bool capture(uintptr_t root) {
        void *vt = nullptr, *call = nullptr;
        if (!owner.ok || owner.project != root ||
            !nativePointerAt((void*)owner.map, 0, &vt) || vt != image + tempoOwnerMapVtableRva ||
            !nativePointerAt(vt, 0x30, &call) || call != image + 0x31dc850 ||
            !captureTempoNativeFrame((BridgeUnknown*)owner.generic, image, *before) ||
            !nativeWindowContextRead(owner.map + tempoMapFastBpmOffset, &bpm, sizeof(bpm)) ||
            !nativeWindowContextRead(owner.map + tempoMapFastModeOffset, &mode, sizeof(mode))) return false;
        secondsAt = reinterpret_cast<NativeTimeCall>(call);
        return true;
    }

    bool same() {
        auto current = tempoMapFindOwner(image);
        const bool identity = current.ok && current.project == owner.project &&
            current.map == owner.map && current.generic == owner.generic;
        releaseTempoMapOwnerFind(current);
        float liveBpm = 0;
        uint8_t liveMode = 0;
        return identity && captureTempoNativeFrame((BridgeUnknown*)owner.generic, image, *check) &&
            tempoNativeFramesEqual(*before, *check) &&
            nativeWindowContextRead(owner.map + tempoMapFastBpmOffset, &liveBpm, sizeof(liveBpm)) &&
            nativeWindowContextRead(owner.map + tempoMapFastModeOffset, &liveMode, sizeof(liveMode)) &&
            bpm == liveBpm && mode == liveMode;
    }

    bool convert(ProjectTick origin, ProjectTick tick, unsigned ppqn, double& out) const {
        if (origin >= 0x20000000000000ull || tick >= 0x20000000000000ull) return false;
        const double value = static_cast<double>(origin) + (static_cast<double>(tick) * 480.0) / ppqn;
        if (value >= 0x1.0p53) return false;
        out = secondsAt((void*)owner.map, value);
        return std::isfinite(out);
    }
};

struct Backend : family_existing_insert::Backend {
    Tempo& tempo;
    NativeProjectActivationRuntime& runtime;
    const decltype(std::declval<NativeProjectActivationRuntime&>().snapshot())& scope;

    Backend(uint64_t id, family_existing_insert::Request& r, Tempo& mapper,
            NativeProjectActivationRuntime& projectRuntime, const decltype(scope) captured)
        : family_existing_insert::Backend(id, r), tempo(mapper), runtime(projectRuntime), scope(captured) {}

    bool precommit() {
        return family_existing_insert::Backend::precommit() &&
            nativeActivationSameRegistry(scope, runtime.snapshot()) &&
            runtime.brokerRoot() == r.scope.root && runtime.brokerAvailable() && tempo.same();
    }
};

static const char* stageContent(Import& request, const Content& content, const EpiFrame& part,
                                const Tempo& tempo, unsigned ppqn) {
    const double first = part.content.partStart, last = first + part.content.partDuration;
    auto& insert = request.native.insert;
    insert.fileEvents.resize(content.items.size());
    insert.count = static_cast<int>(content.items.size());
    size_t index = 0;
    for (const auto& item : content.items) {
        auto& event = insert.fileEvents[index++];
        double start = 0, end = 0;
        if (!tempo.convert(request.origin, item.start, ppqn, start) ||
            !tempo.convert(request.origin, item.end, ppqn, end) ||
            start < first || start >= last || end > last) return "midi_file_events_outside_destination_part";
        event.start = start;
        switch (item.kind) {
        case Kind::Note:
            event.kind = MidiUnifiedNote;
            event.key = item.channel;
            event.number = item.key;
            event.release = item.release;
            event.duration = end - start;
            if (event.duration <= 0) return "midi_note_length_collapsed_in_project_time_map";
            break;
        case Kind::Control:
            event.kind = MidiUnifiedCC;
            event.key = item.channel;
            event.number = item.key;
            break;
        case Kind::Program: event.kind = MidiUnifiedProgram; break;
        case Kind::Pressure: event.kind = MidiUnifiedPressure; break;
        case Kind::Bend: event.kind = MidiUnifiedPitchBend; break;
        case Kind::PolyPressure: event.kind = MidiUnifiedPolyPressure; break;
        case Kind::SysEx:
            if (item.sysex.size() > INT_MAX) return "sysex_payload_size_unrepresentable";
            event.kind = MidiUnifiedSysex;
            event.sysex = item.sysex;
            break;
        }
        if (event.kind >= MidiUnifiedProgram) {
            event.number = item.channel;
            event.key = item.key;
        }
        event.value = item.value;
    }
    return nullptr;
}

static void run(FILE* reply, uint64_t requestId, const char* argument) try {
    Import request;
    if (!requestId || !parse(argument, request) || request.identity.pid != GetCurrentProcessId() ||
        GetCurrentThreadId() != bridgeThread) {
        controlError(reply, "explicit_project_destination_part_and_midi_source_required"); return;
    }
    p0_smf::Bytes bytes;
    if (const auto error = p0_smf_disk::read(request.path, bytes)) {
        controlError(reply, error); return;
    }
    p0_smf::File file;
    if (!p0_smf::read(p0_smf::view(bytes), file) || request.sourceTrack >= file.tracks.size()) {
        controlError(reply, "valid_smf_and_zero_based_file_track_required"); return;
    }
    if (file.division & 0x8000) {
        controlError(reply, "smpte_division_import_requires_time_based_projection"); return;
    }
    auto& insert = request.native.insert;
    Content content;
    if (const auto error = projectTrack(file.tracks[request.sourceTrack], static_cast<size_t>(INT_MAX), content)) {
        controlError(reply, error); return;
    }
    const auto digest = piano_time::digest(std::string(p0_smf::view(bytes)));
    const auto* image = (const unsigned char*)GetModuleHandleW(nullptr);
    Ref project(currentProjectOwned());
    NativeProjectActivationRuntime runtime;
    const auto scope = runtime.snapshot();
    if (digest.size() != 64 || (uintptr_t)project.get() != request.identity.root ||
        !scope.available || scope.busy || scope.blocked || scope.activeRoot != request.identity.root ||
        runtime.brokerRoot() != request.identity.root || !runtime.brokerAvailable() ||
        !p0_track_rename::bytes(image, 0x31cf795, ::compat_pins::tokens.k1622)) {
        controlError(reply, "qualified_active_project_and_480_ppqn_native_profile_required"); return;
    }
    Tempo tempo(image);
    if (!tempo.capture(request.identity.root)) { controlError(reply, "exact_project_tempo_map_required"); return; }
    auto frame = std::make_unique<EpiFrame>();
    const char* error = nullptr;
    if (!epiCapture(project.get(), insert.partId, image, *frame, &error, true) ||
        !frame->musical || !frame->musical->complete || frame->musical->aliases != 1 ||
        frame->musical->digest.size() != 64 ||
        frame->musical->path != std::vector<int>(insert.path, insert.path + insert.pathCount)) {
        controlError(reply, error ? error : "complete_unshared_destination_part_required"); return;
    }
    memcpy(insert.expectedObservation, frame->musical->digest.c_str(), sizeof(insert.expectedObservation));
    if ((error = stageContent(request, content, *frame, tempo, file.division))) {
        controlError(reply, error); return;
    }
    Backend backend(requestId, request.native, tempo, runtime, scope);
    backend.currentCount = insert.count;
    const auto result = runExistingPartInsertPreparedCore(backend, insert);
    if (result.receipt) epiReceipt.smfRequest = requestId;
    const bool verified = result.effect && result.owned && result.readback && !result.restored;
    fprintf(reply, "\"ok\":%s,\"mutation_request_id\":%llu,\"receipt_id\":%llu,"
        "\"submitted\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,"
        "\"history_ownership\":%s,\"restored_by_owned_undo\":%s,\"source_track\":%u,\"source_ppqn\":%u,"
        "\"ignored_meta_event_count\":%zu,\"source_sha256\":\"%s\",\"part_id\":\"%llx\","
        "\"after\":{\"new_event_ids\":[",
        result.error ? "false" : "true", (unsigned long long)requestId, (unsigned long long)result.receipt,
        result.submitted ? "true" : "false", verified ? "true" : "false", result.readback ? "true" : "false",
        result.owned ? "true" : "false", result.restored ? "true" : "false", request.sourceTrack,
        unsigned(file.division), content.ignoredMetaEvents, digest.c_str(), (unsigned long long)insert.partId);
    if (verified) for (int i = 0; i < insert.count; ++i) {
        fprintf(reply, "%s\"%llx\"", i ? "," : "", (unsigned long long)epiNewIds[i]);
    }
    fputs("]},\"error\":", reply);
    jsonString(reply, result.error);
    fputc('}', reply);
} catch (const std::bad_alloc&) {
    controlError(reply, "midi_import_allocation_failed");
} catch (const std::length_error&) {
    controlError(reply, "midi_import_size_unrepresentable");
}

enum class Control { Retain, Undo, Reconcile, Acknowledge };

static void control(FILE* reply, const char* argument, Control action) {
    Identity identity;
    uint64_t mutation = 0, receipt = 0;
    if (!p0_track_rename::parseScope(argument, identity) || identity.pid != GetCurrentProcessId() ||
        GetCurrentThreadId() != bridgeThread) {
        controlError(reply, "fresh_midi_import_receipt_scope_required"); return;
    }
    std::string_view wire(argument), requestId, receiptId, acknowledge;
    if (!take(wire, "mutation_request_id=", requestId) || !take(wire, ":receipt_id=", receiptId) ||
        (action == Control::Acknowledge &&
            (!take(wire, ":acknowledge_unknown_effect=", acknowledge) || acknowledge != "1")) ||
        !wire.empty() || !number(requestId, mutation) || !number(receiptId, receipt) || !mutation || !receipt ||
        !epiReceipt.valid || epiReceipt.project != identity.root || epiReceipt.smfRequest != mutation ||
        epiReceipt.serial != receipt) {
        controlError(reply, "matching_midi_import_mutation_and_receipt_required"); return;
    }
    if (action == Control::Retain) {
        Ref project(currentProjectOwned());
        if ((uintptr_t)project.get() != identity.root || !epiReceipt.effectVerified || !epiReceipt.afterComplete) {
            controlError(reply, "verified_midi_import_receipt_in_active_project_required"); return;
        }
        clearExistingPartInsertReceipt();
        fputs("\"ok\":true,\"retained_effect_verified\":true,\"owned_receipt_released\":true,"
              "\"history_undo_executed\":false}", reply);
    } else if (action == Control::Undo) {
        undoExistingMidiPartInsert(reply, receipt, identity.pid);
    } else if (action == Control::Reconcile) {
        reconcileExistingMidiPartInsert(reply, receipt, identity.pid);
    } else {
        if (epiReceipt.effectVerified) {
            controlError(reply, "acknowledgement_requires_unverified_midi_import"); return;
        }
        clearExistingPartInsertReceipt();
        fputs("\"ok\":true,\"unknown_effect_acknowledged\":true,\"receipt_released\":true,"
              "\"history_undo_executed\":false}", reply);
    }
}
}
