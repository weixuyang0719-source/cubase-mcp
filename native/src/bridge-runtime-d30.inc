#pragma once
// Deploy 30 mailbox runtime. Included LAST among the components (needs plugin-file-drop-operation.inc for the
// ownership rule); bridgeTick / startBridge / stopBridge (template) call into it through generator patches.
//
// (1) Per-reply timing. Every reply that closes a JSON object gets a "timing" member:
//       request_file_written_utc_us  last-write time of bridge-request.txt (FILETIME, UTC microseconds since 1970)
//       request_seen_*               the tick that opened the request file and accepted the id
//       exec_start_* / exec_end_*    around writeSnapshot (the handler)
//       *_qpc_us                     QueryPerformanceCounter in microseconds: the same clock as Python's
//                                    time.perf_counter_ns() on Windows (both read QPC), so Python can subtract directly
//       *_utc_us                     GetSystemTimePreciseAsFileTime, comparable with time.time_ns()
//       pickup                       "timer" (50 ms thread timer) or "event" (named-event wake-up, below)
//       previous_publish_*           when the PREVIOUS reply was renamed into bridge-response.json (this reply's own
//                                    publish happens after it is written; it is reported in the next one)
// (2) Event pickup (opt-in by the client, timer stays the fallback): the bridge creates two auto-reset events,
//       Local\CodexMultiBridge.<pid>.Request   the client SETS it after writing bridge-request.txt
//       Local\CodexMultiBridge.<pid>.Response  the bridge SETS it after publishing bridge-response.json
//     A waiter thread posts one message to a bridge-owned message-only window on the host UI thread; its window
//     procedure runs the same bridgeTick the timer runs (never while a handler is active). Posted messages are
//     dispatched ahead of WM_TIMER and also inside modal loops. Kill switch: a file bridge-event-pickup.off in the
//     mailbox directory at bridge start.
// (3) Modal guard (see bridgeModalGuard below).
#include <io.h>
#include "archive_slot.hpp"

static void CALLBACK bridgeTick(HWND, UINT, UINT_PTR, DWORD);

namespace bridge_timing {
static LARGE_INTEGER frequency{};
static unsigned long long qpcUs() { LARGE_INTEGER n{}; QueryPerformanceCounter(&n); if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency); return frequency.QuadPart ? (unsigned long long)(n.QuadPart / frequency.QuadPart * 1000000ull + (n.QuadPart % frequency.QuadPart) * 1000000ull / frequency.QuadPart) : 0ull; }
static unsigned long long unixUs(const FILETIME& ft) { ULARGE_INTEGER v{}; v.LowPart = ft.dwLowDateTime; v.HighPart = ft.dwHighDateTime; return v.QuadPart > 116444736000000000ull ? (v.QuadPart - 116444736000000000ull) / 10ull : 0ull; }
static unsigned long long utcUs() { FILETIME ft{}; GetSystemTimePreciseAsFileTime(&ft); return unixUs(ft); }
static unsigned long long writtenUtc = 0, seenQpc = 0, seenUtc = 0, startQpc = 0, startUtc = 0, endQpc = 0, endUtc = 0;
static unsigned long long lastPublishQpc = 0, lastPublishUtc = 0, lastPublishId = 0;
static bool pickupByEvent = false, requestByEvent = false, eventsAvailable = false;
// D79. One optional yield BEFORE accepting a request. This is a scheduling hint,
// never evidence that the person changed a particular parameter.
static unsigned queuedHint = 0, acceptedHint = 0;
static bool gestureAtPickup = false;
static bool dragging() {
    return GetCapture() && ((GetKeyState(VK_LBUTTON) | GetKeyState(VK_RBUTTON) | GetKeyState(VK_MBUTTON)) & 0x8000);
}
// D107. Account the complete outer pickup separately from the handler.
// Only report completed callbacks, excluding re-entrant ticks. Gaps exclude
// our previous callback's work. They include normal timer intervals, scheduling,
// and unrelated host work. They are NOT a measure of UI freezes.
struct PollWindow {
 unsigned long long count=0, peak=0, total=0, gap=0, gapEnd=0;
};
static PollWindow between, atAcceptance;
static unsigned long long lastExit=0,previousCallback=0,previousTail=0,acceptedTail=0,acceptedCallback=0;
static unsigned callbackDepth=0;
struct TickScope {
 const bool outer;
 const unsigned long long entered;
 bool tookRequest=false;
 TickScope():outer(callbackDepth++==0),entered(outer?qpcUs():0) {
  if(outer&&lastExit&&entered>lastExit&&entered-lastExit>between.gap){
   between.gap=entered-lastExit;between.gapEnd=entered;
  }
 }
 void accept(){
  if(!outer)return;
  tookRequest=true;atAcceptance=between;between={};
  acceptedTail=previousTail;acceptedCallback=previousCallback;
 }
 ~TickScope(){
  --callbackDepth;
  if(!outer)return;
  const auto now=qpcUs();
  const auto dt=now>=entered?now-entered:0;
  lastExit=now;
  if(tookRequest){
   previousCallback=dt;previousTail=endQpc>=entered&&endQpc<=now?now-endQpc:0;
  }else{
   ++between.count;between.total+=dt;
   if(dt>between.peak)between.peak=dt;
  }
 }
};
// D105. Let Cubase dispatch its own input during a gesture. This is before
// reservation on BOTH pickup paths. Do not hold an op, object, file, lease,
// project selection or receipt. Never pump a nested message loop. The next
// ordinary poll re-reads the current request. Time-sensitive commands bypass.
struct GestureBudget {
 unsigned long long key=0,first=0,acceptedWait=0;
 unsigned attempts=0,acceptedYields=0;
 static bool timely(const char*op){
  if(!op||!*op)return true;
  for(auto prefix:{"transport_","set_transport_","inspect_transport_","inspect_native_transport_",
                   "cancel_","poll_","stop_","release_","retain_","inspect_receipt_",
                   "inspect_native_project_activation_gate","status","ui_","dispatch_command:"}){
    if(!strncmp(op,prefix,strlen(prefix)))return true;
  }
  return false;
 }
 bool defer(unsigned long long id,const char*op,unsigned long long now,bool gesture,bool poll){
  if(key!=id){key=id;first=now;attempts=0;}
  if(!poll||!now||!gesture||timely(op)||now<first||now-first>=150000ull||attempts>=4)return false;
  ++attempts;return true;
 }
 void accept(unsigned long long now){
  acceptedYields=attempts;acceptedWait=attempts&&now>=first?now-first:0;
  key=first=0;attempts=0;
 }
};
static GestureBudget gestureBudget;
// Called by bridgeTick when it accepts a request id (values measured when the file was opened).
static void accepted(unsigned long long written, unsigned long long sq, unsigned long long su) {
    gestureBudget.accept(sq);
    writtenUtc = written; seenQpc = sq; seenUtc = su; requestByEvent = pickupByEvent;
    acceptedHint = queuedHint; queuedHint = 0; gestureAtPickup = dragging();
}
static void start() { startQpc = qpcUs(); startUtc = utcUs(); }
static void end() { endQpc = qpcUs(); endUtc = utcUs(); }
static void published(unsigned long long id) { lastPublishQpc = qpcUs(); lastPublishUtc = utcUs(); lastPublishId = id; }
// Deploy 31: the post-handler path, measured per phase and reported in the NEXT reply (this reply is already closed):
//   stage = archive byte copy, rename = MoveFileEx into bridge-response.json, archive = flush + write-through rename +
//   prune (now AFTER the response event), selfcheck = structure check (now after publish, on the published file).
static unsigned long long lastStageUs = 0, lastRenameUs = 0, lastArchiveUs = 0, lastSelfCheckUs = 0, lastCloseToPublishUs = 0;
static bool lastBackground=false;
static unsigned long long lastQueueUs=0;
static unsigned long long previousCommitUs=0;
static bool previousCommitFailed=false;
static void phases(unsigned long long stage, unsigned long long rename, unsigned long long archive, unsigned long long selfcheck) {
    previousCommitUs=pendingReply.postJournalUs();previousCommitFailed=pendingReply.postJournalFailed();
    lastBackground=pendingReply.archive().background; lastQueueUs=pendingReply.archive().queueUs;
    lastStageUs = stage; lastRenameUs = rename; lastArchiveUs = archive; lastSelfCheckUs = selfcheck;
    lastCloseToPublishUs = lastPublishQpc > endQpc && endQpc ? lastPublishQpc - endQpc : 0;
}
// Reads the reply written so far (the caller's position is restored): does it already name "build_id"?
static bool replyHasBuildId(FILE* out) {
    static const char key[] = "\"build_id\":";
    const long pos = ftell(out);
    if (pos <= 0 || fflush(out) || fseek(out, 0, SEEK_SET)) return false;
    bool found = false; size_t matched = 0;
    // Private update stream. Scan in blocks, retaining prefix matches at
    // boundaries, and restore the exact append offset even on a short read.
    char bytes[1024];
    long remaining = pos;
    while (remaining > 0 && !found) {
        const size_t want = remaining < long(sizeof(bytes)) ? size_t(remaining) : sizeof(bytes);
        const size_t count = fread(bytes, 1, want, out);
        if (!count) break;
        remaining -= long(count);
        for (size_t i = 0; i < count && i < sizeof(bytes); ++i) {
            const char c = bytes[i];
            matched = c == key[matched] ? matched + 1 : (c == key[0] ? 1 : 0);
            if (matched == sizeof(key) - 1) { found = true; break; }
        }
    }
    fseek(out, pos, SEEK_SET);
    return found;
}
static void append(FILE* out) {
    const char* breakdown=native_phases::active.field(lastRequest);
    if(*breakdown)fputs(breakdown,out);
    const char* wal=volume_wal::writer.receipt(lastRequest);if(*wal)fputs(wal,out);
    fprintf(out, ",\"timing\":{\"request_file_written_utc_us\":%llu,\"request_seen_qpc_us\":%llu,\"request_seen_utc_us\":%llu,\"exec_start_qpc_us\":%llu,\"exec_start_utc_us\":%llu,"
                 "\"exec_end_qpc_us\":%llu,\"exec_end_utc_us\":%llu,\"pickup\":\"%s\",\"timer_interval_ms\":50,\"event_pickup_available\":%s,"
                 "\"yield_for_ui\":%u,\"gesture_active\":%s,\"gesture_yields\":%u,\"gesture_wait_us\":%llu,\"previous_journal_us\":%llu,\"previous_journal_failed\":%s,\"previous_publish_id\":%llu,\"previous_publish_qpc_us\":%llu,\"previous_publish_utc_us\":%llu,"
                 "\"previous_exec_end_to_publish_us\":%llu,\"previous_archive_stage_us\":%llu,\"previous_rename_us\":%llu,\"previous_archive_after_publish_us\":%llu,\"previous_selfcheck_after_publish_us\":%llu,\"previous_archive_background\":%s,\"previous_archive_queue_us\":%llu,\"idle_ticks\":%llu,\"idle_max_us\":%llu,\"idle_total_us\":%llu,\"outside_tick_max_us\":%llu,\"outside_tick_end_qpc_us\":%llu,\"previous_callback_us\":%llu,\"previous_tail_us\":%llu}",
            writtenUtc, seenQpc, seenUtc, startQpc, startUtc, endQpc, endUtc, requestByEvent ? "event" : "timer", eventsAvailable ? "true" : "false",
            acceptedHint, (gestureAtPickup || dragging()) ? "true" : "false", gestureBudget.acceptedYields, gestureBudget.acceptedWait, previousCommitUs, previousCommitFailed?"true":"false",
            lastPublishId, lastPublishQpc, lastPublishUtc, lastCloseToPublishUs, lastStageUs, lastRenameUs, lastArchiveUs, lastSelfCheckUs, lastBackground?"true":"false", lastQueueUs, atAcceptance.count, atAcceptance.peak, atAcceptance.total, atAcceptance.gap, atAcceptance.gapEnd, acceptedCallback, acceptedTail);
    // Deploy 34: build id and THIS reply's archive path in every reply, so an auditor need not wait for the archive.
#ifdef MIXER_SCENE_BUILD_ID
    // Build 56 (coordinator item 2, duplicate keys): status and four mixer/routing reads write build_id themselves; the
    // member is appended only when the reply does not already carry one (each key once).
    if (!replyHasBuildId(out)) fputs(",\"build_id\":\"" MIXER_SCENE_BUILD_ID "\"", out);
#endif
    {
        wchar_t archive[1200]{};
        swprintf_s(archive, L"%lsbridge-results\\p%lu-t%lu-r%llu.json", bridgeDir, GetCurrentProcessId(), GetCurrentThreadId(), lastRequest);
        char utf8[3600]{};
        if (WideCharToMultiByte(CP_UTF8, 0, archive, -1, utf8, sizeof(utf8), nullptr, nullptr) > 0) { fputs(",\"archive_path\":", out); jsonString(out, utf8); }
    }
}
}  // namespace bridge_timing

namespace d98_archive { static unsigned long long paintClock(); }
namespace bridge_event_pickup {
static HANDLE requestEvent = nullptr, responseEvent = nullptr, stopEvent = nullptr, thread = nullptr;
static HWND window = nullptr;
static const UINT wakeMessage = WM_APP + 0x5b;
// Posted wakes outrank queued user input/paint. Return to the normal Cubase
// loop instead of pumping messages inside a handler. The ordinary 50 ms poll
// remains available. No operation, receipt, or host pointer is parked here.
static const UINT_PTR yieldTimer = 0xd079;
static unsigned pendingUi() {
    const WORD pending = HIWORD(GetQueueStatus(QS_KEY | QS_MOUSEBUTTON | QS_PAINT | QS_MOUSEMOVE));
    if (pending & (QS_KEY | QS_MOUSEBUTTON)) return 1;
    if ((pending & QS_MOUSEMOVE) && bridge_timing::dragging()) return 2;
    const auto paintBase=d98_archive::paintClock();
    if ((pending & QS_PAINT) && paintBase && bridge_timing::qpcUs() - paintBase < 12000ull) return 3;
    return 0;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    const bool resume = m == WM_TIMER && w == yieldTimer;
    if (resume) {
        KillTimer(h, yieldTimer);
        if (!bridge_timing::queuedHint) return 0; // periodic poll already picked it up
        if (bridgeBusy || bridgeStopping) {
            bridge_timing::queuedHint = 0; // original owner or normal poll continues
            return 0;
        }
    }
    if (m == wakeMessage || resume) {
        if (!resume && bridge_timing::queuedHint) return 0; // duplicate wake, do not skip or extend the yield
        if (!resume && !bridgeBusy && !bridgeStopping) {
            const unsigned hint = pendingUi();
            if (hint && SetTimer(h, yieldTimer, USER_TIMER_MINIMUM, nullptr)) {
                bridge_timing::queuedHint = hint;
                return 0;
            }
        }
        if (!bridgeBusy && !bridgeStopping) { bridge_timing::pickupByEvent = true; bridgeTick(nullptr, 0, 0, 0); bridge_timing::pickupByEvent = false; }
        if (!bridgeBusy) bridge_timing::queuedHint = 0;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI waiter(void*) {
    HANDLE handles[2] = {stopEvent, requestEvent};
    for (;;) {
        const DWORD r = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (r != WAIT_OBJECT_0 + 1) return 0;
        const HWND target = window;
        if (target) PostMessageW(target, wakeMessage, 0, 0);
    }
}
static void start() {
    wchar_t off[1024]{}; swprintf_s(off, L"%lsbridge-event-pickup.off", bridgeDir);
    if (GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES) { logEvent("bridge.event_pickup_disabled_by_file"); return; }
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&proc, &self);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = proc; wc.hInstance = self; wc.lpszClassName = L"CodexMultiBridgeEventPickup";
    RegisterClassExW(&wc);
    window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
    wchar_t name[96]{};
    swprintf_s(name, L"Local\\CodexMultiBridge.%lu.Request", GetCurrentProcessId()); requestEvent = CreateEventW(nullptr, FALSE, FALSE, name);
    swprintf_s(name, L"Local\\CodexMultiBridge.%lu.Response", GetCurrentProcessId()); responseEvent = CreateEventW(nullptr, FALSE, FALSE, name);
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (window && requestEvent && responseEvent && stopEvent) thread = CreateThread(nullptr, 0, waiter, nullptr, 0, nullptr);
    bridge_timing::eventsAvailable = thread != nullptr;
    logEvent("bridge.event_pickup", thread ? 0 : 1);
}
static void signalResponse() { if (responseEvent) SetEvent(responseEvent); }
static void stop() {
    if (stopEvent) SetEvent(stopEvent);
    if (thread) { WaitForSingleObject(thread, 2000); CloseHandle(thread); thread = nullptr; }
    if (window) { KillTimer(window, yieldTimer); DestroyWindow(window); window = nullptr; }
    bridge_timing::queuedHint = 0;
    for (HANDLE* h : {&requestEvent, &responseEvent, &stopEvent}) if (*h) { CloseHandle(*h); *h = nullptr; }
    bridge_timing::eventsAvailable = false;
}
}  // namespace bridge_event_pickup
// D98: only the UI owns bridge diagnostics and consumes completed publications.
// This runs after the independent phrase tick and before accepting a new id.
namespace d98_archive {
static BridgeArchiveSlot slot;
static unsigned long long paintClock() {
    return slot.paintClock(bridge_timing::lastPublishQpc);
}
static bool collect() {
    unsigned long long id=0;
    if (!slot.collect(pendingReply,id)) return false;
    if (!id) return true;
    if (pendingReply.pending()) {
        if (pendingReply.attempts()==1) {
            bridgeReplySelfCheck(slot.temp(),bridgeTimedOp);
            logEvent("bridge.reply_publish_failed",(int)pendingReply.error());
            bridgePublicationLog("publish_failed",id,pendingReply.attempts(),(int)pendingReply.error());
        }
        // Wait for a new UI tick. A held reader must not create a retry loop.
        return false;
    }
    bridge_timing::lastPublishId=id;
    bridge_timing::lastPublishQpc=slot.publishedAt();
    bridge_timing::lastPublishUtc=slot.publishedUtc();
    const bool retry=pendingReply.attempts()>1;
    const auto start=bridge_timing::qpcUs();
    if (!retry) bridgeReplySelfCheck(slot.output(),bridgeTimedOp);
    bridge_timing::phases(pendingReply.stageUs(),pendingReply.renameUs(),pendingReply.archiveUs(),
                          retry?0:bridge_timing::qpcUs()-start);
    if (retry) logEvent("bridge.reply_publish_recovered",(int)pendingReply.attempts());
    bridgePublicationLog(retry?"published_recovered":"published",id,pendingReply.attempts(),0);
    return !retry; // same yield after a recovered publication as D97
}
static void start() {
    if (!bridge_timing::eventsAvailable ||
        !slot.start(bridge_event_pickup::requestEvent,bridge_event_pickup::responseEvent))
        logEvent("bridge.archive_synchronous");
}
static void stop() {
    slot.shutdown();
    collect();
}
}



// ---- (3) modal guard -------------------------------------------------------------------------------------------------
// While ANY visible top-level window of this process is disabled (what every host or plug-in modal loop does to its
// owner), every operation that is not on the allow-list below is refused before it touches the host:
// write_attempted=false. Allowed: pure reads (inspect_/observe_/list_/query_/preview_/plan_/... prefixes), receipt
// bookkeeping (retain_/release_/acknowledge_/settle_), and the operations that ANSWER dialogs. Reads that call into a
// plug-in are refused too (a plug-in inside its own modal loop must not be re-entered). Kill switch: a file
// bridge-modal-guard.off in the mailbox directory (checked per request).
namespace bridge_modal_guard {
static bool starts(const char* op, const char* p) { return !strncmp(op, p, strlen(p)); }
static bool allowed(const char* op) {
    static const char* const pluginReads[] = {"inspect_plugin_parameter_values:", "inspect_plugin_program_lists:", "inspect_plugin_parameters:",
        "inspect_mixer_parameter_display_values:", "inspect_mixer_parameter_plain_values:", "inspect_mixer_parameter_options:",
        "inspect_mixer_parameter_normalized_samples:", "inspect_plugin_drop_targets", "inspect_strip_acquired_controller_state"};
    for (auto* p : pluginReads) if (starts(op, p)) return false;
    static const char* const readPrefixes[] = {"inspect", "observe_", "list_", "query_", "probe_", "preview_", "plan_", "describe", "dump_", "poll_",
        "status", "transport_status", "arranger_census", "logical_preset_census", "nudge_census", "control_room_paths", "control_room_read",
        "host_object_status", "host_object_drain", "convert_automation_volume_values"};
    for (auto* p : readPrefixes) if (starts(op, p)) return true;
    static const char* const bookkeeping[] = {"retain_", "release_", "acknowledge_", "settle_"};
    for (auto* p : bookkeeping) if (starts(op, p)) return true;
    static const char* const answers[] = {"set_host_control", "press_host_control", "renew_host_dialog_lease", "cancel_semantic_", "accept_semantic_audio_import_options_dialog",
        "set_semantic_audio_import_options_values", "close_semantic_parameter_window", "logical_preset_confirm", "quantize_confirm", "dismiss_plugin_dialog",
        "cancel_headless_audio_export"};
    for (auto* p : answers) if (starts(op, p)) return true;
    // The semantic dialog drivers (mixdown export range / file name / trigger, repeat binding, import options) act ON
    // the open modal dialog by design.
    static const char* const dialogDrivers[] = {"apply_semantic_", "set_semantic_", "trigger_semantic_", "test_semantic_"};
    for (auto* p : dialogDrivers) if (starts(op, p)) return true;
    // instrument_preset_state: only the read and the session-free release.
    if (starts(op, "instrument_preset_state:action=inspect:") || starts(op, "instrument_preset_state:action=settle:")) return true;
    return false;
}
}  // namespace bridge_modal_guard
static bool bridgeModalGuard(FILE* f, const char* op) {
    if (bridge_modal_guard::allowed(op)) return false;
    const int disabled = plugin_file_drop::disabledVisibleRoots();
    if (!disabled) return false;
    wchar_t off[1024]{}; swprintf_s(off, L"%lsbridge-modal-guard.off", bridgeDir);
    if (GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES) return false;
    fprintf(f, "\"ok\":false,\"executed\":false,\"write_attempted\":false,\"mutation_submitted\":false,\"refusal_stage\":\"modal_guard_before_dispatch\",\"disabled_visible_windows\":%d,\"modal_windows\":[", disabled);
    // The enabled visible windows while others are disabled = the modal ones (same rule as ui_windows likely_modal).
    int n = 0;
    for (HWND h : plugin_file_drop::visibleRoots()) {
        if (!IsWindowEnabled(h) || n >= 8) continue;
        HWND owner = GetWindow(h, GW_OWNER);
        if (!owner || IsWindowEnabled(owner)) continue;
        wchar_t title[256]{}, cls[96]{}; GetWindowTextW(h, title, 256); GetClassNameW(h, cls, 96);
        fprintf(f, "%s{\"window\":\"%llx\",\"ownership\":\"%s\",\"title\":", n ? "," : "", (unsigned long long)uintptr_t(h),
                plugin_file_drop_native::ownershipName(plugin_file_drop_native::classify(h)));
        plugin_file_drop_native::emitWidePath(f, title);
        fputs(",\"class\":", f); plugin_file_drop_native::emitWidePath(f, cls);
        fputc('}', f); ++n;
    }
    fputs("],\"next\":\"answer the dialog (inspect_host_dialogs / inspect_plugin_windows, press_host_control_handle, dismiss_plugin_dialog, ui_ lane) or ask the user, then retry\",\"error\":\"host_or_plugin_modal_dialog_up_write_refused\"}", f);
    return true;
}

// Deploy 34: transaction + registered-parameter probe (dispatched from writeSnapshot).
#include "bridge-edit-ambient.hpp"
#include "bridge-receipt-retire.inc"   // Deploy 37 (H3)
#include "bridge-transaction.inc"
// Build 41 (live d38 A): closed-project receipt release (bridge-receipt-ledger.hpp), driven from the writeSnapshot
// wrapper generated by prepare_multi_bridge.py. Host reads are SEH-guarded; a fault disables the ledger (no release).
#include "bridge-receipt-ledger.hpp"
static uintptr_t bridgeLedgerCurrentRootRaw(){if(!liveBroker)return 0;BridgeUnknown*p=currentProjectOwned();uintptr_t r=(uintptr_t)p;if(p)p->release();return r;}
static uintptr_t bridgeLedgerCurrentRoot(){__try{return bridgeLedgerCurrentRootRaw();}__except(EXCEPTION_EXECUTE_HANDLER){bridge_receipt_ledger::state().disabled=true;return 0;}}
static bool bridgeLedgerOpenRoots(std::vector<uintptr_t>& roots, uintptr_t& active){auto s=project_activation_candidate::acquire((uintptr_t)GetModuleHandleW(nullptr),nativeWindowContextRead);if(!s.available||s.busy)return false;roots.clear();for(int i=0;i<s.count;++i)roots.push_back(s.rows[i].root);active=s.activeRoot;return true;}
static bool bridgeClosedProjectRetire(const char* kind,unsigned long long id);   // build 55: bridge-receipt-abandon.inc
// build 56 (R94): is a project root still open (complete fresh list)? Used to release, not abandon, on a project switch.
static bool bridgeHostRootStillOpenRaw(uintptr_t root){std::vector<uintptr_t> roots;uintptr_t active=0;if(!bridgeLedgerOpenRoots(roots,active))return false;for(auto r:roots)if(r==root)return true;return false;}
static bool bridgeHostRootStillOpen(uintptr_t root){__try{return bridgeHostRootStillOpenRaw(root);}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
static const bool kLedgerHooked=(bridge_receipt_ledger::currentRootHook()=&bridgeLedgerCurrentRoot,bridge_receipt_ledger::openRootsHook()=&bridgeLedgerOpenRoots,bridge_receipt_ledger::closedRetireHook()=&bridgeClosedProjectRetire,bridgeHostRootOpenHook()=&bridgeHostRootStillOpen,true);
static size_t bridgeLedgerSweepRaw(){return bridge_receipt_ledger::sweep();}
static size_t bridgeLedgerSweep(){__try{return bridgeLedgerSweepRaw();}__except(EXCEPTION_EXECUTE_HANDLER){bridge_receipt_ledger::state().disabled=true;return 0;}}
static bool bridgeLedgerPendingRaw(bridge_edit::PendingList* out){return bridge_edit::pendingHook()&&bridge_edit::pendingHook()(*out);}
static bool bridgeLedgerPending(bridge_edit::PendingList* out){__try{return bridgeLedgerPendingRaw(out);}__except(EXCEPTION_EXECUTE_HANDLER){bridge_receipt_ledger::state().disabled=true;return false;}}
// READ ONLY: the ledger rows and the last releases (inspect_receipt_ledger).
static void inspectReceiptLedger(FILE* f){auto& s=bridge_receipt_ledger::state();fprintf(f,"\"ok\":true,\"read_only\":true,\"disabled\":%s,\"sweeps\":%llu,\"skipped_unreadable\":%llu,\"rows\":[",s.disabled?"true":"false",s.sweeps,s.skippedUnreadable);for(size_t i=0;i<s.rows.size();++i){fprintf(f,"%s{\"kind\":",i?",":"");jsonString(f,s.rows[i].kind.c_str());fprintf(f,",\"receipt_id\":%llu,\"project_root\":\"%llx\"}",s.rows[i].id,(unsigned long long)s.rows[i].root);}fputs("],\"released\":[",f);for(size_t i=0;i<s.released.size();++i){fprintf(f,"%s{\"kind\":",i?",":"");jsonString(f,s.released[i].kind.c_str());fprintf(f,",\"receipt_id\":%llu,\"closed_project_root\":\"%llx\",\"retired\":%s}",s.released[i].id,(unsigned long long)s.released[i].root,s.released[i].retired?"true":"false");}fputs("]}",f);}
// Build 39 (P2): the UI lane (p2_ui_layer_native.inc, served every tick outside writeSnapshot) honours the taint too.
static const bool kUiTaintGateInstalled = (p2_ui::uiTaintGate() = [](FILE* f, const char* op) {
    if (!bridge_transaction::taintRefuses(op)) return false;
    bridge_transaction::taintReply(f);
    return true;
}, true);
// Deploy 35: the host primitives behind transaction undo=single (one project-history entry per transaction).
#include "bridge-undo-fold-host.inc"
// Deploy 36: the shared mode-1 edit aggregate behind undo_mode=shared.
#include "bridge-edit-ambient-host.inc"
