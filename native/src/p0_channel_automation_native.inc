#pragma once
#include "p0_channel_automation_core.hpp"
#include "p0_channel_automation_profile.hpp"
#include <memory>

namespace p0_channel_automation {

struct Release { void operator()(BridgeUnknown* value) const { if (value) value->release(); } };
using Ref = std::unique_ptr<BridgeUnknown, Release>;

static Ref query(BridgeUnknown* object, const UID& iid) {
    BridgeUnknown* result = nullptr;
    const bool ok = object && object->query(iid, reinterpret_cast<void**>(&result)) == OK;
    Ref value(result);
    return ok ? std::move(value) : Ref{};
}

static bool memoryRead(uintptr_t address, void* out, size_t length) {
    if (!address || !readableNative(reinterpret_cast<void*>(address), length)) return false;
    memcpy(out, reinterpret_cast<const void*>(address), length);
    return true;
}

static bool vtable(const void* object, uintptr_t expected) {
    uintptr_t value = 0;
    return memoryRead(uintptr_t(object), &value, sizeof(value)) && value == expected;
}

static bool ownerView(BridgeUnknown* view, BridgeUnknown* owner, uintptr_t base, uintptr_t expectedView) {
    return view && owner && uintptr_t(view) == uintptr_t(owner) + ownerAccessOffset &&
           vtable(view, base + expectedView) && automationMethodRvaV2(view, 8, base, namedParameter);
}

static bool stableProject(const Scope& target) {
    if (target.pid != GetCurrentProcessId() || target.epoch != controlEpoch) return false;
    Ref project(currentProjectOwned());
    return uintptr_t(project.get()) == target.root;
}

struct Binding {
    Ref project, channelOwner, ownerAccess, owner, liveParameter, collection, collectionIdentity, lane;
    void* channel = nullptr;
    char relative[1024]{};
};

static bool bindParameter(void* channels, const Scope& target, Binding& out, uintptr_t image, const char*& error) {
    error = "channel_automation_exact_project_and_mixer_handle_required";
    if (!channels || !stableProject(target)) return false;
    out.project.reset(currentProjectOwned());
    if (uintptr_t(out.project.get()) != target.root) return false;
    out.channel = pluginResolveChannel(channels, target.serial);
    Ref channelAccess = query(static_cast<BridgeUnknown*>(out.channel), automationOwnerAccessIID);
    out.channelOwner = query(channelAccess.get(), unknownID);
    error = "channel_automation_unqualified_mixer_owner";
    const bool audio = (vtable(out.channelOwner.get(), image + audioPrimary) &&
                        ownerView(channelAccess.get(), out.channelOwner.get(), image, audioAccess)) ||
                       (vtable(out.channelOwner.get(), image + audioBusRecorderPrimary) &&
                        ownerView(channelAccess.get(), out.channelOwner.get(), image, audioBusRecorderAccess)) ||
                       (vtable(out.channelOwner.get(), image + outputPrimary) &&
                        ownerView(channelAccess.get(), out.channelOwner.get(), image, outputAccess));
    const bool instrument = vtable(out.channelOwner.get(), image + instrumentPrimary) &&
                            ownerView(channelAccess.get(), out.channelOwner.get(), image, instrumentAccess);
    // Deploy 19: Group / FX / VCA / Sampler owners (exact primary + access-view pairs). Every later gate (owner key
    // and formal dispatch method RVAs, exact formal member, live named-parameter identity, panner and send-slot
    // profiles) still applies unchanged, so a role whose pan/send layout differs is refused, never mis-bound.
    const auto pair = [&](uintptr_t primary, uintptr_t access) {
        return vtable(out.channelOwner.get(), image + primary) && ownerView(channelAccess.get(), out.channelOwner.get(), image, access);
    };
    const bool bus = pair(groupPrimary, groupAccess) || pair(fxPrimary, fxAccess) || pair(vcaPrimary, vcaAccess) ||
                     pair(samplerPrimary, samplerAccess);
    if ((!audio && !instrument && !bus) || out.channel != channelAccess.get()) return false;

    const Parameter& field = target.parameter;
    char mixerKey[32]{};
    if (field.family == ParameterFamily::Channel) {
        out.ownerAccess = std::move(channelAccess);
        out.owner = query(out.ownerAccess.get(), unknownID);
        strcpy_s(mixerKey, field.symbol);
        if (!automationMethodRvaV2(out.ownerAccess.get(), 6, image, automation1530::ownerKey) ||
            !automationMethodRvaV2(out.owner.get(), 114, image, automation1530::formalSymbolDispatch)) return false;
    } else if (field.family == ParameterFamily::Send) {
        // Existing Mixer lookup names a physical indexed child rather than a
        // send bus name or the ordinal of an enabled send.
        char group[16]{};
        snprintf(group, sizeof(group), "Sends[%d]", field.send);
        void* child = nodeForScopes(out.channel, group, nullptr, 0, nullptr);
        out.ownerAccess = query(static_cast<BridgeUnknown*>(child), automationOwnerAccessIID);
        out.owner = query(out.ownerAccess.get(), unknownID);
        error = "channel_automation_exact_audio_send_slot_required";
        if (child != out.ownerAccess.get() || !vtable(out.owner.get(), image + sendPrimary) ||
            !ownerView(out.ownerAccess.get(), out.owner.get(), image, sendAccess) ||
            !automationMethodRvaV2(out.ownerAccess.get(), 6, image, sendIndexKey) ||
            !automationMethodRvaV2(out.owner.get(), 114, image, sendFormalDispatch)) return false;
        snprintf(mixerKey, sizeof(mixerKey), "Sends[%d]:volume", field.send);
    } else {
        uintptr_t panner = 0;
        error = "channel_automation_qualified_pan_x_provider_required";
        if (!memoryRead(uintptr_t(out.channelOwner.get()) + channelPanner, &panner, sizeof(panner)) ||
            !vtable(reinterpret_cast<void*>(panner), image + pannerPrimary)) return false;
        out.ownerAccess = query(reinterpret_cast<BridgeUnknown*>(panner), automationOwnerAccessIID);
        out.owner = query(out.ownerAccess.get(), unknownID);
        if (uintptr_t(out.owner.get()) != panner ||
            !ownerView(out.ownerAccess.get(), out.owner.get(), image, pannerAccess) ||
            !automationMethodRvaV2(out.channelOwner.get(), 0x368 / 8, image, channelMapControl) ||
            !automationMethodRvaV2(out.owner.get(), 0x368 / 8, image, pannerMapControl)) return false;
        // The host's original common-parameter mapping (used by the lane
        // collection) delegates 0x402 to this exact panner instance.
        int mappedKey = -1;
        BridgeUnknown* mappedOwner = nullptr;
        using Map = bool(*)(void*, int, int*, BridgeUnknown**);
        if (!slot<Map>(out.channelOwner.get(), 0x368 / 8)(out.channelOwner.get(), 0x402, &mappedKey, &mappedOwner) ||
            mappedOwner != out.owner.get() || uint32_t(mappedKey) != field.key) return false;
        strcpy_s(mixerKey, "panner:panX");
    }

    error = "channel_automation_formal_parameter_not_unique";
    if (field.family != ParameterFamily::Panner) {
        if (!automationMethodRvaV2(out.ownerAccess.get(), 5, image, automation1530::ownerCount)) return false;
        AutomationFormalSymbolReaderV9 reader{out.ownerAccess.get(), out.owner.get()};
        if (!exactFormalMember(reader, field)) return false;
    }
    error = "channel_automation_named_parameter_owner_mismatch";
    out.liveParameter.reset(parameterInScope(out.channel, mixerKey, nullptr, 0, nullptr));
    Ref ownerParameter(parameter(out.ownerAccess.get(), field.symbol));
    if (!out.liveParameter || ownerParameter.get() != out.liveParameter.get() ||
        uintptr_t(out.liveParameter.get()) != uintptr_t(out.owner.get()) + field.member + parameterInterface) return false;
    return stableProject(target) && pluginResolveChannel(channels, target.serial) == out.channel;
}

// Deploy 22: the owner -> collection walk visits the whole project tree; it dominated preview (5 walks) and
// inspect (2 walks). Inside ONE read-only stretch of one request -- the handler runs on the UI thread and pumps no
// messages there, so nothing else can restructure the project -- the walk result for the same project/owner/channel
// owner is reused. Everything else (parameter binding, owner/view RVAs, live named parameter, the lane lookup and its
// role/key checks, Read/Write flags, transport, the point frames and their agreement) is still re-read every time.
// The memo exists only inside a LaneWalkMemoScope; writes end it before anything is queued, so every capture after a
// queue or commit walks the project again.
struct LaneWalkMemo {
    bool enabled = false, valid = false;
    uintptr_t project = 0, owner = 0, channelOwner = 0;
    int family = -1;
    BridgeUnknown* collection = nullptr;
    BridgeUnknown* identity = nullptr;
    char relative[1024]{};
    unsigned walks = 0, reuses = 0;
    void clear() {
        if (collection) collection->release();
        if (identity) identity->release();
        collection = identity = nullptr;
        valid = false;
    }
};
static LaneWalkMemo laneWalkMemo;
static void endLaneWalkMemo() { laneWalkMemo.enabled = false; laneWalkMemo.clear(); suspendNativeRegionCache(); }
// Deploy 23: where a channel automation capture spends its time (measurement only; nothing is skipped).
struct ChannelCaptureTiming {
    double guards = 0, directory = 0, bind = 0, flags = 0, pointFrame = 0, transport = 0;
    unsigned captures = 0, freshChecks = 0;
    unsigned long long vq0 = 0, vqt0 = 0, vh0 = 0;
};
static ChannelCaptureTiming channelCaptureTiming;
struct PhaseTimer {
    double& slot; std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
    explicit PhaseTimer(double& s) : slot(s) {}
    ~PhaseTimer() { slot += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
};
static void emitChannelCaptureTiming(FILE* f) {
    const auto& t = channelCaptureTiming;
    LARGE_INTEGER q{}; QueryPerformanceFrequency(&q);
    const double vqMs = q.QuadPart ? double(nativeVirtualQueryTicks - t.vqt0) * 1000.0 / double(q.QuadPart) : 0;
    fprintf(f, ",\"capture_phase_ms\":{\"captures\":%u,\"fresh_checks\":%u,\"project_and_pending_guards\":%.3f,"
               "\"directory_acquire\":%.3f,\"bind_parameter_and_lane\":%.3f,\"read_write_flags_and_gain_law\":%.3f,"
               "\"point_frame\":%.3f,\"transport\":%.3f,\"virtual_queries\":%llu,\"virtual_query_cache_hits\":%llu,\"virtual_query_ms\":%.3f}",
            t.captures, t.freshChecks, t.guards, t.directory, t.bind, t.flags, t.pointFrame, t.transport,
            nativeVirtualQueryCount - t.vq0, nativeVirtualQueryHits - t.vh0, vqMs);
}
struct LaneWalkMemoScope {
    NativeRegionCacheScope regions;  // deploy 24: same read-only stretch; suspended by endLaneWalkMemo()
    LaneWalkMemoScope() { laneWalkMemo.clear(); laneWalkMemo.enabled = true; laneWalkMemo.walks = laneWalkMemo.reuses = 0;
        channelCaptureTiming = ChannelCaptureTiming{}; channelCaptureTiming.vq0 = nativeVirtualQueryCount;
        channelCaptureTiming.vqt0 = nativeVirtualQueryTicks; channelCaptureTiming.vh0 = nativeVirtualQueryHits; }
    ~LaneWalkMemoScope() { endLaneWalkMemo(); }
    LaneWalkMemoScope(const LaneWalkMemoScope&) = delete;
    LaneWalkMemoScope& operator=(const LaneWalkMemoScope&) = delete;
};
static Ref retained(BridgeUnknown* value) { if (value) value->addRef(); return Ref(value); }

static bool bindLane(const Scope& target, Binding& out, uintptr_t image, const char*& error) {
    auto& memo = laneWalkMemo;
    if (memo.enabled && memo.valid && memo.project == uintptr_t(out.project.get()) && memo.owner == uintptr_t(out.owner.get()) &&
        memo.channelOwner == uintptr_t(out.channelOwner.get()) && memo.family == int(target.parameter.family)) {
        out.collection = retained(memo.collection);
        out.collectionIdentity = retained(memo.identity);
        memcpy(out.relative, memo.relative, sizeof(out.relative));
        ++memo.reuses;
    } else {
    ++memo.walks;
    error = "channel_automation_project_tree_unavailable";
    Ref generic = query(out.project.get(), genericEventID);
    if (!generic) return false;
    error = "channel_automation_exact_owner_collection_not_found";
    if (target.parameter.family == ParameterFamily::Channel) {
        AutomationNativeOwnerSearchV2 direct;
        direct.targetCanonical = out.owner.get();
        automationWalkNativeOwnersV2(generic.get(), 0, image, direct);
        if (direct.failed || direct.truncated || direct.matches != 1 || !direct.collection) return false;
        out.collection.reset(direct.collection);
        direct.collection = nullptr;
        out.collectionIdentity = query(out.collection.get(), unknownID);
    } else {
        PluginOwnerCollectionScan nested;
        nested.target = out.owner.get();
        pluginOwnerCollectionWalk(generic.get(), 0, image, nested);
        if (!pluginOwnerCollectionComplete(nested) || nested.baseOwner != out.channelOwner.get() ||
            !nested.relativeIdentifier[0]) return false;
        out.collection.reset(nested.collection);
        out.collectionIdentity.reset(nested.canonicalCollection);
        nested.collection = nested.canonicalCollection = nullptr;
        memcpy(out.relative, nested.relativeIdentifier, sizeof(out.relative));
    }
    if (memo.enabled && out.collection && out.collectionIdentity) {
        memo.clear();
        memo.project = uintptr_t(out.project.get());
        memo.owner = uintptr_t(out.owner.get());
        memo.channelOwner = uintptr_t(out.channelOwner.get());
        memo.family = int(target.parameter.family);
        memo.collection = retained(out.collection.get()).release();
        memo.identity = retained(out.collectionIdentity.get()).release();
        memcpy(memo.relative, out.relative, sizeof(memo.relative));
        memo.valid = true;
    }
    }
    if (!out.collectionIdentity || !vtable(out.collection.get(), image + collectionAccess) ||
        !automationMethodRvaV2(out.collection.get(), 3, image, automation1530::collectionLookup)) return false;
    using Lookup = BridgeUnknown*(*)(void*, const char*, int, bool);
    BridgeUnknown* borrowed = slot<Lookup>(out.collection.get(), 3)(
        out.collection.get(), out.relative, int(target.parameter.key), false);
    if (!borrowed) return true;
    error = "channel_automation_lane_role_or_stored_key_mismatch";
    out.lane = query(borrowed, genericEventID);
    Ref lane = query(out.lane.get(), automationLaneIID);
    uint32_t storedKey = 0;
    return lane && automationLaneExactRole(out.lane.get(), lane.get()) &&
           memoryRead(uintptr_t(out.lane.get()) + genericLaneKey, &storedKey, sizeof(storedKey)) &&
           storedKey == target.parameter.key;
}

// build 54: cached read windows under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool bindUnguarded(void* channels, const Scope& target, Binding& out, uintptr_t image, const char*& error);
static bool bind(void* channels, const Scope& target, Binding& out, uintptr_t image, const char*& error) {
    bool ok = false; auto body = [&] { ok = bindUnguarded(channels, target, out, image, error); };
    if (!nativeGuardedWindow(body, "channel_automation_bind")) { error = "host_fault_during_cached_read_window_nothing_submitted"; return false; }
    return ok;
}
static bool bindUnguarded(void* channels, const Scope& target, Binding& out, uintptr_t image, const char*& error) {
    return bindParameter(channels, target, out, image, error) && bindLane(target, out, image, error);
}

static bool sameLane(const Binding& a, const Binding& b) {
    return a.project == b.project && a.channel == b.channel && a.channelOwner == b.channelOwner &&
           a.owner == b.owner && a.ownerAccess == b.ownerAccess && a.liveParameter == b.liveParameter &&
           a.collection == b.collection && a.collectionIdentity == b.collectionIdentity &&
           a.lane == b.lane && !strcmp(a.relative, b.relative);
}

static bool pointFrameUnguarded(const Scope& target, const Binding& binding, uintptr_t image, ApxFrame& out,
                       const char*& error, std::vector<BridgeUnknown*>* held);
static bool pointFrame(const Scope& target, const Binding& binding, uintptr_t image, ApxFrame& out,
                       const char*& error, std::vector<BridgeUnknown*>* held = nullptr) {
    bool ok = false; auto body = [&] { ok = pointFrameUnguarded(target, binding, image, out, error, held); };
    if (!nativeGuardedWindow(body, "channel_automation_point_frame")) { out.complete = false; error = "host_fault_during_cached_read_window_nothing_submitted"; return false; }
    return ok;
}
static bool pointFrameUnguarded(const Scope& target, const Binding& binding, uintptr_t image, ApxFrame& out,
                       const char*& error, std::vector<BridgeUnknown*>* held) {
    error = "channel_automation_typed_point_read_context_unavailable";
    if (!binding.lane || !apxPointNativeBinary(reinterpret_cast<const unsigned char*>(image))) return false;
    using Context = BridgeUnknown*(*)(void*, void*);
    Ref rootContext(slot<Context>(binding.project.get(), 16)(binding.project.get(), nullptr));
    Ref context(rootContext ? slot<Context>(rootContext.get(), 3)(rootContext.get(), binding.lane.get()) : nullptr);
    const auto timeKey = context ? automationSecondsContextKey(context.get(), image) : std::string{};
    if (timeKey.empty()) return false;
    out = {};
    out.project = target.root;
    out.owner = uintptr_t(binding.owner.get());
    out.collection = uintptr_t(binding.collection.get());
    out.lane = uintptr_t(binding.lane.get());
    out.nativeKey = int(target.parameter.key);
    out.secondsKey = timeKey;
    auto iterator = slot<BridgeUnknown*(*)(void*)>(binding.lane.get(), 28)(binding.lane.get());
    const bool read = !iterator || apxCollectPointRows(iterator, context.get(), image, out.rows, held,
                                                       [](const ApxRow&) { return true; }, &error);
    if (!read) return false;
    out.complete = automationSecondsContextKey(context.get(), image) == timeKey;
    error = out.complete ? nullptr : "channel_automation_point_time_context_changed";
    return out.complete;
}

static void inspect(FILE* f, void* channels, const char* argument, bool dispatcherThread) {
    Scope target;
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    if (!parseScope(argument, target)) { controlError(f, "channel_automation_exact_scope_and_supported_parameter_key_required"); return; }
    if (!dispatcherThread || !automationLaneProfileVerified() || !binary(image, memoryRead)) {
        controlError(f, "channel_automation_pinned_dispatch_thread_profile_required");
        return;
    }
    const char* error = nullptr;
    LaneWalkMemoScope walkMemo;
    Binding first, fresh;
    if (!bind(channels, target, first, image, error)) {
        controlError(f, error);
        return;
    }
    ApxFrame baseline, current;
    const char* pointsError = nullptr;
    const bool baselineRead = first.lane && pointFrame(target, first, image, baseline, pointsError);
    if (!bind(channels, target, fresh, image, error) || !sameLane(first, fresh) || !stableProject(target)) {
        controlError(f, "channel_automation_binding_changed_during_observation");
        return;
    }
    const bool currentRead = baselineRead && pointFrame(target, fresh, image, current, pointsError);
    const bool pointsComplete = currentRead && apxFrameEqual(baseline, current);
    if (!stableProject(target) || pluginResolveChannel(channels, target.serial) != fresh.channel) {
        controlError(f, "channel_automation_scope_changed_during_points_read");
        return;
    }
    fprintf(f, "\"ok\":true,\"read_only_project\":true,\"mutation_submitted\":false,"
               "\"parameter_key\":\"%s\",\"formal_symbol\":\"%s\",\"formal_native_key\":%u,"
               "\"send_slot\":", target.parameterKey, target.parameter.symbol, target.parameter.key);
    if (target.parameter.send >= 0) fprintf(f, "%d", target.parameter.send); else fputs("null", f);
    fprintf(f, ",\"owner\":\"%llx\",\"collection\":\"%llx\",\"lane_present\":%s,\"lane\":",
            static_cast<unsigned long long>(uintptr_t(fresh.owner.get())),
            static_cast<unsigned long long>(uintptr_t(fresh.collection.get())),
            fresh.lane ? "true" : "false");
    if (fresh.lane) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(uintptr_t(fresh.lane.get())));
    else fputs("null", f);
    fprintf(f, ",\"points_complete\":%s,\"time_unit\":", pointsComplete ? "true" : "false");
    jsonString(f, pointsComplete ? "project_canonical_seconds" : nullptr);
    fputs(",\"value_unit\":", f);
    jsonString(f, pointsComplete ? "native_float_value" : nullptr);
    fputs(",\"points\":", f);
    if (pointsComplete) apxEmitRows(f, current);
    else fputs("null", f);
    fputs(",\"points_error\":", f);
    jsonString(f, pointsComplete || !fresh.lane ? nullptr :
               (pointsError ? pointsError : "channel_automation_point_frame_changed_during_observation"));
    emitChannelCaptureTiming(f);
    fprintf(f, ",\"lane_owner_walks\":%u,\"lane_owner_walks_reused\":%u}", laneWalkMemo.walks, laneWalkMemo.reuses);
}

} // namespace p0_channel_automation
