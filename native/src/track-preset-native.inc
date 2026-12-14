#pragma once
#include "track-preset-job.hpp"

// D91. MediaBay supplies the data; the native command receives no filename.
// Run through the application's own UI message loop, after publishing the job.
// This keeps modal progress/plug-in dialogs independent of the bridge request.
namespace track_preset_native {
using namespace track_preset_job;
static Job current;
// The service reference can run a nested message loop when released, even
// after execute() has recorded its terminal result. Keep this slot reserved.
static bool inCallback = false;
static HWND queuedWindow = nullptr;
static bool reserved() { return inCallback || current.busy(); }
// A nested UI loop can call terminate while the command still owns host
// references. Keep the broker, ledgers and plug-in references until it unwinds.
static bool deferStop() {
    if (inCallback) return true;
    if (current.phase == Phase::Queued) {
        finishError(current, "track_preset_bridge_stopped_before_dispatch");
        const HWND h = std::exchange(queuedWindow, nullptr);
        if (h) DestroyWindow(h);
    }
    return false;
}
static void leaveCallback(HWND h) {
    queuedWindow = nullptr;
    DestroyWindow(h);
    inCallback = false;
    if (bridgeStopping) stopBridge();
}
// Called at the entry to writeSnapshot, before transport and receipt bookkeeping.
// During a nested modal loop only the matching job query can enter from that lane.
static void busyFields(FILE* f) {
    fprintf(f, "\"ok\":false,\"busy\":true,\"error\":\"track_preset_job_in_flight\","
               "\"job_id\":%llu,\"state\":\"%s\",\"executed\":false,\"write_attempted\":false,"
               "\"mutation_submitted\":false,\"outcome\":\"not_submitted\"}",
            current.id, inCallback ? "running" : name(current.phase));
}
static bool busyReply(FILE* f, Id requestId) {
    if (!reserved()) return false;
    fprintf(f, "{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,",
            requestId, GetCurrentProcessId(), GetCurrentThreadId());
    busyFields(f);
    return true;
}
// The UI lane also pumps while a host dialog is open. Only gate bridge-issued
// mutations. The previous host-fault gate remains in force for every request.
static const auto previousUiGate = p2_ui::uiTaintGate();
static bool uiGate(FILE* f, const char* op) {
    if (previousUiGate && previousUiGate(f,op)) return true;
    if (!reserved() || bridge_transaction::registryReadOnlyOp(op)) return false;
    busyFields(f);
    return true;
}
static const bool installedUiGate = (p2_ui::uiTaintGate() = &uiGate, true);
static bool faulted() {
    auto& policy = bridgeHostRefPolicy();
    return bridgeStopping || policy.stopped.load() || bridge_transaction::tainted() || bridge_edit::fault().any ||
           policy.faultEpoch.load() > policy.lastReportedFaultEpoch.load();
}
static bool sameProject(uintptr_t expected) {
    auto* p = currentProjectOwned();
    if (!p) return false;
    const bool same = uintptr_t(p) == expected;
    p->release();
    return same;
}
static const char* windowReady(HWND hwnd) {
    if (!plugin_file_drop::ownVisibleTopLevel(hwnd) || GetWindowThreadProcessId(hwnd, nullptr) != bridgeThread ||
        GetActiveWindow() != hwnd || IsIconic(hwnd) || !IsWindowEnabled(hwnd)) return "track_preset_window_not_active";
    const HWND focus = GetFocus();
    if (focus && GetAncestor(focus, GA_ROOT) != hwnd) return "track_preset_focus_changed";
    if (plugin_file_drop::disabledVisibleRoots()) return "host_or_plugin_modal_dialog_up_write_refused";
    return nullptr;
}
static const char* checkOpen(uintptr_t b) {
    // Do not assume Open MediaBay is idempotent on an already open window.
    if (!nativeWindowContextBinary(b)) return "native_window_manager_binary_unverified";
    native_window_context::Result rows;
    if (!native_window_context::acquire(b, nativeWindowContextRead, rows))
        return rows.error ? rows.error : "native_window_list_unavailable";
    for (unsigned i = 0; i < rows.count; ++i) {
        uintptr_t primary = 0;
        if (!nativeMediaBrowserPrimary(b, rows.rows[i].owner, nativeWindowContextRead, primary)) continue;
        NativePlatformDescriptor d;
        if (!rows.rows[i].platform || !readNativePlatformDescriptor(b, rows.rows[i].platform, nativeWindowContextRead, d))
            return "existing_media_browser_identity_uncertain";
        if (d.hwnd && IsWindowVisible(HWND(d.hwnd))) return "media_browser_already_open";
    }
    return nullptr;
}
static const char* checkSelected(uintptr_t b, const Request& r) {
    uintptr_t owner = 0, window = 0;
    const char* why = nullptr;
    if (!nativeMediaBrowserOwner(b, r.pid, r.hwnd, owner, window, why))
        return why ? why : "native_MediaBrowser_owner_unavailable";
    // Same exact IFPath role and balanced lifetime as inspect_media_browser_selected_path.
    // There is no use of client-supplied addresses as pointers or dispatch targets.
    struct Held {
        BridgeUnknown* p = nullptr;
        ~Held() { if (p) p->release(); }
    } held;
    auto acquire = [&](uintptr_t medium) -> uintptr_t {
        if (medium != r.medium) return 0;
        using Get = void*(*)(void*);
        const auto iface = uintptr_t(((Get)(b + 0x44c04a0))((void*)medium));
        if (iface < 0x10 || !media_browser_selected_path::exactPathRole(b, iface, nativeWindowContextRead)) return 0;
        auto* primary = (BridgeUnknown*)(iface - 0x10);
        if (!held.p) { primary->addRef(); held.p = primary; }
        return primary == held.p ? iface : 0;
    };
    const auto s = media_browser_selected_path::inspect(b, owner, nativeWindowContextRead, acquire);
    if (s.selection.count == 1 && s.selection.medium != r.medium) return "track_preset_selected_medium_changed";
    if (!s.ok || !s.stable || !s.parts.absolute || s.selection.count != 1 || s.selection.medium != r.medium)
        return s.error ? s.error : "track_preset_single_native_selection_required";
    if (media_browser_search::hex(s.canonical) != r.path) return "track_preset_selected_path_changed";
    uintptr_t again = 0, w = 0;
    if (!nativeMediaBrowserOwner(b, r.pid, r.hwnd, again, w, why) || again != owner || w != window)
        return "track_preset_media_browser_changed";
    return nullptr;
}
struct Host {
    BridgeUnknown* commands = nullptr;
    ~Host() { if (commands) commands->release(); }
    const char* check(const Request& r, uintptr_t active) {
        if (bridgeStopping || GetCurrentThreadId() != bridgeThread || GetCurrentProcessId() != r.pid || !liveBroker)
            return "track_preset_host_changed";
        if (bridgeBusy || p2_ui::deferred.state == 1 || p2_ui::deferred.state == 2 ||
            pendingDispatchBusy() || bridge_edit::txr().on || collectNativeActivationPending().any())
            return "another_host_operation_in_flight";
        if (faulted()) return "track_preset_prior_host_fault";
        if (auto error = windowReady(HWND(active))) return error;
        if (!sameProject(r.root)) return "expected_active_project_root_mismatch";
        const auto b = uintptr_t(GetModuleHandleW(nullptr));
        if (auto error = r.action == Action::Open ? checkOpen(b) : checkSelected(b, r)) return error;
        if (!sameProject(r.root)) return "expected_active_project_root_mismatch";
        if (faulted()) return "track_preset_prior_host_fault";
        return windowReady(HWND(active));
    }
    const char* service() {
        using Lookup = Result(*)(void*, const unsigned char*, void**);
        if (!liveBroker || slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID, (void**)&commands) != OK || !commands)
            return "command_service_unavailable";
        return nullptr;
    }
    using Command = Result(*)(void*, const char*, const char*);
    int state(const char* category, const char* verb) { return int(slot<Command>(commands, 8)(commands, category, verb)); }
    int run(const char* category, const char* verb) { return int(slot<Command>(commands, 7)(commands, category, verb)); }
};
static constexpr UINT runMessage = WM_APP + 0x6c;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m != runMessage) return DefWindowProcW(h,m,w,l);
    if (h != queuedWindow || inCallback || current.id != Id(w) || current.phase != Phase::Queued) return 0;
    inCallback = true;
    const auto hostFaults = nativeWindowLastFault.hostCount;
    try {
        auto body = [&] { Host host; execute(current, Id(w), host); };
        if (!nativeGuardedWindow(body, "track_preset_native")) {
            if (nativeWindowLastFault.hostCount != hostFaults || current.attempted) bridge_transaction::tainted() = true;
            finishError(current, current.attempted ? "track_preset_command_interrupted_do_not_replay"
                                                  : "track_preset_context_read_interrupted");
        }
    } catch (...) {
        if (current.attempted) bridge_transaction::tainted() = true;
        finishError(current, current.attempted ? "track_preset_command_exception_do_not_replay"
                                              : "track_preset_context_exception");
    }
    leaveCallback(h);
    return 0;
}
static bool post(Id id) {
    HMODULE bridgeModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&proc), &bridgeModule)) return false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = bridgeModule;
    wc.lpszClassName = L"CodexMultiBridgeTrackPreset";
    if (!RegisterClassExW(&wc)) {
        WNDCLASSEXW existing{};
        existing.cbSize = sizeof(existing);
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS || !GetClassInfoExW(bridgeModule, wc.lpszClassName, &existing) ||
            existing.lpfnWndProc != proc) return false;
    }
    const HWND h = CreateWindowExW(0,wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,bridgeModule,nullptr);
    if (!h) return false;
    queuedWindow = h;
    if (!bridgeStopping && PostMessageW(h,runMessage,WPARAM(id),0)) return true;
    queuedWindow = nullptr;
    DestroyWindow(h);
    return false;
}
static void emit(FILE* f, bool read) {
    const auto& j = current;
    fprintf(f,"\"ok\":true,\"read_only\":%s,\"job_id\":%llu,\"action\":\"%s\",\"state\":\"%s\","
              "\"category\":\"Media\",\"command\":\"%s\",\"dispatch_attempted\":%s,\"native_result\":",
            read ? "true" : "false", j.id, j.request.action == Action::Open ? "open" : "create",
            inCallback ? "running" : name(j.phase), command(j.request.action), j.attempted ? "true" : "false");
    if (!inCallback && j.resultKnown) fprintf(f,"%d",j.result); else fputs("null",f);
    fputs(",\"native_command_state_before\":",f);
    if (j.stateKnown) fprintf(f,"%d",j.commandState); else fputs("null",f);
    fputs(",\"automatic_retry_allowed\":false,\"effect_verified\":false,\"verified_live\":false,\"error\":",f);
    if (!inCallback && j.error) jsonString(f,j.error); else fputs("null",f);
    fputc('}',f);
}
static void query(FILE* f, const char* arg) {
    if (!inspect(arg, GetCurrentProcessId(), current)) { controlError(f,"track_preset_job_identity_mismatch"); return; }
    emit(f, true);
}
static void begin(FILE* f, Id id, const char* arg) {
    if (inCallback) { controlError(f, "track_preset_job_in_flight"); return; }
    if (GetCurrentThreadId() != bridgeThread || bridge_edit::txr().on || bridge_edit::itemDepth()) {
        controlError(f, "track_preset_needs_standalone_host_ui_request"); return;
    }
    Request r;
    if (!parse(arg,r) || (r.action == Action::Create && !mediaBrowserExpectedPathHex(r.path))) {
        controlError(f,"track_preset_open_or_exact_selected_local_trackpreset_required"); return;
    }
    if (auto error = submit(current,id,std::move(r),GetCurrentProcessId(),uintptr_t(GetActiveWindow()),post)) {
        controlError(f,error); return;
    }
    emit(f, false);
}
}
