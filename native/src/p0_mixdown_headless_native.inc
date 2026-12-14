#pragma once
// RE-P0-02 headless Audio Mixdown (Ticket 4): start_headless_audio_export, poll_headless_audio_export,
// cancel_headless_audio_export.
//
// Stock chain (Cubase 15.0.30.287, pinned in p0_mixdown_headless_profile.hpp):
//   iface = 0x1fd6db0()                                   AudioExport object, interface at +0x10
//   iface->vt[3] = 0x1fd6eb0(iface, fmt, rate, formatId)  setSettings (format record id: 2/3/5)
//   iface->vt[4] = 0x1fd6ef0(iface, dest, VSTChannel, startSeconds, lengthSeconds)
//     builds a PAudioExport controller on its own stack, asks `dest` for file name (vt[0x30]) and
//     directory (vt[0x38]), binds the one VSTChannel, sets range params 0xe/0xf in canonical seconds
//     (descriptor 0x75eefc8), runs 0x1fb9cc0(ctrl, 1) and reports stock AudioExportWasCanceled (param
//     0x1e == 1, predicate 0x1fb3ba0) via return 0. The lower renderer also feeds ordinary false to
//     that parameter through 0x1fcd9f9 and 0x1fbd672, so it cannot certify a consumed stop.
// The run is SYNCHRONOUS on the calling (bridge/UI) thread and its controller is a stack local of
// 0x1fd6ef0. An observer can sample the scoped export state without entering the host thread.
// The stack controller cannot receive a cancel request from the bridge while this call runs.
// Completion is never inferred from the return value: the product WAV is independently parsed and hashed.
#include <intrin.h>
#include "p0_mixdown_headless_wire.hpp"
#include "p0_mixdown_headless_profile.hpp"
#include "p0_mixdown_active_status.hpp"

namespace p0_mixdown_headless {
namespace mw = p0_mixdown_headless_wire;
namespace mprof = p0_mixdown_headless_profile;
namespace life = p0_project_lifecycle;
using p0_mixdown_active_status::ScopedStatus;

constexpr uintptr_t factoryRva = 0x1fd6db0, setSettingsRva = 0x1fd6eb0, exportRva = 0x1fd6ef0;
constexpr uintptr_t interfaceVtableRva = 0x5fc73b8, fobjectIidRva = 0x7794438, vstChannelNameRva = 0x5f16670;
constexpr uintptr_t rateListRva = 0x1ecb080;
constexpr size_t formatBytes = 0x4c;

using State = mw::TerminalState;
static const char* stateName(State s) { return s == State::Completed ? "completed" : "failed"; }

struct Product {
    bool exists = false, readable = false;
    uint64_t size = 0;
    char sha256[65]{};
    mw::WaveFacts wave;
};

struct Job {
    unsigned long long id = 0;
    uintptr_t root = 0;
    std::wstring target;
    unsigned rate = 0, bits = 0, serial = 0;
    bool floatFormat = false;
    double start = 0, length = 0;
    int32_t nativeResult = 0;
    unsigned nameCalls = 0, directoryCalls = 0, formatCalls = 0;
    ULONGLONG startedMs = 0, finishedMs = 0;
    Product atFinish;
    State state = State::Failed;
    bool statusObservable = false;
    const char* failure = nullptr;
    int wantPath = -1, pathBefore = -1, pathAfter = -1;
    bool pathApplied = false;
    const char* pathError = nullptr;
};
static std::vector<Job> jobs;
static unsigned long long nextJob = 1;

static Product readProduct(const std::wstring& path) {
    Product p;
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return p;
    p.exists = true;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return p;
    // R50 (build 46a): header-only read-back. Only the RIFF/RF64 header, ds64, fmt and the 8-byte chunk headers are
    // read (seek + read, at most 48 bytes at a time); the sample data is never loaded. No 4 GiB limit any more (RF64).
    // The SHA-256 still streams the whole file in 64 KiB blocks (constant memory; its time grows with the file).
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0) {
        auto readAt = [&](uint64_t off, unsigned char* dst, size_t n) {
            LARGE_INTEGER pos{}; pos.QuadPart = (LONGLONG)off;
            if (n > 64 || !SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
            DWORD got = 0;
            return ReadFile(h, dst, (DWORD)n, &got, nullptr) && got == n;
        };
        p.size = (size_t)size.QuadPart;
        p.wave = mw::readWaveHeaders(readAt, (uint64_t)size.QuadPart);
        p.readable = life::sha256File(h, p.sha256);
    }
    CloseHandle(h);
    return p;
}

static bool productMatches(const Job& j, const Product& p) {
    return p.exists && p.readable && p.wave.fmt && p.wave.data && !p.wave.error && p.wave.frames > 0 &&
           p.wave.sampleRate == j.rate && p.wave.bits == j.bits && p.wave.floatSamples == j.floatFormat &&
           (j.floatFormat || p.wave.pcmSamples);
}

// Destination object handed to 0x1fd6ef0. Slot layout taken from the call sites pinned at 0x1fd70fb:
// vt[0x30] file name (param 4), vt[0x38] directory, vt[0x58] format (non-zero keeps setSettings format).
struct Destination {
    const void* const* vtbl;
    long refs = 1;
    const std::wstring* name;
    const std::wstring* directory;
    unsigned nameCalls = 0, directoryCalls = 0, formatCalls = 0;
    ScopedStatus* status = nullptr;
    // Deploy 21: stock export signal path (job+0xb4). The stock headless entry 0x1fd6ef0 never sets it, so the
    // default renders direct routes only: Group/FX bus paths were measured missing (deploy 20, 50faf9d4).
    uintptr_t image = 0;
    int wantPath = -1, pathBefore = -1, pathAfter = -1;
    bool pathTried = false, pathApplied = false;
    const char* pathError = nullptr;
};

// Deploy 21 pins (Cubase 15.0.30.287): the directory callback is called from 0x1fd71a6 (call [rax+0x38]) with
// rdx = rbp+0x500 (lea at 0x1fd719c); the stock controller lives at rbp+0x230 (lea at 0x1fd70d4, ctor 0x1fd6680
// writes vtable 0x5fc7410); its export job is controller+0x268; job+0xb4 = signal path, setter 0x1fd3ca0.
namespace signal_path_pin {
constexpr uintptr_t callSite = 0x1fd71a6, returnRva = 0x1fd71a9, bufferLea = 0x1fd719c, ctrlLea = 0x1fd70d4;
constexpr uintptr_t ctrlVtable = 0x5fc7410, setter = 0x1fd3ca0, getter = 0x1fd3c90;
constexpr ptrdiff_t bufferToCtrl = 0x500 - 0x230, ctrlToJob = 0x268, jobPath = 0xb4;
struct Bytes { uintptr_t rva; const char* hex; };
constexpr Bytes pins[] = {
    {callSite, ::compat_pins::tokens.k1555}, {returnRva, ::compat_pins::tokens.k1556}, {bufferLea, ::compat_pins::tokens.k1557}, {ctrlLea, ::compat_pins::tokens.k1558},
    {0x1fd66a7, ::compat_pins::tokens.k1559}, {setter, ::compat_pins::tokens.k1560}, {getter, ::compat_pins::tokens.k1561},
};
inline bool verified(uintptr_t image) {
    for (const auto& pin : pins) {
        const size_t n = compat_pins::length(pin.hex);
        unsigned char have[64]{};
        if(n>sizeof(have) || !nativeWindowContextRead(image + pin.rva, have, n)) return false;
        if (!n || compat_pins::compare(have, pin.hex, n)) return false;
    }
    return true;
}
}  // namespace signal_path_pin
static int32_t destQuery(void*, const void*, void** out) { if (out) *out = nullptr; return (int32_t)0x80004002; }
static uint32_t destAddRef(void* s) { return (uint32_t)++static_cast<Destination*>(s)->refs; }
static uint32_t destRelease(void* s) { return (uint32_t)--static_cast<Destination*>(s)->refs; }  // bridge-stack owned
static int32_t destFalse(void*) { return 1; }
static int32_t destCopy(const std::wstring& v, wchar_t* buffer) {
    if (!buffer) return 1;
    memcpy(buffer, v.c_str(), (v.size() + 1) * sizeof(wchar_t));
    return 0;
}
static int32_t destName(void* s, wchar_t* b) {
    auto d = static_cast<Destination*>(s);
    ++d->nameCalls;
    if (d->status) d->status->enteredVendorCallback();
    return destCopy(*d->name, b);
}
static void applySignalPath(Destination* d, wchar_t* buffer, void* returnAddress) {
    namespace sp = signal_path_pin;
    d->pathTried = true;
    if (!d->image || (uintptr_t)returnAddress != d->image + sp::returnRva) { d->pathError = "signal_path_caller_not_stock_headless_entry"; return; }
    if (!sp::verified(d->image)) { d->pathError = "signal_path_profile_bytes_mismatch"; return; }
    const uintptr_t ctrl = (uintptr_t)buffer - sp::bufferToCtrl;
    uintptr_t vt = 0, job = 0;
    int32_t before = -1;
    if (!nativeWindowContextRead(ctrl, &vt, sizeof(vt)) || vt != d->image + sp::ctrlVtable) { d->pathError = "signal_path_stock_controller_not_found"; return; }
    if (!nativeWindowContextRead(ctrl + sp::ctrlToJob, &job, sizeof(job)) || !job ||
        !nativeWindowContextRead(job + sp::jobPath, &before, sizeof(before)) || before < 0 || before > 3) {
        d->pathError = "signal_path_export_job_unreadable"; return;
    }
    d->pathBefore = before;
    using Set = void (*)(void*, int32_t);
    ((Set)(d->image + sp::setter))((void*)job, d->wantPath);
    int32_t after = -1;
    if (!nativeWindowContextRead(job + sp::jobPath, &after, sizeof(after))) { d->pathError = "signal_path_readback_failed"; return; }
    d->pathAfter = after;
    d->pathApplied = after == d->wantPath;
    if (!d->pathApplied) d->pathError = "signal_path_readback_mismatch";
}
static int32_t destDirectory(void* s, wchar_t* b) {
    auto d = static_cast<Destination*>(s);
    ++d->directoryCalls;
    if (d->wantPath >= 0 && !d->pathTried) applySignalPath(d, b, _ReturnAddress());
    return destCopy(*d->directory, b);
}
static int32_t destFormat(void* s, void*) { ++static_cast<Destination*>(s)->formatCalls; return 1; }
static const void* const destinationVtable[12] = {
    (const void*)&destQuery, (const void*)&destAddRef, (const void*)&destRelease, (const void*)&destFalse,
    (const void*)&destFalse, (const void*)&destFalse, (const void*)&destName, (const void*)&destDirectory,
    (const void*)&destFalse, (const void*)&destFalse, (const void*)&destFalse, (const void*)&destFormat,
};

static bool hostRead(uintptr_t at, void* out, size_t n) { return nativeWindowContextRead(at, out, n); }

static bool rateSupported(uintptr_t image, unsigned rate, unsigned& listed) {
    using List = const void* (*)();
    const auto list = (uintptr_t)((List)(image + rateListRva))();
    uintptr_t begin = 0, end = 0;
    listed = 0;
    if (!list || !hostRead(list, &begin, 8) || !hostRead(list + 8, &end, 8) || end < begin || (end - begin) % 0x18 ||
        (end - begin) / 0x18 > 64)
        return false;
    bool found = false;
    for (uintptr_t row = begin; row < end; row += 0x18) {
        double value = 0;
        if (!hostRead(row + 8, &value, 8)) return false;
        ++listed;
        if (value == (double)rate) found = true;
    }
    return found;
}

static bool readKind(void* node, std::string& kind) {
    auto text = slot<const char* (*)(void*)>(node, 3)(node);
    kind.clear();
    for (size_t i = 0; text && i < 64; ++i) {
        char c = 0;
        if (!hostRead((uintptr_t)text + i, &c, 1)) return false;
        if (!c) return true;
        kind.push_back(c);
    }
    return false;
}

static void emitProduct(FILE* f, const char* name, const Product& p) {
    fprintf(f, ",\"%s\":{\"exists\":%s,\"readable\":%s,\"bytes\":%llu,\"sha256\":", name, p.exists ? "true" : "false",
            p.readable ? "true" : "false", (unsigned long long)p.size);
    life::jsonNullable(f, p.readable ? p.sha256 : nullptr);
    fprintf(f, ",\"riff\":%s,\"wave\":%s,\"riff_size_consistent\":%s,\"format_tag\":%u,\"float_samples\":%s,"
               "\"pcm_samples\":%s,\"channels\":%u,\"sample_rate\":%u,\"bits\":%u,\"block_align\":%u,\"data_bytes\":%llu,"
               "\"frames\":%llu,\"whole_frames\":%s,\"structure_error\":",
            p.wave.riff ? "true" : "false", p.wave.wave ? "true" : "false", p.wave.riffSizeConsistent ? "true" : "false",
            p.wave.formatTag, p.wave.floatSamples ? "true" : "false", p.wave.pcmSamples ? "true" : "false", p.wave.channels,
            p.wave.sampleRate, p.wave.bits, p.wave.blockAlign, (unsigned long long)p.wave.dataBytes,
            (unsigned long long)p.wave.frames, p.wave.wholeFrames ? "true" : "false");
    life::jsonNullable(f, p.exists ? p.wave.error : "file_absent");
    fputc('}', f);
}

static void emitJob(FILE* f, const Job& j, const Product& now, bool includeNow) {
    const long long expected = (long long)(j.length * j.rate + 0.5);
    fprintf(f, ",\"job_id\":%llu,\"project_root\":\"%llx\",\"state\":\"%s\",\"failure\":", j.id,
            (unsigned long long)j.root, stateName(j.state));
    life::jsonNullable(f, j.failure);
    fputs(",\"target_path\":", f);
    life::jsonWide(f, &j.target);
    fprintf(f, ",\"native_called\":\"0x%llx\",\"native_result\":%ld,\"audio_export_was_canceled\":%s,"
               "\"render_cancel_observed\":false,"
               "\"export_successfull_boolean_used\":false,\"execution\":\"synchronous_on_bridge_thread\","
               "\"running_state_observable\":%s,\"in_flight_cancel_supported\":false,"
               "\"destination_calls\":{\"file_name\":%u,\"directory\":%u,\"format\":%u},"
               "\"sample_rate\":%u,\"bits\":%u,\"float\":%s,\"start_seconds\":%.9g,\"length_seconds\":%.9g,"
               "\"expected_frames\":%lld,\"elapsed_ms\":%llu",
            (unsigned long long)exportRva, (long)j.nativeResult, j.nativeResult == 0 ? "true" : "false",
            j.statusObservable ? "true" : "false", j.nameCalls,
            j.directoryCalls, j.formatCalls, j.rate, j.bits, j.floatFormat ? "true" : "false", j.start, j.length, expected,
            (unsigned long long)(j.finishedMs - j.startedMs));
    emitProduct(f, "product_at_finish", j.atFinish);
    if (includeNow) {
        emitProduct(f, "product_now", now);
        const bool same = now.readable && j.atFinish.readable && !strcmp(now.sha256, j.atFinish.sha256);
        fprintf(f, ",\"product_unchanged_since_finish\":%s,\"frame_delta_vs_expected\":%lld", same ? "true" : "false",
                now.wave.frames ? (long long)now.wave.frames - expected : 0ll);
    }
}

static Job* findJob(unsigned long long id) {
    for (auto& j : jobs)
        if (j.id == id) return &j;
    return nullptr;
}

static void start(FILE* f, void* channels, const char* arg) {
    mw::StartRequest req;
    if (const char* bad = mw::parseStart(arg, req)) { controlError(f, bad); return; }
    if (req.pid != GetCurrentProcessId() || bridgeThread != GetCurrentThreadId()) {
        controlError(f, "audio_export_pid_or_thread_mismatch");
        return;
    }
    if (req.statusThread && req.statusThread != bridgeThread) {
        controlError(f, "audio_export_status_thread_mismatch");
        return;
    }
    NativeProjectActivationRuntime runtime;
    const uintptr_t image = runtime.image;
    const char* why = nullptr;
    if (!mprof::verify(image, hostRead, &why)) { controlError(f, "unsupported_native_audio_export_profile"); return; }
    project_activation_candidate::Snapshot snap;
    if (!project_path_native::readActive(runtime, req.root, snap)) { controlError(f, "active_project_identity_mismatch"); return; }

    std::wstring directory, stem;
    if (!life::toWide(req.directoryUtf8, directory) || !life::toWide(req.stemUtf8, stem)) {
        controlError(f, "path_utf8_invalid");
        return;
    }
    p0_mixdown_config::WaveConfig config{directory, stem, req.sampleRate, req.bits};
    std::wstring target;
    if (!p0_mixdown_destination::destinationPath(config, target) || directory.size() > 1000 || stem.size() > 200 ||
        target.size() > 1023) {
        controlError(f, "literal_absolute_directory_and_file_stem_required");
        return;
    }
    while (directory.size() > 3 && directory.back() == L'\\') directory.pop_back();
    const DWORD dirAttributes = GetFileAttributesW(directory.c_str());
    if (dirAttributes == INVALID_FILE_ATTRIBUTES || !(dirAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        controlError(f, "target_directory_missing");
        return;
    }
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) {
        controlError(f, "target_exists_overwrite_refused");
        return;
    }
    unsigned listedRates = 0;
    if (!rateSupported(image, req.sampleRate, listedRates)) { controlError(f, "sample_rate_not_in_stock_export_list"); return; }

    // Explicit channel: bridge Mixer directory serial + the kind the caller saw + stock VSTChannel cast.
    void* node = pluginResolveChannel(channels, req.channelSerial);
    if (!node) { controlError(f, "channel_serial_not_resolved_exactly_once"); return; }
    std::string kind;
    if (!readKind(node, kind) || kind != req.channelKind) { controlError(f, "channel_kind_mismatch"); return; }
    UID iid{};
    if (!hostRead(image + fobjectIidRva, iid, sizeof(iid))) { controlError(f, "fobject_iid_unreadable"); return; }
    BridgeUnknown* native = nullptr;
    if (((BridgeUnknown*)node)->query(iid, (void**)&native) != OK || !native) {
        if (native) native->release();
        controlError(f, "channel_is_not_a_native_FObject");
        return;
    }
    const bool isChannel = slot<bool (*)(void*, const char*, bool)>(native, 7)(native, (const char*)(image + vstChannelNameRva), true);
    if (!isChannel) { native->release(); controlError(f, "channel_is_not_a_VSTChannel"); return; }

    Job job;
    job.id = nextJob++;
    job.root = req.root;
    job.target = target;
    job.rate = req.sampleRate;
    job.bits = req.bits;
    job.floatFormat = req.floatFormat;
    job.serial = req.channelSerial;
    job.start = req.startSeconds;
    job.length = req.lengthSeconds;

    using Factory = void* (*)();
    using SetSettings = int32_t (*)(void*, const void*, double, int32_t);
    using Export = int32_t (*)(void*, void*, void*, double, double);
    void* iface = ((Factory)(image + factoryRva))();
    uintptr_t vt = 0;
    if (!iface || !project_path_native::pointerAt((uintptr_t)iface, 0, vt) || vt != image + interfaceVtableRva) {
        native->release();
        controlError(f, "stock_audio_export_object_type_mismatch");
        return;
    }
    ScopedStatus status;
    if (!req.statusToken.empty() && !status.open(req.statusToken, req.pid, req.statusThread, req.root, lastRequest, job.id)) {
        slot<uint32_t (*)(void*)>(iface, 2)(iface);
        native->release();
        controlError(f, "audio_export_status_observer_unavailable_before_render");
        return;
    }
    job.statusObservable = status.observable();
    unsigned char format[formatBytes]{};
    memcpy(format, (unsigned char*)iface + 8, formatBytes);  // the ctor's own default (WAV) record, unchanged
    ((SetSettings)(image + setSettingsRva))(iface, format, (double)req.sampleRate, req.formatId);
    Destination dest{destinationVtable, 1, &stem, &directory};
    if (job.statusObservable) dest.status = &status;
    dest.image = image;
    dest.wantPath = req.signalPath;
    job.startedMs = GetTickCount64();
    job.nativeResult = ((Export)(image + exportRva))(iface, &dest, native, req.startSeconds, req.lengthSeconds);
    status.verifying();
    job.finishedMs = GetTickCount64();
    slot<uint32_t (*)(void*)>(iface, 2)(iface);
    native->release();
    job.nameCalls = dest.nameCalls;
    job.directoryCalls = dest.directoryCalls;
    job.formatCalls = dest.formatCalls;
    job.wantPath = dest.wantPath; job.pathBefore = dest.pathBefore; job.pathAfter = dest.pathAfter;
    job.pathApplied = dest.pathApplied; job.pathError = dest.pathError;
    job.atFinish = readProduct(target);
    const auto result = mw::classifyTerminal(job.nativeResult, job.atFinish.exists, productMatches(job, job.atFinish));
    job.state = result.state;
    job.failure = result.failure;
    project_activation_candidate::Snapshot after;
    const bool projectStable = project_path_native::readActive(runtime, req.root, after);
    jobs.push_back(job);
    if (jobs.size() > 32) jobs.erase(jobs.begin());
    status.finished();
    fprintf(f, "\"ok\":%s", job.state == State::Completed && projectStable ? "true" : "false");
    emitJob(f, job, job.atFinish, false);
    fprintf(f, ",\"channel_serial\":%u,\"channel_kind\":", req.channelSerial);
    jsonString(f, kind.c_str());
    fprintf(f, ",\"native_vstchannel_verified\":true,\"stock_rate_list_size\":%u,\"active_project_unchanged\":%s,"
               "\"target_existed_before\":false,\"overwrite\":\"refuse\",\"progress_window\":\"stock_UProgressDialog_AudioExport\","
               "\"dialog_path_used\":false",
            listedRates, projectStable ? "true" : "false");
    static const char* const pathNames[] = {"wet", "dry", "complete", "complete_master_fx"};
    auto pathName = [](int v) { return v >= 0 && v <= 3 ? pathNames[v] : nullptr; };
    fputs(",\"signal_path\":{\"requested\":", f);
    life::jsonNullable(f, pathName(job.wantPath));
    fputs(",\"before\":", f);
    life::jsonNullable(f, pathName(job.pathBefore));
    fputs(",\"after\":", f);
    life::jsonNullable(f, pathName(job.pathAfter));
    fprintf(f, ",\"applied\":%s,\"error\":", job.pathApplied ? "true" : "false");
    life::jsonNullable(f, job.pathError);
    fputs("}}", f);
}

// Deploy 21, read-only: are the signal-path pins of this exact image intact (no export, no write)?
static void inspectSignalPath(FILE* f) {
    const uintptr_t image = (uintptr_t)GetModuleHandleW(nullptr);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"signal_path_supported\":%s,\"values\":[\"wet\",\"dry\",\"complete\","
               "\"complete_master_fx\"],\"stock_default_field\":\"export job +0xb4\"}",
            signal_path_pin::verified(image) ? "true" : "false");
}

static void poll(FILE* f, const char* arg) {
    mw::JobRequest req;
    if (const char* bad = mw::parseJob(arg, req)) { controlError(f, bad); return; }
    if (req.pid != GetCurrentProcessId()) { controlError(f, "audio_export_pid_mismatch"); return; }
    Job* j = findJob(req.job);
    if (!j) { controlError(f, "unknown_audio_export_job"); return; }
    const Product now = readProduct(j->target);
    const bool stillValid = j->state != State::Completed || productMatches(*j, now);
    fprintf(f, "\"ok\":%s,\"terminal\":true", stillValid ? "true" : "false");
    emitJob(f, *j, now, true);
    fputs(",\"verification\":\"independent_RIFF_WAVE_parse_and_SHA256\"}", f);
}

static void cancel(FILE* f, const char* arg) {
    mw::JobRequest req;
    if (const char* bad = mw::parseJob(arg, req)) { controlError(f, bad); return; }
    if (req.pid != GetCurrentProcessId()) { controlError(f, "audio_export_pid_mismatch"); return; }
    Job* j = findJob(req.job);
    if (!j) { controlError(f, "unknown_audio_export_job"); return; }
    const Product now = readProduct(j->target);
    // The stock run ended inside start_headless_audio_export (synchronous). A bridge-side cancel can no
    // longer reach it; report the terminal truth instead of claiming a cancellation.
    fputs("\"ok\":false,\"error\":\"job_already_terminal_synchronous_run_no_in_flight_cancel\",\"cancel_applied\":false", f);
    emitJob(f, *j, now, true);
    fprintf(f, ",\"stock_cancel_observed\":false,\"stock_cancel_flag_reported\":%s,"
               "\"leftover_file_present\":%s,\"cleanup_performed\":false,"
               "\"stock_cancel_path\":\"UProgressDialog AudioExport during the run (param 0x1e AudioExportWasCanceled)\"}",
            j->nativeResult == 0 ? "true" : "false", now.exists ? "true" : "false");
}

}  // namespace p0_mixdown_headless
