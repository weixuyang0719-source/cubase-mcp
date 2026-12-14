#pragma once
// Build 55 (Round 22 HIGH, quit crash of build 53 at CodexMultiBridge.dll+0x586953): every `->release()` the bridge makes
// on a host reference goes through this gate (BridgeUnknown::release is a non-virtual front for vtable slot 2,
// releaseRaw). Root cause: a pending receipt of a CLOSED project kept references whose host objects Cubase had already
// freed; the bridge-stop cleanup released them (vtable pointer 0 -> access violation).
//   * abandon: while bridgeHostRefPolicy().stopped (bridge stop / quit) or inside a BridgeHostAbandonScope on THIS thread
//     (receipts of a closed project), a release is NOT forwarded to the host: the reference is abandoned (counted).
//   * otherwise the release is forwarded under an access-violation guard.
// Build 56:
//   * R93: a guarded fault is never silent. It is counted with the faulting object, the code address and the reason in
//     force, and `faultEpoch` moves; the request wrapper (prepare_multi_bridge.py) then adds a
//     "host_reference_release_fault" member to that request's reply and taints the bridge (the 54.1 rule: a fault in
//     host code blocks writes until Cubase restarts; reads stay allowed). `status` carries the counters.
//   * R95: the abandon depth is per thread (a release on another bridge thread is never abandoned by the UI thread's
//     scope); `stopped` and the counters are atomic.
//   * R94: BridgeHostAbandonScope takes an `active` flag, so a caller abandons only when the project is really gone.
// Requires <windows.h> (GetExceptionCode) and a BridgeUnknown declared with releaseRaw() as slot 2.
#include <atomic>
#include <cstdio>
#include <string>
struct BridgeHostRefPolicy {
    std::atomic<bool> stopped{false};
    std::atomic<unsigned long long> abandoned{0}, forwarded{0}, guardedFaults{0}, faultEpoch{0}, lastReportedFaultEpoch{0};
    std::atomic<uintptr_t> lastFaultObject{0}, lastFaultAddress{0};
    std::atomic<const char*> lastFaultReason{nullptr};
    std::atomic<const char*> lastReason{nullptr};
    void reset() {
        stopped = false; abandoned = 0; forwarded = 0; guardedFaults = 0; faultEpoch = 0; lastReportedFaultEpoch = 0;
        lastFaultObject = 0; lastFaultAddress = 0; lastFaultReason = nullptr; lastReason = nullptr;
    }
};
static BridgeHostRefPolicy& bridgeHostRefPolicy() { static BridgeHostRefPolicy p; return p; }
static int& bridgeHostAbandonDepth() { static thread_local int depth = 0; return depth; }
static const char*& bridgeHostAbandonReason() { static thread_local const char* why = nullptr; return why; }
static int bridgeHostFaultFilter(EXCEPTION_POINTERS* x, uintptr_t* address) {
    if (!x || !x->ExceptionRecord || x->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    *address = (uintptr_t)x->ExceptionRecord->ExceptionAddress;
    return EXCEPTION_EXECUTE_HANDLER;
}
static uint32_t bridgeHostReleaseGuarded(BridgeUnknown* p) {
    uintptr_t address = 0;
    __try { return p->releaseRaw(); }
    __except (bridgeHostFaultFilter(GetExceptionInformation(), &address)) {
        auto& s = bridgeHostRefPolicy();
        s.lastFaultObject = (uintptr_t)p; s.lastFaultAddress = address;
        s.lastFaultReason = bridgeHostAbandonReason() ? bridgeHostAbandonReason() : "release_forwarded_project_open";
        ++s.guardedFaults; ++s.faultEpoch;
        return 0;
    }
}
inline uint32_t BridgeUnknown::release() {
    auto& p = bridgeHostRefPolicy();
    if (p.stopped.load() || bridgeHostAbandonDepth() > 0) { ++p.abandoned; return 0; }
    ++p.forwarded;
    return bridgeHostReleaseGuarded(this);
}
struct BridgeHostAbandonScope {
    const char* previous; bool active;
    explicit BridgeHostAbandonScope(const char* why, bool on = true) : previous(bridgeHostAbandonReason()), active(on) {
        if (!active) return;
        ++bridgeHostAbandonDepth(); bridgeHostAbandonReason() = why; bridgeHostRefPolicy().lastReason = why;
    }
    ~BridgeHostAbandonScope() { if (!active) return; --bridgeHostAbandonDepth(); bridgeHostAbandonReason() = previous; }
    BridgeHostAbandonScope(const BridgeHostAbandonScope&) = delete;
    BridgeHostAbandonScope& operator=(const BridgeHostAbandonScope&) = delete;
};
// R94: is this project root still in a complete, fresh open-project list? Installed by bridge-runtime-d30.inc; null or
// unreadable -> false (the caller then abandons, the safe side).
static bool (*&bridgeHostRootOpenHook())(uintptr_t) { static bool (*h)(uintptr_t) = nullptr; return h; }
// The status members (R93): counters of the gate.
static std::string bridgeHostRefStatusMember() {
    auto& s = bridgeHostRefPolicy(); char b[512];
    snprintf(b, sizeof b, ",\"host_reference_gate\":{\"stopped\":%s,\"forwarded\":%llu,\"abandoned\":%llu,\"guarded_faults\":%llu,"
             "\"last_fault_object\":\"%llx\",\"last_fault_address\":\"%llx\",\"last_fault_reason\":\"%s\"}",
             s.stopped.load() ? "true" : "false", s.forwarded.load(), s.abandoned.load(), s.guardedFaults.load(),
             (unsigned long long)s.lastFaultObject.load(), (unsigned long long)s.lastFaultAddress.load(),
             s.lastFaultReason.load() ? s.lastFaultReason.load() : "");
    return b;
}
// The reply member of a request during which (or since last reported, R100) a guarded release faulted (R93).
static std::string bridgeHostRefFaultMember(unsigned long long epochBefore) {
    auto& s = bridgeHostRefPolicy();
    const unsigned long long now = s.faultEpoch.load();
    const unsigned long long prev = s.lastReportedFaultEpoch.load();
    const unsigned long long base = prev < epochBefore ? prev : epochBefore;
    if (now <= base) return std::string();
    unsigned long long cur = prev;
    while (cur < now && !s.lastReportedFaultEpoch.compare_exchange_weak(cur, now)) {}
    const unsigned long long inReq = now > epochBefore ? now - epochBefore : 0;
    const unsigned long long between = epochBefore > prev ? epochBefore - prev : 0;
    char b[640];
    const uintptr_t image = (uintptr_t)GetModuleHandleW(nullptr), address = s.lastFaultAddress.load();
    snprintf(b, sizeof b, ",\"host_reference_release_fault\":{\"faults_in_this_request\":%llu,\"faults_between_requests\":%llu,\"object\":\"%llx\",\"code_address\":\"%llx\","
             "\"code_rva_in_host\":\"%llx\",\"reason\":\"%s\",\"writes_blocked_until_cubase_restarts\":true,\"reads_allowed\":true}",
             inReq, between, (unsigned long long)s.lastFaultObject.load(), (unsigned long long)address,
             (unsigned long long)(address > image ? address - image : 0), s.lastFaultReason.load() ? s.lastFaultReason.load() : "");
    return b;
}
