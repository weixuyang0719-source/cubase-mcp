#pragma once
// Instrument parameter edit gesture that also handles plug-ins whose controller readback is
// DEFERRED to the processor.
//
// Why: Synapse Audio DUNE 3 (VST2-derived wrapper SynapseVst3PlugIn::ControllerWithUI) stores
// IEditController::setParamNormalized in the SDK Parameter object (EditController::getParameterObject
// -> Parameter::setNormalized) but answers getParamNormalized from the synth engine
// (AudioEffect::getParameter). The engine only changes when the processor receives the host's
// parameter change, i.e. after IComponentHandler::performEdit. The original gesture read the
// controller right after setParamNormalized (still the old value), forwarded THAT value through
// performEdit, so the host never received the requested value and every write was restored.
//
// Contract kept from stripStandardGesture (Immediate mode is byte-for-byte the same sequence and
// the same verification): begin -> setParamNormalized -> read accepted -> performEdit -> end -> read.
// Deferred mode is entered ONLY when the readback after setParamNormalized is exactly the readback
// before it (the controller did not move at all). Then performEdit carries the requested value and
// the controller is polled (bounded) until it reads the requested value continuously for a stable
// window. Success is never assumed: no stable matching readback -> error, caller restores.
#include <cmath>
#include <cstdint>

namespace instrument_parameter_deferred {

struct Settle {
    unsigned timeoutMs = 1000;  // total bounded wait for the processor-backed readback
    unsigned intervalMs = 5;    // pause between reads
    unsigned stableMs = 50;     // the value must read back unchanged for this long
};

enum class Mode { None = 0, Immediate = 1, Deferred = 2 };

inline const char* modeName(Mode m) {
    return m == Mode::Immediate ? "immediate" : m == Mode::Deferred ? "deferred_processor_readback" : "none";
}

struct Result {
    int32_t begin = -1, set = -1, perform = -1, end = -1;
    double pre = NAN, accepted = NAN, performed = NAN, after = NAN;
    bool notificationAttempted = false, controllerVerified = false, settled = false;
    Mode mode = Mode::None;
    unsigned waitedMs = 0, polls = 0;
    const char* error = nullptr;
};

inline bool unitValue(double v) { return std::isfinite(v) && v >= 0 && v <= 1; }
// Tolerance of a float32-backed engine readback (the wire value is itself a float32).
static constexpr double deferredTolerance = 1e-6;

// Polls ops.get(id) until it reads `target` (within tol) for cfg.stableMs without interruption,
// or cfg.timeoutMs elapses. `last` receives the final reading.
template <class Ops>
bool settle(Ops& ops, uint32_t id, double target, double tol, const Settle& cfg, Result& r, double& last) {
    const uint64_t start = ops.nowMs();
    bool matching = false;
    uint64_t matchedAt = 0;
    for (;;) {
        const double v = ops.get(id);
        const uint64_t now = ops.nowMs();
        ++r.polls;
        last = v;
        r.waitedMs = static_cast<unsigned>(now - start);
        if (!unitValue(v)) return false;
        if (std::fabs(v - target) <= tol) {
            if (!matching) { matching = true; matchedAt = now; }
            if (now - matchedAt >= cfg.stableMs) return true;
        } else {
            matching = false;
        }
        if (now - start >= cfg.timeoutMs) return false;
        ops.sleepMs(cfg.intervalMs);
    }
}

// Ops: int32_t begin(id), set(id,v), perform(id,v), end(id); double get(id); void sleepMs(ms); uint64_t nowMs().
// forceSettle: also require a stable settled readback in Immediate mode (used for a compensation that
// follows a deferred attempt, whose earlier performEdit may still be queued for the processor).
template <class Ops>
Result gesture(Ops& ops, uint32_t id, double value, const Settle& cfg = Settle{}, bool forceSettle = false) {
    Result r;
    r.pre = ops.get(id);
    r.begin = ops.begin(id);
    if (r.begin != 0) { r.error = "strip_begin_edit_failed"; return r; }
    r.set = ops.set(id, value);
    r.accepted = ops.get(id);
    if (r.set != 0) r.error = "strip_controller_set_failed";
    else if (!unitValue(r.accepted)) r.error = "strip_accepted_value_invalid";
    else {
        if (std::fabs(r.accepted - value) > 1e-7 && unitValue(r.pre) && r.accepted == r.pre) {
            r.mode = Mode::Deferred;
            r.performed = value;
        } else {
            r.mode = Mode::Immediate;
            r.performed = r.accepted;
        }
        r.notificationAttempted = true;
        r.perform = ops.perform(id, r.performed);
        if (r.perform != 0) r.error = "strip_perform_edit_failed";
    }
    r.end = ops.end(id);
    if (r.end != 0 && !r.error) r.error = "strip_end_edit_failed";
    if (!r.error && (r.mode == Mode::Deferred || forceSettle)) {
        double last = NAN;
        r.settled = settle(ops, id, value, r.mode == Mode::Deferred ? deferredTolerance : 1e-7, cfg, r, last);
        r.after = last;
        r.controllerVerified = r.set == 0 && r.settled &&
                               (r.mode == Mode::Deferred || (std::fabs(r.accepted - value) <= 1e-7 && r.after == r.accepted));
        if (!r.controllerVerified) r.error = r.mode == Mode::Deferred ? "deferred_controller_readback_not_settled"
                                                                      : "strip_controller_readback_unverified";
        return r;
    }
    r.after = ops.get(id);
    r.controllerVerified = r.set == 0 && std::isfinite(r.accepted) && std::fabs(r.accepted - value) <= 1e-7 && r.after == r.accepted;
    if (!r.controllerVerified && !r.error) r.error = "strip_controller_readback_unverified";
    return r;
}

}  // namespace instrument_parameter_deferred
