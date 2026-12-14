#include "p0_transport_core.hpp"
#include "p0_transport_profiles.hpp"

namespace p0_transport {

constexpr uintptr_t componentSlot = 0x77274e0;
constexpr uintptr_t apiTable = 0x6252b70;
constexpr uintptr_t timeTable = 0x624c230;
constexpr uintptr_t storedTimeTable = 0x624b780;
constexpr uintptr_t componentTable = 0x607c380;

constexpr uintptr_t transportApi = 0x2c0;
constexpr uintptr_t recordParameter = 0x3e0;
constexpr uintptr_t cycleParameter = 0x4a0;
constexpr uintptr_t punchLinkParameter = 0x1ad8;
constexpr uintptr_t positionModel = 0x2010;
constexpr uintptr_t leftModel = 0x2198;
constexpr uintptr_t rightModel = 0x2258;
constexpr uintptr_t punchInModel = 0x23f8;
constexpr uintptr_t punchOutModel = 0x24b8;
constexpr uintptr_t locatorBlock = 0x2d49;
constexpr uintptr_t boundEngine = 0x30c8;
constexpr uintptr_t alternateEngine = 0x30e0;
constexpr uintptr_t timeValue = 0x80;
constexpr uintptr_t timeDescriptor = 0x98;
constexpr uintptr_t timeBounds = 0xb0;

struct Limits { double first = 0; double last = 0; };
struct NativeState {
    Snapshot values;
    Limits position, left, right, punchIn, punchOut;
    uintptr_t transport = 0;
};

template<class Value>
static bool read(uintptr_t address, Value& out) {
    return address && nativeWindowContextRead(address, &out, sizeof(out));
}

static bool pointer(uintptr_t address, uintptr_t expected) {
    uintptr_t actual = 0;
    return read(address, actual) && actual == expected;
}

static bool checkParameter(uintptr_t image, uintptr_t object) {
    // The bool property is an embedded native value with an exact simple bit getter.
    return pointer(object, image + parameterTable)
        && pointer(image + parameterTable + 0xe0, image + parameterBitGetter);
}

static bool bounds(uintptr_t image, uintptr_t model, Limits& limits) {
    // The installed ctor sets an embedded time and min/max in that time's unit.
    // Restrict this candidate to the exact native seconds descriptor.
    uint32_t kind = 0;
    double scale = 0;
    if (!pointer(model, image + timeTable) || !pointer(model + timeValue, image + storedTimeTable)
            || !read(model + timeDescriptor, kind) || kind != 1
            || !read(model + timeDescriptor + 8, scale) || scale != 1.0
            || !read(model + timeBounds, limits)) {
        return false;
    }
    return std::isfinite(limits.first) && std::isfinite(limits.last) && limits.first <= limits.last;
}

static bool readState(uintptr_t image, NativeState& state) {
    // Reuse the 57f1 singleton and its verified API and record roles.
    const char* error = nullptr;
    auto api = checkedNativeTransport(&error);
    if (!api) return false;
    const auto main = reinterpret_cast<uintptr_t>(api) - transportApi;
    if (!pointer(image + transportSlot, main) || !pointer(main, image + mainTable)
        || !pointer(main + transportApi, image + apiTable)
        || !checkParameter(image, main + recordParameter)
        || !checkParameter(image, main + cycleParameter)
        || !checkParameter(image, main + punchLinkParameter)) {
        return false;
    }
    if (!bounds(image, main + positionModel, state.position) ||
        !bounds(image, main + leftModel, state.left) ||
        !bounds(image, main + rightModel, state.right) ||
        !bounds(image, main + punchInModel, state.punchIn) ||
        !bounds(image, main + punchOutModel, state.punchOut)) {
        return false;
    }

    using Flag = bool (*)(void*);
    using Time = double (*)(void*);
    using Parameter = int (*)(void*);
    state.transport = main;
    auto& values = state.values;
    values.playing = slot<Flag>(api, 5)(api);
    values.recording = slot<Flag>(api, 7)(api);
    values.cycle = slot<Flag>(api, 16)(api);
    void* punchLink = reinterpret_cast<void*>(main + punchLinkParameter);
    values.punchLinked = slot<Parameter>(punchLink, 0xe0 / 8)(punchLink) != 0;
    values.position = slot<Time>(api, 8)(api);
    values.left = slot<Time>(api, 13)(api);
    values.right = slot<Time>(api, 14)(api);
    values.punchIn = slot<Time>(api, 17)(api);
    values.punchOut = slot<Time>(api, 21)(api);
    return std::isfinite(values.position) && std::isfinite(values.left) && std::isfinite(values.right)
        && std::isfinite(values.punchIn) && std::isfinite(values.punchOut)
        && pointer(image + transportSlot, main);
}

struct Scope {
    NativeProjectActivationRuntime runtime;
    project_activation_candidate::Snapshot baseline;

    bool begin(const Request& request) {
        if (request.pid != runtime.pid() || GetCurrentThreadId() != bridgeThread || !bridgeThread) return false;
        baseline = runtime.snapshot();
        return baseline.available && !baseline.busy && !baseline.blocked && baseline.activeRoot == request.root
            && runtime.brokerRoot() == request.root && runtime.brokerAvailable()
            && runtime.pin(baseline.manager, request.root, request.root) && current();
    }

    bool current() {
        const auto now = runtime.snapshot();
        return nativeActivationSameRegistry(baseline, now)
            && runtime.brokerRoot() == baseline.activeRoot && runtime.brokerAvailable();
    }
};

static bool inBounds(double value, const Limits& limits) {
    return value >= limits.first && value <= limits.last;
}

static bool eligible(uintptr_t image, const NativeState& state, uintptr_t& engine) {
    // Stock initialization binds +0x30c8 to the normal app transport service.
    // Alternate synchronization and blocked location branches are outside this candidate.
    uintptr_t component = 0;
    unsigned char blocked = 0;
    return read(state.transport + locatorBlock, blocked) && !blocked
        && pointer(state.transport + alternateEngine, 0)
        && read(image + componentSlot, component) && pointer(component, image + componentTable)
        && read(component + 0x40, engine) && engine && pointer(state.transport + boundEngine, engine);
}

static bool imageMethod(uintptr_t object, uintptr_t offset, uintptr_t& method) {
    uintptr_t table = 0;
    MEMORY_BASIC_INFORMATION region{};
    if (!read(object, table) || !table || !read(table + offset, method) ||
        !VirtualQuery(reinterpret_cast<void*>(method), &region, sizeof(region)) ||
        region.State != MEM_COMMIT || region.Type != MEM_IMAGE ||
        (region.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
        return false;
    }
    const auto protection = region.Protect & 0xff;
    return protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ || protection == PAGE_EXECUTE_WRITECOPY;
}

// Deploy 32: engineStopped() (engine +0x50 state getter == 0) removed with the stopped-transport requirement.

static bool separatePunchPoints(uintptr_t image) {
    // Stock locator apply queries this capability before copying cycle points to punch.
    // Use the same value query after the native provider is already published and cached.
    const uintptr_t wrapper = image + 0x77b80f0;
    uintptr_t provider = 0;
    uintptr_t query = 0;
    if (!pointer(image + 0x77b80e8, wrapper) || !pointer(wrapper, image + 0x65912a0)
        || !read(wrapper + 0x18, provider) || !imageMethod(provider, 0x10, query)) {
        return false;
    }
    struct LiteralView { const char* data; size_t size; };
    const LiteralView feature{reinterpret_cast<const char*>(image + 0x60e9300), 21};
    return reinterpret_cast<bool (*)(const LiteralView*)>(image + 0x44fc750)(&feature);
}

static void write(const NativeState& state, const Request& request, Action action) {
    void* api = reinterpret_cast<void*>(state.transport + transportApi);
    if (action == Action::Position) {
        slot<void (*)(void*, double)>(api, 9)(api, request.first);
    } else {
        // The native wrapper applies both targets at once with its navigate flag false.
        slot<void (*)(void*, double, double)>(api, 12)(api, request.first, request.second);
    }
}

static const char* jsonBool(bool value) { return value ? "true" : "false"; }

static void emitSnapshot(FILE* f, const Snapshot* state, bool includeMetronome = false) {
    if (!state) {
        fputs("null", f);
        return;
    }
    fprintf(f, "{\"position_seconds\":%.17g,\"left_seconds\":%.17g,\"right_seconds\":%.17g,"
        "\"punch_in_seconds\":%.17g,\"punch_out_seconds\":%.17g,\"punch_linked_to_cycle\":%s,"
        "\"playing\":%s,\"recording\":%s,\"cycle_enabled\":%s",
        state->position, state->left, state->right, state->punchIn, state->punchOut,
        jsonBool(state->punchLinked), jsonBool(state->playing), jsonBool(state->recording), jsonBool(state->cycle));
    if (includeMetronome) {
        fputs(",\"metronome_enabled\":", f);
        fputs(state->metronomeEnabled ? jsonBool(*state->metronomeEnabled) : "null", f);
    }
    fputc('}', f);
}

static void result(FILE* f, bool ok, bool submitted, Action action, const char* error,
                   const Snapshot* before = nullptr, const Snapshot* after = nullptr) {
    const bool changed = before && after && !sameSnapshot(*before, *after);
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"submitted\":%s,\"verified\":%s,\"readback_observed\":%s,",
        jsonBool(ok), jsonBool(action == Action::Inspect), jsonBool(submitted), jsonBool(ok), jsonBool(after != nullptr));
    if (action != Action::Inspect) fprintf(f, "\"effect_verified\":%s,", jsonBool(ok));
    fputs("\"changed\":", f);
    fputs(before && after ? jsonBool(changed) : "null", f);
    fputs(",\"before\":", f);
    emitSnapshot(f, before);
    fputs(",\"after\":", f);
    emitSnapshot(f, after, action == Action::Inspect);
    fputs(",\"error\":", f);
    if (error) jsonString(f, error); else fputs("null", f);
    fputc('}', f);
}

static void run(FILE* f, const char* wire, Action action, const double* stoppedAt = nullptr) {
    Request request;
    if (!wire || !parse(wire, action, request)) {
        result(f, false, false, action, "invalid_scoped_transport_request");
        return;
    }
    Scope scope;
    if (!profile(scope.runtime.image) || !scope.begin(request)) {
        result(f, false, false, action, "transport_profile_or_active_project_changed");
        return;
    }
    NativeState before;
    if (!readState(scope.runtime.image, before) || !scope.current()) {
        result(f, false, false, action, "native_transport_seconds_state_unavailable");
        return;
    }
    if (action == Action::Inspect) {
        before.values.metronomeEnabled = readMetronomeEnabled(scope.runtime.image, before.transport);
        if (!scope.current()) {
            result(f, false, false, action, "transport_active_project_changed_during_inspect");
            return;
        }
        result(f, true, false, action, nullptr, nullptr, &before.values);
        return;
    }
    const auto image = scope.runtime.image;
    if (action == Action::Locators && needsSeparatePunchPoints(before.values, request) && !separatePunchPoints(image)) {
        result(f, false, false, action, "unlinked_punch_points_cannot_be_preserved", &before.values);
        return;
    }
    uintptr_t engine = 0;
    uintptr_t currentEngine = 0;
    NativeState gate;
    if (!eligible(image, before, engine)
        || !readState(image, gate) || gate.transport != before.transport
        || !sameSnapshot(before.values, gate.values) || !scope.current()
        || !eligible(image, gate, currentEngine) || engine != currentEngine
        || !scope.current()) {
        // Deploy 32: the stopped-engine requirement is removed (no crash evidence); listed for a live test.
        result(f, false, false, action, "transport_local_owner_or_state_changed", &before.values);
        return;
    }
    // Optional only for the automatic Stop -> Move -> Resume fallback.
    // Ordinary direct moves, including moves during playback, are unaffected.
    if (stoppedAt && (gate.values.playing || gate.values.recording || gate.values.position != *stoppedAt)) {
        result(f, false, false, action, "transport_changed_after_stop", &before.values);
        return;
    }
    const bool withinLimits = action == Action::Position ? inBounds(request.first, gate.position)
        : inBounds(request.first, gate.left) && inBounds(request.second, gate.right);
    if (!withinLimits) {
        result(f, false, false, action, "transport_seconds_outside_native_bounds", &before.values);
        return;
    }
    if (requested(gate.values, request, action)) {
        result(f, true, false, action, nullptr, &before.values, &gate.values);
        return;
    }
    if (action == Action::Locators && gate.values.punchLinked &&
            (!inBounds(request.first, gate.punchIn) || !inBounds(request.second, gate.punchOut))) {
        result(f, false, false, action, "linked_punch_seconds_outside_native_bounds", &before.values);
        return;
    }
    write(gate, request, action);

    NativeState after;
    NativeState check;
    const bool observed = scope.current() && readState(image, after) && after.transport == gate.transport
        && readState(image, check) && check.transport == after.transport
        && sameSnapshot(after.values, check.values) && scope.current();
    const bool exact = observed && eligible(image, after, currentEngine) && engine == currentEngine
        && verified(before.values, after.values, request, action);
    result(f, exact, true, action, exact ? nullptr : "transport_effect_unverified_inspect_current_state",
        &before.values, observed ? &after.values : nullptr);
}

}  // namespace p0_transport
