#pragma once
#include "bridge-edit-ambient.hpp"
// RE-P0-02 headless Render in Place (Ticket 4): start_render_in_place, retain_render_in_place,
// undo_render_in_place, reconcile_render_in_place.
//
// EmbeddedRenderService (0x201c590) can render the WAV, but its Options record does not set
// reImportResults. The stock setting maps to flag 5 (0x20289b4..0x20289e3), checked before
// attaching product tracks at 0x201f964 and 0x201f995. Build detached RenderOptions with that
// flag and submit through the same MRenderCommand as the stock non-dialog branch (0x201c411).
// Read-back is independent of the return value: project history top entry and its label, the project
// track tree (product tracks = new MAudioTrackEvent rows), and the new WAV files in the explicit output
// folder (RIFF/WAVE parse, 32-bit float, SHA-256). Undo uses the stock history undo (history slot 5).
#include "p0_rip_headless_wire.hpp"
#include "p0_rip_headless_profile.hpp"

namespace p0_rip_headless {
namespace rw = p0_rip_headless_wire;
namespace rprof = p0_rip_headless_profile;
namespace life = p0_project_lifecycle;

constexpr uintptr_t renderRva = 0x2038440, settingsVtableRva = 0x5fcf700, pathVtableRva = 0x6002370;
constexpr uintptr_t defaultFormatRva = 0x2953460, fobjectIidRva = 0x7794438, mtrackEventNameRva = 0x5f368f0;
constexpr int formatFloat32 = 5;
constexpr int reImportResults = 5, muteSourceEvents = 0xc;
constexpr wchar_t renderHistoryLabel[] = L"Embeded Render Service";

static bool hostRead(uintptr_t at, void* out, size_t n) { return nativeWindowContextRead(at, out, n); }

struct ProductFile {
    std::wstring path;
    p0_mixdown_headless::Product facts;
};

struct ReleaseProject {
    void operator()(BridgeUnknown* project) const { project->release(); }
};

struct Receipt {
    bool valid = false;
    unsigned long long id = 0;
    std::unique_ptr<BridgeUnknown, ReleaseProject> project;
    uintptr_t history = 0, entry = 0, previousTop = 0, sourceTrack = 0;
    std::wstring label;
    std::vector<uintptr_t> productTracks;
    std::vector<ProductFile> files;
};
static Receipt receipt;
static unsigned long long nextReceipt = 1;
static unsigned long long pendingSerial() { return receipt.valid ? receipt.id : 0; }
static BridgeUnknown* ownerIdentity() { return receipt.project.get(); }

// Stock 0x202adf0 reads only the first two pointers of this borrowed array.
struct SourceVector {
    BridgeUnknown* const* begin;
    BridgeUnknown* const* end;
    BridgeUnknown* const* capacity;
};

struct RenderSettings {
    uintptr_t image;
    alignas(16) unsigned char object[0xc0]{};
    bool constructed = false;

    ~RenderSettings() {
        if (constructed) ((void (*)(void*))(image + 0x20274d0))(object + 0xb8);
    }
};

static void trimDirectorySeparator(std::wstring& path) {
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
}

static bool setOutputFolder(uintptr_t image, void* settings, const std::wstring& dir) {
    const auto* host = reinterpret_cast<const unsigned char*>(image);
    auto* model = ((void* (*)(void*))(image + 0x2027680))(settings);
    if (!p0_mixdown_config::pointerMatches(model, 0, host + pathVtableRva) ||
        !p0_mixdown_destination::profile(host) || !p0_mixdown_destination::platformPathRole(host))
        return false;

    std::wstring path = dir;
    if (path.back() != L'\\') path += L'\\';
    auto* storage = ((void* (*)(size_t))(image + 0x4ccb324))(0xe8);
    if (!storage) return false;
    auto* folder = ((BridgeUnknown* (*)(void*, const wchar_t*, int))(image + 0x45ca920))(storage, path.c_str(), 1);
    if (folder != storage || !p0_mixdown_destination::fileRole(host, folder)) return false;
    const p0_mixdown_destination::FileRef holdFolder(folder);
    auto checkPath = [&](void* file) {
        uint16_t kind = 0;
        std::wstring actual;
        if (!hostRead((uintptr_t)file + 0xc2, &kind, sizeof(kind)) || kind != 1 ||
            !p0_mixdown_destination::readPath(host, file, actual))
            return false;
        trimDirectorySeparator(actual);
        return CompareStringOrdinal(actual.c_str(), -1, dir.c_str(), -1, TRUE) == CSTR_EQUAL;
    };
    return checkPath(folder) && slot<bool (*)(void*, void*)>(model, 4)(model, folder) &&
           checkPath(slot<void* (*)(void*)>(model, 3)(model));
}

static const char* prepareRender(RenderSettings& settings, const rw::Request& req,
                                 const std::vector<BridgeUnknown*>& events, const std::wstring& dir) {
    const auto image = settings.image;
    using Construct = void* (*)(void*, const void*, const char*, int, int);
    const auto uid = ((const void* (*)())(image + 0x2027c00))();
    void* object = ((Construct)(image + 0x2027370))(settings.object, uid, "EmbeddedRenderService", 0, 1);
    if (object != settings.object) return "stock_render_settings_construction_failed";
    settings.constructed = true;
    if (!p0_mixdown_config::pointerMatches(object, 0, (const unsigned char*)(image + settingsVtableRva)))
        return "stock_render_settings_type_mismatch";

    const auto* data = events.data();
    const SourceVector sources{data, data + events.size(), data + events.size()};
    ((void (*)(const SourceVector*, void*, double, double))(image + 0x202adf0))(&sources, object, -1.0, -1.0);
    size_t groups = 0;
    if (!hostRead((uintptr_t)object + 0x80, &groups, sizeof(groups)) || groups != 1)
        return "render_source_track_group_not_resolved";
    uintptr_t sentinel = 0, node = 0, group = 0, begin = 0, end = 0;
    if (!hostRead((uintptr_t)object + 0x78, &sentinel, sizeof(sentinel)) || !sentinel ||
        !hostRead(sentinel, &node, sizeof(node)) || !node || node == sentinel ||
        !hostRead(node + 0x10, &group, sizeof(group)) || !group ||
        !hostRead(group + 0x20, &begin, sizeof(begin)) || !begin ||
        !hostRead(group + 0x28, &end, sizeof(end)) || end < begin ||
        end - begin != events.size() * sizeof(BridgeUnknown*))
        return "render_source_event_group_incomplete";

    using SetFlag = void (*)(void*, int, bool);
    const auto setFlag = slot<SetFlag>(object, 0);
    setFlag(object, reImportResults, true);
    setFlag(object, muteSourceEvents, req.muteSourceEvents);
    slot<void (*)(void*, const int*)>(object, 3)(object, &req.renderType);
    const auto flag = slot<bool (*)(void*, int)>(object, 1);
    if (!flag(object, reImportResults) || flag(object, muteSourceEvents) != req.muteSourceEvents ||
        slot<int (*)(void*)>(object, 2)(object) != req.renderType)
        return "stock_render_options_readback_mismatch";
    return setOutputFolder(image, object, dir) ? nullptr : "stock_render_output_directory_readback_mismatch";
}

struct HistoryView { void* history = nullptr; uintptr_t top = 0, redo = 0; bool idle = false; };

static HistoryView readHistory(BridgeUnknown* project) {
    HistoryView v;
    const char* e = nullptr;
    v.history = project ? checkedProjectHistory(project, &e) : nullptr;
    if (!v.history) return v;
    v.idle = !slot<bool (*)(void*)>(v.history, 14)(v.history);
    v.top = (uintptr_t)bridge_edit::top<void* (*)(void*)>(v.history);
    v.redo = (uintptr_t)bridge_edit::redo<void* (*)(void*)>(v.history);
    return v;
}

static bool entryState(uintptr_t entry, int32_t& state) {
    return entry && supportedHistoryEntry((void*)entry) && hostRead(entry + 0x40, &state, 4);
}

// History label at entry+0x80 (CmString: wide when flag 0x40000000, else narrow).
static bool entryLabel(uintptr_t entry, std::wstring& out) {
    out.clear();
    uint32_t flags = 0;
    uintptr_t text = 0;
    if (!entry || !supportedHistoryEntry((void*)entry) || !hostRead(entry + 0x88, &flags, 4) || !hostRead(entry + 0x80, &text, 8))
        return false;
    const size_t n = flags & 0x3fffffff;
    if (n > 255 || (n && !text)) return false;
    if (flags & 0x40000000) {
        out.resize(n);
        return !n || hostRead(text, out.data(), n * sizeof(wchar_t));
    }
    std::string narrow(n, '\0');
    if (n && !hostRead(text, narrow.data(), n)) return false;
    for (char c : narrow) out.push_back((wchar_t)(unsigned char)c);
    return true;
}

struct TrackRow { uintptr_t id; std::wstring name; const char* type; };

static bool tracks(BridgeUnknown* project, std::vector<TrackRow>& out) {
    out.clear();
    auto frame = project_track_tree::capture(project);
    if (!frame.complete) return false;
    for (auto& n : frame.nodes)
        if (n.track) out.push_back({n.id, n.name, n.type.verified && n.type.type ? n.type.type->name : nullptr});
    return true;
}

static bool hasTrack(const std::vector<TrackRow>& rows, uintptr_t id) {
    for (auto& r : rows)
        if (r.id == id) return true;
    return false;
}

static bool isActiveProject(BridgeUnknown* project) {
    auto* active = currentProjectOwned();
    const bool same = active && active == project;
    if (active) active->release();
    return same;
}

static bool sameTracks(const std::vector<TrackRow>& before, const std::vector<TrackRow>& after) {
    if (before.size() != after.size()) return false;
    for (size_t i = 0; i < before.size(); ++i) {
        const auto& previous = before[i];
        const auto& current = after[i];
        if (previous.id != current.id || previous.name != current.name ||
            (previous.type != current.type && (!previous.type || !current.type || strcmp(previous.type, current.type))))
            return false;
    }
    return true;
}

struct FailedRenderUndo {
    bool called = false, returned = false, historyRestored = false, tracksRestored = false;
};

static FailedRenderUndo undoFailedRender(BridgeUnknown* project, const HistoryView& before, uintptr_t entry,
                                         const std::vector<TrackRow>& tracksBefore) {
    FailedRenderUndo result;
    if (before.redo || !isActiveProject(project)) return result;
    const auto current = readHistory(project);
    std::wstring label;
    int32_t state = 0;
    if (current.history != before.history || !current.idle || current.top != entry || current.redo ||
        !entryState(entry, state) || state != 1 || !entryLabel(entry, label) || label != renderHistoryLabel)
        return result;
    result.called = true;
    result.returned = bridge_edit::step<bool (*)(void*)>(current.history,5);
    const auto afterUndo = readHistory(project);
    result.historyRestored = isActiveProject(project) && afterUndo.history == before.history && afterUndo.idle &&
                             afterUndo.top == before.top && afterUndo.redo == entry &&
                             entryState(entry, state) && state == 2 && entryLabel(entry, label) && label == renderHistoryLabel;
    std::vector<TrackRow> tracksAfterUndo;
    result.tracksRestored = result.historyRestored && tracks(project, tracksAfterUndo) && sameTracks(tracksBefore, tracksAfterUndo);
    return result;
}

static std::vector<std::wstring> wavNames(const std::wstring& dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileW((dir + L"\\*.wav").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(d.cFileName);
    } while (FindNextFileW(h, &d) && names.size() < 4096);
    FindClose(h);
    return names;
}

static void emitTracks(FILE* f, const char* key, const std::vector<TrackRow>& all, const std::vector<uintptr_t>& ids) {
    fprintf(f, ",\"%s\":[", key);
    bool first = true;
    for (auto id : ids) {
        for (auto& r : all)
            if (r.id == id) {
                if (!first) fputc(',', f);
                first = false;
                fprintf(f, "{\"track_ref\":\"%llx\",\"type\":", (unsigned long long)r.id);
                life::jsonNullable(f, r.type);
                fputs(",\"name\":", f);
                life::jsonWide(f, &r.name);
                fputc('}', f);
            }
    }
    fputc(']', f);
}

static void emitFiles(FILE* f, const std::vector<ProductFile>& files, bool reread) {
    fputs(",\"product_files\":[", f);
    for (size_t i = 0; i < files.size(); ++i) {
        if (i) fputc(',', f);
        fputs("{\"path\":", f);
        life::jsonWide(f, &files[i].path);
        const auto facts = reread ? p0_mixdown_headless::readProduct(files[i].path) : files[i].facts;
        p0_mixdown_headless::emitProduct(f, "wav", facts);
        fputc('}', f);
    }
    fputc(']', f);
}

static bool bindProject(FILE* f, const rw::Request& req, BridgeUnknown*& project) {
    project = nullptr;
    if (req.pid != GetCurrentProcessId() || bridgeThread != GetCurrentThreadId()) {
        controlError(f, "render_in_place_pid_or_thread_mismatch");
        return false;
    }
    const char* why = nullptr;
    const auto image = (uintptr_t)GetModuleHandleW(nullptr);
    if (!rprof::verify(image, hostRead, &why)) { controlError(f, "unsupported_native_render_in_place_profile"); return false; }
    project = currentProjectOwned();
    if (!project || (uintptr_t)project != req.root) {
        if (project) project->release();
        project = nullptr;
        controlError(f, "expected_active_project_mismatch");
        return false;
    }
    return true;
}

static void start(FILE* f, const char* arg) {
    rw::Request req;
    if (const char* bad = rw::parse(rw::Action::Start, arg, req)) { controlError(f, bad); return; }
    BridgeUnknown* project = nullptr;
    if (!bindProject(f, req, project)) return;
    struct Hold { BridgeUnknown* p; ~Hold() { if (p) p->release(); } } hold{project};
    const auto image = (uintptr_t)GetModuleHandleW(nullptr);
    if (receipt.valid) { controlError(f, "previous_render_in_place_receipt_must_be_retained_or_undone"); return; }
    if (collectNativeOrdinaryEditPending().any()) {
        controlError(f, "finish_pending_receipts_before_render_in_place");
        return;
    }

    std::wstring dir;
    if (!life::toWide(req.outputDirUtf8, dir) || dir.size() < 4 || dir.size() > 1000 || !p0_project_lifecycle_wire::driveAbsolute(dir)) {
        controlError(f, "output_dir_must_be_absolute_local_directory");
        return;
    }
    trimDirectorySeparator(dir);
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) { controlError(f, "output_dir_missing"); return; }

    const HistoryView before = readHistory(project);
    if (!before.history || !before.idle) { controlError(f, "idle_project_history_required"); return; }
    auto frameBefore = project_track_tree::capture(project);
    if (!frameBefore.complete) { controlError(f, "project_track_tree_incomplete"); return; }
    UID iid{};
    if (!hostRead(image + fobjectIidRva, iid, sizeof(iid))) { controlError(f, "stock_FObject_ID_unreadable"); return; }
    std::vector<TrackRow> tracksBefore;
    std::vector<BridgeUnknown*> sourceEvents;
    struct ReleaseEvents {
        std::vector<BridgeUnknown*>& items;
        ~ReleaseEvents() { for (auto* p : items) if (p) p->release(); }
    } holdEvents{sourceEvents};
    for (auto& n : frameBefore.nodes) {
        const char* tname = (n.type.verified && n.type.type) ? n.type.type->name : nullptr;
        if (n.track) {
            tracksBefore.push_back({n.id, n.name, tname});
        } else if (n.parent == req.sourceTrack && tname &&
                   (!strcmp(tname, "MAudioEvent") || !strcmp(tname, "MAudioPartEvent"))) {
            BridgeUnknown* event = nullptr;
            const auto result = reinterpret_cast<BridgeUnknown*>(n.id)->query(iid, (void**)&event);
            if (result != OK || !event || (uintptr_t)event != n.type.primary) {
                if (event) event->release();
                controlError(f, "source_event_FObject_cast_failed");
                return;
            }
            sourceEvents.push_back(event);
        }
    }
    const TrackRow* source = nullptr;
    for (auto& r : tracksBefore)
        if (r.id == req.sourceTrack) source = &r;
    if (!source || !source->type || strcmp(source->type, "MAudioTrackEvent")) {
        controlError(f, "source_track_must_be_a_verified_MAudioTrackEvent");
        return;
    }
    if (sourceEvents.empty()) {
        controlError(f, "source_track_has_no_renderable_audio_events");
        return;
    }
    BridgeUnknown* primary = nullptr;
    if (((BridgeUnknown*)req.sourceTrack)->query(iid, (void**)&primary) != OK || !primary) {
        if (primary) primary->release();
        controlError(f, "source_track_FObject_cast_failed");
        return;
    }
    const bool trackEvent = slot<bool (*)(void*, const char*, bool)>(primary, 7)(primary, (const char*)(image + mtrackEventNameRva), true);
    const bool trackEligible = trackEvent && ((bool (*)(void*))(image + 0x202eae0))(primary);
    primary->release();
    if (!trackEvent) { controlError(f, "source_is_not_an_MTrackEvent"); return; }
    if (!trackEligible) { controlError(f, "source_track_not_eligible_for_stock_render"); return; }
    using DefaultFormat = int32_t (*)();
    const int32_t format = ((DefaultFormat)(image + defaultFormatRva))();
    if (format != formatFloat32) { controlError(f, "stock_render_format_is_not_32bit_float"); return; }

    RenderSettings settings{image};
    if (const char* bad = prepareRender(settings, req, sourceEvents, dir)) { controlError(f, bad); return; }
    auto* host = reinterpret_cast<const unsigned char*>(image);
    p0_mixdown_config::TempString historyName{host};
    using BuildLabel = void* (*)(void*, const wchar_t*, int, bool);
    if (((BuildLabel)(image + 0x39cc450))(historyName.bytes, renderHistoryLabel, -1, true) != historyName.bytes) {
        controlError(f, "stock_render_history_label_construction_failed");
        return;
    }
    historyName.owned = true;
    const auto current = readHistory(project);
    if (!isActiveProject(project) || current.history != before.history || !current.idle ||
        current.top != before.top || current.redo != before.redo) {
        controlError(f, "render_project_or_history_changed_before_submit");
        return;
    }
    const auto filesBefore = wavNames(dir);
    using Render = bool (*)(const void*, void*);
    const bool submitted = ((Render)(image + renderRva))(historyName.bytes, settings.object);

    const HistoryView after = readHistory(project);
    std::wstring label;
    int32_t state = 0;
    const bool ownedEntry = isActiveProject(project) && after.history == before.history && after.idle &&
                            after.top && after.top != before.top && !after.redo && entryState(after.top, state) &&
                            state == 1 && entryLabel(after.top, label) && label == renderHistoryLabel;
    std::vector<TrackRow> tracksAfter;
    const bool treeRead = tracks(project, tracksAfter);
    std::vector<uintptr_t> products;
    bool productsAudio = true;
    for (auto& r : tracksAfter)
        if (!hasTrack(tracksBefore, r.id)) {
            products.push_back(r.id);
            if (!r.type || strcmp(r.type, "MAudioTrackEvent")) productsAudio = false;
        }
    const bool sourceKept = treeRead && hasTrack(tracksAfter, req.sourceTrack);
    std::vector<ProductFile> files;
    for (auto& name : wavNames(dir)) {
        bool old = false;
        for (auto& o : filesBefore)
            if (o == name) old = true;
        if (!old) files.push_back({dir + L"\\" + name, p0_mixdown_headless::readProduct(dir + L"\\" + name)});
    }
    bool filesFloat = !files.empty();
    for (auto& p : files)
        filesFloat = filesFloat && p.facts.readable && !p.facts.wave.error && p.facts.wave.floatSamples && p.facts.wave.bits == 32 &&
                     p.facts.wave.frames > 0;
    const char* error = rw::startError({submitted, ownedEntry, treeRead, !products.empty(), productsAudio, sourceKept, filesFloat});
    const bool ok = !error;
    FailedRenderUndo recovery;
    if (ok) {
        Receipt pending;
        project->addRef();
        pending.project.reset(project);
        pending.history = (uintptr_t)after.history;
        pending.entry = after.top;
        pending.previousTop = before.top;
        pending.sourceTrack = req.sourceTrack;
        pending.label = label;
        pending.productTracks = products;
        pending.files = files;
        pending.id = nextReceipt++;
        pending.valid = true;
        receipt = std::move(pending);
    } else if (ownedEntry) {
        recovery = undoFailedRender(project, before, after.top, tracksBefore);
    }
    fprintf(f, "\"ok\":%s,\"error\":", ok ? "true" : "false");
    life::jsonNullable(f, error);
    fprintf(f, ",\"receipt\":%llu,\"native_called\":\"0x%llx\",\"native_returned\":%s,\"source_event_count\":%zu,"
               "\"render_type\":%d,\"events\":\"separate\",\"sample_format\":\"32f\",\"mute_source_events_requested\":%s,"
               "\"reimport_results_enabled\":true,\"native_output_directory_verified\":true,"
               "\"range\":\"full_source\",\"history_entry\":\"%llx\",\"history_label\":",
            ok ? receipt.id : 0ull, (unsigned long long)renderRva, submitted ? "true" : "false", sourceEvents.size(),
            req.renderType, req.muteSourceEvents ? "true" : "false", (unsigned long long)after.top);
    life::jsonWide(f, ownedEntry ? &label : nullptr);
    if (!ok)
        fprintf(f, ",\"failure_recovery\":{\"native_undo_called\":%s,\"native_undo_returned\":%s,"
                   "\"history_boundary_restored\":%s,\"track_list_restored\":%s,\"disk_and_pool_rolled_back\":false}",
                recovery.called ? "true" : "false", recovery.returned ? "true" : "false",
                recovery.historyRestored ? "true" : "false", recovery.tracksRestored ? "true" : "false");
    fprintf(f, ",\"source_track_ref\":\"%llx\",\"source_track_present\":%s", (unsigned long long)req.sourceTrack,
            sourceKept ? "true" : "false");
    emitTracks(f, "product_tracks", tracksAfter, products);
    emitFiles(f, files, false);
    fputs(",\"product_event_and_pool_clip_read_back\":false,\"source_event_mute_read_back\":false,\"dialog_path_used\":false}", f);
}

static bool owned(BridgeUnknown* project, const HistoryView& v, bool applied) {
    int32_t state = 0;
    std::wstring label;
    if (!receipt.valid || project != receipt.project.get() || (uintptr_t)v.history != receipt.history || !v.idle) return false;
    if (applied)
        return v.top == receipt.entry && entryState(receipt.entry, state) && state == 1 && entryLabel(receipt.entry, label) &&
               label == receipt.label;
    return v.top == receipt.previousTop && v.redo == receipt.entry && entryState(receipt.entry, state) && state == 2 &&
           entryLabel(receipt.entry, label) && label == receipt.label;
}

static void control(FILE* f, rw::Action action, const char* arg) {
    rw::Request req;
    if (const char* bad = rw::parse(action, arg, req)) { controlError(f, bad); return; }
    BridgeUnknown* project = nullptr;
    if (!bindProject(f, req, project)) return;
    struct Hold { BridgeUnknown* p; ~Hold() { if (p) p->release(); } } hold{project};
    if (!receipt.valid || receipt.id != req.receipt) { controlError(f, "unknown_render_in_place_receipt"); return; }
    HistoryView v = readHistory(project);
    std::vector<TrackRow> rows;
    const bool treeRead = tracks(project, rows);
    unsigned present = 0;
    for (auto id : receipt.productTracks) present += hasTrack(rows, id) ? 1u : 0u;
    const bool appliedNow = owned(project, v, true), undoneNow = owned(project, v, false);

    if (action == rw::Action::Reconcile) {
        fprintf(f, "\"ok\":true,\"read_only\":true,\"receipt\":%llu,\"history_state\":\"%s\",\"product_tracks_present\":%u,"
                   "\"product_tracks_expected\":%zu,\"source_track_present\":%s,\"tree_read\":%s",
                receipt.id, appliedNow ? "applied_top" : undoneNow ? "undone_top_redo" : "not_owned_top", present,
                receipt.productTracks.size(), treeRead && hasTrack(rows, receipt.sourceTrack) ? "true" : "false",
                treeRead ? "true" : "false");
        emitFiles(f, receipt.files, true);
        fputc('}', f);
        return;
    }
    if (action == rw::Action::Retain) {
        const bool ok = appliedNow && treeRead && present == receipt.productTracks.size();
        if (!ok) { controlError(f, "retain_requires_owned_applied_render_with_all_product_tracks"); return; }
        fprintf(f, "\"ok\":true,\"receipt\":%llu,\"result_retained\":true,\"history_mutated\":false}", receipt.id);
        receipt = Receipt{};
        return;
    }
    if (undoneNow) {
        const bool sourceKept = treeRead && hasTrack(rows, receipt.sourceTrack);
        const bool ok = treeRead && present == 0 && sourceKept;
        fprintf(f, "\"ok\":%s,\"receipt\":%llu,\"native_undo_called\":false,\"own_entry_moved_to_redo\":true,"
                   "\"receipt_released\":true,\"product_tracks_remaining\":%u,\"source_track_present\":%s,"
                   "\"track_event_undo_verified\":%s,\"disk_and_pool_rolled_back\":false,\"error\":",
                ok ? "true" : "false", receipt.id, present, sourceKept ? "true" : "false", ok ? "true" : "false");
        life::jsonNullable(f, ok ? nullptr : "render_undo_project_effect_unverified");
        emitFiles(f, receipt.files, true);
        fputc('}', f);
        receipt = Receipt{};
        return;
    }
    // Undo: exactly one stock history undo of the owned MRenderCommand entry.
    if (!appliedNow || !treeRead || present != receipt.productTracks.size()) {
        controlError(f, "undo_requires_owned_render_entry_on_top_with_product_tracks");
        return;
    }
    const bool called = bridge_edit::step<bool (*)(void*)>(v.history,5);
    v = readHistory(project);
    const bool transitioned = owned(project, v, false);
    std::vector<TrackRow> afterRows;
    const bool afterRead = tracks(project, afterRows);
    unsigned remaining = 0;
    for (auto id : receipt.productTracks) remaining += hasTrack(afterRows, id) ? 1u : 0u;
    const bool sourceKept = afterRead && hasTrack(afterRows, receipt.sourceTrack);
    const bool ok = called && transitioned && afterRead && !remaining && sourceKept;
    fprintf(f, "\"ok\":%s,\"receipt\":%llu,\"native_undo_called\":true,\"native_undo_returned\":%s,\"own_entry_moved_to_redo\":%s,"
               "\"receipt_released\":%s,"
               "\"product_tracks_remaining\":%u,\"source_track_present\":%s,\"track_event_undo_verified\":%s",
            ok ? "true" : "false", receipt.id, called ? "true" : "false", transitioned ? "true" : "false",
            transitioned ? "true" : "false", remaining,
            sourceKept ? "true" : "false", ok ? "true" : "false");
    // Stock boundary (observed on the stock host): Undo removes the product track/event but the Pool
    // clip (usage zero) and the rendered WAV stay. Report the disk side as observed now.
    emitFiles(f, receipt.files, true);
    fputs(",\"disk_and_pool_rolled_back\":false}", f);
    if (transitioned) receipt = Receipt{};
}

}  // namespace p0_rip_headless
