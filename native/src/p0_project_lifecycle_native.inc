#pragma once
// RE-P0-09.2/.3 headless project lifecycle (Ticket 5): save_native_project, save_project_copy,
// open_native_project.
//
// Native chain (Cubase 15.0.30.287, every address pinned in p0_project_lifecycle_profile.hpp):
//   * Save      : PSequencerApplication vt[0x1d0] = 0x2919ce0(app, PArrangement, nullptr). A null file
//                 argument makes it use the document's own FFile; an unbound document returns false
//                 WITHOUT opening a selector. For PArrangement it tail-jumps to the CPR writer 0x292cd40.
//                 The framework ServiceAction SaveDocument shell (always false) is NOT used.
//   * Save Copy : exactly the File > Back up Project worker sequence (0x2954e5a..0x2954ed9):
//                 old=doc->getFile(); addRef; doc->setFile(target); app->vt[0x1d0](doc,0);
//                 doc->setFile(old) -- here ALWAYS restored (Back up "keep current project" semantics),
//                 then the live dirty flag is re-asserted if the temporary save cleared it.
//   * Open      : 0x292af90(app, FFile*, 0, nullptr, 1), with recent-file tracking temporarily disabled
//                 as in stock 0x398092b. The 0x292c2d9 gate selects normal activation without asking and
//                 without marking the old project for closure at 0x292c2ca.
// Close and New are not wired: see BLOCKER_PROOF.json (ticket 5) for the located paths and why.
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include "p0_project_lifecycle_wire.hpp"
#include "p0_project_lifecycle_profile.hpp"
#include "p0_project_lifecycle_open.hpp"

namespace p0_project_lifecycle {
using namespace p0_project_lifecycle_wire;
namespace prof = p0_project_lifecycle_profile;

struct FileFacts {
    bool exists = false, readable = false, cpr = false;
    uint64_t size = 0;
    FILETIME written{};
    char sha256[65]{};
};

static void jsonNullable(FILE* f, const char* s) {
    if (s) jsonString(f, s); else fputs("null", f);
}

static bool sha256File(HANDLE file, char out[65]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32]{};
    static unsigned char buffer[1 << 16];
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    LARGE_INTEGER zero{};
    ok = ok && SetFilePointerEx(file, zero, nullptr, FILE_BEGIN);
    while (ok) {
        DWORD count = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &count, nullptr)) { ok = false; break; }
        if (!count) break;
        ok = BCryptHashData(hash, buffer, count, 0) >= 0;
    }
    ok = ok && BCryptFinishHash(hash, digest, 32, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[2 * i] = digits[digest[i] >> 4]; out[2 * i + 1] = digits[digest[i] & 15]; }
    out[64] = 0;
    return true;
}

static FileFacts facts(const std::wstring& path) {
    FileFacts r;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return r;
    r.exists = true;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return r;
    BY_HANDLE_FILE_INFORMATION info{};
    unsigned char head[16]{};
    DWORD got = 0;
    if (GetFileInformationByHandle(file, &info) && ReadFile(file, head, sizeof(head), &got, nullptr)) {
        r.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        r.written = info.ftLastWriteTime;
        r.cpr = cprContainer(head, got, r.size);
        r.readable = sha256File(file, r.sha256);
    }
    CloseHandle(file);
    return r;
}

static bool toWide(const std::string& utf8, std::wstring& out) {
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (n <= 0) return false;
    out.resize((size_t)n);
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), out.data(), n) == n;
}

static void jsonWide(FILE* f, const std::wstring* path) {
    if (!path) { fputs("null", f); return; }
    std::string utf8;
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path->data(), (int)path->size(), nullptr, 0,
                                      nullptr, nullptr);
    if (n > 0) {
        utf8.resize((size_t)n);
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path->data(), (int)path->size(), utf8.data(), n, nullptr,
                            nullptr);
    }
    automationKeyUtf8Json(f, n > 0 ? utf8.c_str() : nullptr);
}

static void emitFacts(FILE* f, const char* name, const FileFacts& x) {
    fprintf(f, ",\"%s\":{\"exists\":%s,\"readable\":%s,\"bytes\":%llu,\"cpr_container_valid\":%s,\"sha256\":", name,
            x.exists ? "true" : "false", x.readable ? "true" : "false", (unsigned long long)x.size,
            x.cpr ? "true" : "false");
    jsonNullable(f, x.readable ? x.sha256 : nullptr);
    fputc('}', f);
}

static bool sameWrite(const FileFacts& a, const FileFacts& b) {
    return CompareFileTime(&a.written, &b.written) == 0;
}

static bool readByte(uintptr_t at, unsigned char& v) { return nativeWindowContextRead(at, &v, 1); }

static bool hostRead(uintptr_t at, void* out, size_t n) { return nativeWindowContextRead(at, out, n); }

// Resolves the PSequencerApplication / derived Cubase application singleton and proves its type and called slots.
static uintptr_t application(uintptr_t image) {
    uintptr_t app = 0, vt = 0;
    if (!project_path_native::pointerAt(image + prof::applicationGlobal, 0, app) || !app ||
        !project_path_native::pointerAt(app, 0, vt) ||
        (vt != image + prof::applicationVtable && vt != image + prof::cubaseApplicationVtable))
        return 0;
    return app;
}

static bool profileReady(uintptr_t image, const char*& error) {
    const char* why = nullptr;
    if (!project_path_native::profile(image)) { error = "unsupported_native_project_path_profile"; return false; }
    if (!prof::verify(image, hostRead, &why)) { error = "unsupported_native_project_lifecycle_profile"; return false; }
    if (!p0_mixdown_destination::profile((const unsigned char*)image)) {
        error = "unsupported_native_FFile_constructor_profile";
        return false;
    }
    return true;
}

// Bound, named, on-disk source project for Save / Save Copy.
struct Bound {
    project_activation_candidate::Snapshot snap;
    project_path_native::Observation doc;
    unsigned char dirty = 0;
};

static const char* bindSource(NativeProjectActivationRuntime& runtime, const Request& req, Bound& out) {
    if (!project_path_native::readActive(runtime, req.root, out.snap)) return "active_project_identity_mismatch";
    if (!project_path_native::readDocument(runtime.image, out.snap.activeObject, out.doc))
        return "native_project_document_unreadable";
    if (!out.doc.file) return "unnamed_project_refused_no_save_dialog";
    if (!project_path_native::isProjectPath(out.doc.path)) return "native_project_file_is_not_an_absolute_cpr";
    uintptr_t vt = 0;
    if (!project_path_native::pointerAt(out.doc.arrangement, 0, vt) || vt != runtime.image + prof::arrangementVtable)
        return "arrangement_type_mismatch";
    if (!readByte(out.doc.arrangement + prof::arrangementDirtyOffset, out.dirty)) return "arrangement_dirty_unreadable";
    return nullptr;
}

static bool sameBinding(NativeProjectActivationRuntime& runtime, const Request& req, const Bound& before,
                        project_path_native::Observation& now) {
    project_activation_candidate::Snapshot snap;
    return project_path_native::readActive(runtime, req.root, snap) && snap.activeObject == before.snap.activeObject &&
           project_path_native::readDocument(runtime.image, snap.activeObject, now) &&
           now.arrangement == before.doc.arrangement && now.file == before.doc.file && now.path == before.doc.path;
}

using SaveDocument = bool (*)(void*, void*, void*);
using SetFile = void (*)(void*, void*);
using SetDirty = void (*)(void*);

static bool preamble(FILE* f, Action action, const char* arg, Request& req, NativeProjectActivationRuntime& runtime,
                     uintptr_t& app) {
    if (const char* bad = parse(action, arg, req)) { controlError(f, bad); return false; }
    if (req.pid != GetCurrentProcessId() || bridgeThread != GetCurrentThreadId()) {
        controlError(f, "project_lifecycle_pid_or_thread_mismatch");
        return false;
    }
    const char* error = nullptr;
    if (!profileReady(runtime.image, error)) { controlError(f, error); return false; }
    app = application(runtime.image);
    if (!app) { controlError(f, "native_application_singleton_type_mismatch"); return false; }
    return true;
}

static void saveProject(FILE* f, const char* arg) {
    Request req;
    NativeProjectActivationRuntime runtime;
    uintptr_t app = 0;
    if (!preamble(f, Action::Save, arg, req, runtime, app)) return;
    Bound src;
    if (const char* bad = bindSource(runtime, req, src)) { controlError(f, bad); return; }
    const FileFacts before = facts(src.doc.path);
    if (!before.exists || !before.readable) { controlError(f, "bound_cpr_missing_or_unreadable_on_disk"); return; }

    const bool native = ((SaveDocument)(runtime.image + prof::saveDocument))((void*)app, (void*)src.doc.arrangement, nullptr);

    project_path_native::Observation now;
    const bool bindingStable = sameBinding(runtime, req, src, now);
    unsigned char dirtyAfter = 0xff;
    readByte(src.doc.arrangement + prof::arrangementDirtyOffset, dirtyAfter);
    const FileFacts after = facts(src.doc.path);
    const bool shaChanged = before.readable && after.readable && strcmp(before.sha256, after.sha256) != 0;
    const bool writeObserved = after.exists && (!sameWrite(before, after) || shaChanged);
    const bool ok = native && bindingStable && writeObserved && after.cpr;
    fprintf(f, "\"ok\":%s,\"error\":", ok ? "true" : "false");
    jsonNullable(f, ok ? nullptr
                     : !native ? "native_save_returned_false"
                     : !bindingStable ? "source_binding_drifted"
                     : !writeObserved ? "no_disk_write_observed"
                                      : "written_file_is_not_a_cpr_container");
    fprintf(f, ",\"project_root\":\"%llx\",\"native_called\":\"0x%llx\",\"native_returned\":%s,\"path\":",
            (unsigned long long)req.root, (unsigned long long)prof::saveDocument, native ? "true" : "false");
    jsonWide(f, &src.doc.path);
    emitFacts(f, "before", before);
    emitFacts(f, "after", after);
    fprintf(f, ",\"sha_changed\":%s,\"write_observed\":%s,\"binding_stable\":%s,\"dirty_before\":%s,\"dirty_after\":",
            shaChanged ? "true" : "false", writeObserved ? "true" : "false", bindingStable ? "true" : "false",
            src.dirty ? "true" : "false");
    fputs(dirtyAfter == 0xff ? "null" : dirtyAfter ? "true" : "false", f);
    fputs(",\"dialog_path_used\":false,\"service_action_save_document_used\":false}", f);
}

static void saveCopy(FILE* f, const char* arg) {
    Request req;
    NativeProjectActivationRuntime runtime;
    uintptr_t app = 0;
    if (!preamble(f, Action::SaveCopy, arg, req, runtime, app)) return;
    std::wstring target;
    if (!toWide(req.pathUtf8, target) || !absoluteCprPath(target)) { controlError(f, "target_path_not_absolute_cpr"); return; }
    const size_t slash = target.find_last_of(L'\\');
    const std::wstring parent = target.substr(0, slash);
    const DWORD parentAttributes = GetFileAttributesW(parent.c_str());
    if (parentAttributes == INVALID_FILE_ATTRIBUTES || !(parentAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        controlError(f, "target_directory_missing");
        return;
    }
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) {
        controlError(f, "target_exists_overwrite_refused");
        return;
    }
    Bound src;
    if (const char* bad = bindSource(runtime, req, src)) { controlError(f, bad); return; }
    if (samePathInsensitive(target, src.doc.path)) { controlError(f, "target_is_source_project"); return; }
    const FileFacts sourceBefore = facts(src.doc.path);
    if (!sourceBefore.exists || !sourceBefore.readable) { controlError(f, "bound_cpr_missing_or_unreadable_on_disk"); return; }
    const char* fileError = nullptr;
    auto destination = p0_mixdown_destination::prepareLiteralFile((const unsigned char*)runtime.image, target, fileError);
    if (!destination.file) { controlError(f, fileError ? fileError : "target_FFile_construction_failed"); return; }

    auto* doc = (void*)src.doc.arrangement;
    auto* old = (BridgeUnknown*)src.doc.file;
    old->addRef();  // as the Back up worker does before rebinding
    ((SetFile)(runtime.image + prof::arrangementSetFile))(doc, destination.file.get());
    uintptr_t bound = 0;
    const bool rebound = project_path_native::pointerAt(src.doc.arrangement, prof::arrangementFileOffset, bound) &&
                         bound == (uintptr_t)destination.file.get();
    bool native = false;
    if (rebound) native = ((SaveDocument)(runtime.image + prof::saveDocument))((void*)app, doc, nullptr);
    // Restore unconditionally (keep-current-project semantics), then drop the extra reference.
    ((SetFile)(runtime.image + prof::arrangementSetFile))(doc, old);
    old->release();
    destination.file.reset();

    project_path_native::Observation now;
    const bool restored = sameBinding(runtime, req, src, now);
    unsigned char dirtyAfterSave = 0xff, dirtyFinal = 0xff;
    readByte(src.doc.arrangement + prof::arrangementDirtyOffset, dirtyAfterSave);
    bool dirtyReasserted = false;
    if (src.dirty && dirtyAfterSave == 0) {
        ((SetDirty)(runtime.image + prof::documentSetDirty))(doc);
        dirtyReasserted = true;
    }
    readByte(src.doc.arrangement + prof::arrangementDirtyOffset, dirtyFinal);
    const bool dirtyPreserved = dirtyFinal != 0xff && (dirtyFinal != 0) == (src.dirty != 0);

    const FileFacts sourceAfter = facts(src.doc.path);
    const FileFacts copy = facts(target);
    const bool sourceUnchanged = sourceAfter.readable && !strcmp(sourceBefore.sha256, sourceAfter.sha256) &&
                                 sameWrite(sourceBefore, sourceAfter);
    const bool ok = rebound && native && restored && dirtyPreserved && sourceUnchanged && copy.exists && copy.cpr;
    fprintf(f, "\"ok\":%s,\"error\":", ok ? "true" : "false");
    jsonNullable(f, ok ? nullptr
                     : !rebound ? "temporary_rebind_not_observed"
                     : !native ? "native_save_returned_false"
                     : !restored ? "source_binding_not_restored"
                     : !dirtyPreserved ? "source_dirty_state_not_preserved"
                     : !sourceUnchanged ? "source_cpr_changed"
                                        : "copy_missing_or_not_cpr_container");
    fprintf(f, ",\"project_root\":\"%llx\",\"native_called\":\"0x%llx\",\"native_returned\":%s,\"source_path\":",
            (unsigned long long)req.root, (unsigned long long)prof::saveDocument, native ? "true" : "false");
    jsonWide(f, &src.doc.path);
    fputs(",\"target_path\":", f);
    jsonWide(f, &target);
    emitFacts(f, "source_before", sourceBefore);
    emitFacts(f, "source_after", sourceAfter);
    emitFacts(f, "copy", copy);
    fprintf(f, ",\"temporary_rebind_observed\":%s,\"source_binding_restored\":%s,\"source_cpr_unchanged\":%s,"
               "\"dirty_before\":%s,\"dirty_after_save\":",
            rebound ? "true" : "false", restored ? "true" : "false", sourceUnchanged ? "true" : "false",
            src.dirty ? "true" : "false");
    fputs(dirtyAfterSave == 0xff ? "null" : dirtyAfterSave ? "true" : "false", f);
    fprintf(f, ",\"dirty_reasserted\":%s,\"dirty_preserved\":%s,\"partial_target_left\":%s,"
               "\"reopen_verified\":false,\"overwrite\":\"refuse\",\"dialog_path_used\":false}",
            dirtyReasserted ? "true" : "false", dirtyPreserved ? "true" : "false",
            (!ok && copy.exists) ? "true" : "false");
}

static bool findOpen(uintptr_t image, const project_activation_candidate::Snapshot& s, const std::wstring& path,
                     uintptr_t& root, bool& active) {
    for (int i = 0; i < s.count; ++i) {
        project_path_native::Observation doc;
        if (project_path_native::readDocument(image, s.rows[i].object, doc) && doc.file &&
            samePathInsensitive(doc.path, path)) {
            root = s.rows[i].root;
            active = s.rows[i].active;
            return true;
        }
    }
    return false;
}

struct ProjectStorageObservation {
    bool available = false;
    uint32_t closeFlags = 0;
    bool devicesCached = false;
};

static ProjectStorageObservation observeProjectStorage(uintptr_t image, uintptr_t object) {
    uintptr_t vt = 0, devices = 0;
    uint32_t flags = 0;
    if (!object || !project_path_native::pointerAt(object, 0, vt) || vt != image + prof::projectVtable ||
        !hostRead(object + prof::projectFlagsOffset, &flags, sizeof(flags)) ||
        !project_path_native::pointerAt(object, prof::projectDevicesArchiveOffset, devices)) return {};
    return {true, flags & prof::projectCloseFlags, devices != 0};
}

static void openProject(FILE* f, const char* arg) {
    Request req;
    NativeProjectActivationRuntime runtime;
    uintptr_t app = 0;
    if (!preamble(f, Action::Open, arg, req, runtime, app)) return;
    if (p0_rip_headless::pendingSerial()) {
        fputs("\"submitted\":false,", f);
        controlError(f, "finish_pending_render_in_place_before_opening_project");
        return;
    }
    std::wstring path;
    if (!toWide(req.pathUtf8, path) || !absoluteCprPath(path)) { controlError(f, "path_not_absolute_cpr"); return; }
    const FileFacts source = facts(path);
    if (!source.exists || !source.readable) { controlError(f, "project_file_missing_or_unreadable"); return; }
    if (!source.cpr) { controlError(f, "project_file_is_not_a_cpr_container"); return; }
    const auto before = runtime.snapshot();
    if (!before.available || before.busy || before.blocked) { controlError(f, "project_manager_not_idle"); return; }
    if (req.rootNone ? before.activeRoot != 0 : before.activeRoot != req.root) {
        controlError(f, "expected_active_root_mismatch");
        return;
    }
    uintptr_t existing = 0;
    bool existingActive = false;
    if (findOpen(runtime.image, before, path, existing, existingActive)) {
        controlError(f, "project_already_open_refused");
        return;
    }
    const char* fileError = nullptr;
    auto file = p0_mixdown_destination::prepareLiteralFile((const unsigned char*)runtime.image, path, fileError);
    if (!file.file) { controlError(f, fileError ? fileError : "source_FFile_construction_failed"); return; }

    unsigned char recentTrackingBefore = 0;
    if (!readByte(app + prof::recentFileTrackingOffset, recentTrackingBefore)) {
        controlError(f, "application_recent_file_tracking_unreadable");
        return;
    }
    const auto previousBefore = observeProjectStorage(runtime.image, before.activeObject);
    void* returned = openPreservingActiveProject(
        (void*)app, file.file.get(), recentTrackingBefore,
        (SetRecentFileTracking)(runtime.image + prof::setRecentFileTracking),
        (OpenDocument)(runtime.image + prof::openDocument));
    unsigned char recentTrackingAfter = 0;
    const bool trackingRestored = readByte(app + prof::recentFileTrackingOffset, recentTrackingAfter) &&
                                  recentTrackingAfter == recentTrackingBefore;
    file.file.reset();

    const auto after = runtime.snapshot();
    uintptr_t root = 0;
    bool active = false;
    const bool found = after.available && findOpen(runtime.image, after, path, root, active);
    const bool activated = found && after.activeRoot == root;
    uintptr_t previousObject = 0;
    if (before.activeObject && after.available) {
        for (int i = 0; i < after.count; ++i) {
            if (after.rows[i].object == before.activeObject && after.rows[i].root == before.activeRoot)
                previousObject = after.rows[i].object;
        }
    }
    const bool previousPreserved = !before.activeObject || previousObject;
    const auto previousAfter = observeProjectStorage(runtime.image, previousObject);
    const bool newCloseFlags = previousBefore.available && previousAfter.available &&
                               (previousAfter.closeFlags & ~previousBefore.closeFlags) != 0;
    const FileFacts sourceAfter = facts(path);
    const bool sourceUnchanged = sourceAfter.readable && !strcmp(source.sha256, sourceAfter.sha256);
    const bool ok = returned && found && activated && sourceUnchanged && trackingRestored &&
                    previousPreserved && !newCloseFlags;
    fprintf(f, "\"ok\":%s,\"error\":", ok ? "true" : "false");
    jsonNullable(f, ok ? nullptr
                     : !returned ? "native_open_returned_null"
                     : !found ? "opened_project_not_in_registry"
                     : !activated ? "opened_project_not_active"
                     : !sourceUnchanged ? "source_cpr_changed_during_open"
                     : !previousPreserved ? "previous_project_missing_after_open_inspect_only"
                     : newCloseFlags ? "previous_project_marked_for_close_inspect_only"
                                        : "application_recent_file_tracking_not_restored");
    fprintf(f, ",\"native_called\":\"0x%llx\",\"native_returned_document\":%s,\"path\":",
            (unsigned long long)prof::openDocument, returned ? "true" : "false");
    jsonWide(f, &path);
    emitFacts(f, "source", sourceAfter);
    fprintf(f, ",\"project_root_token\":");
    if (found) fprintf(f, "\"%llx\"", (unsigned long long)root); else fputs("null", f);
    fprintf(f, ",\"active\":%s,\"previous_active_root\":\"%llx\",\"active_root_after\":\"%llx\","
               "\"open_project_count_before\":%d,\"open_project_count_after\":%d,\"activation_question_skipped\":true,"
               "\"recent_file_tracking_restored\":%s,\"source_cpr_unchanged\":%s,\"dialog_path_used\":false,"
               "\"previous_project_still_open\":%s,\"previous_project_close_flags_before\":",
            activated ? "true" : "false", (unsigned long long)before.activeRoot, (unsigned long long)after.activeRoot,
            before.count, after.available ? after.count : -1, trackingRestored ? "true" : "false",
            sourceUnchanged ? "true" : "false", !before.activeObject || !after.available ? "null" :
            previousPreserved ? "true" : "false");
    if (previousBefore.available) fprintf(f, "%u", previousBefore.closeFlags); else fputs("null", f);
    fputs(",\"previous_project_close_flags_after\":", f);
    if (previousAfter.available) fprintf(f, "%u", previousAfter.closeFlags); else fputs("null", f);
    fputs(",\"previous_project_devices_cached_before\":", f);
    fputs(!previousBefore.available ? "null" : previousBefore.devicesCached ? "true" : "false", f);
    fputs(",\"previous_project_devices_cached_after\":", f);
    fputs(!previousAfter.available ? "null" : previousAfter.devicesCached ? "true" : "false", f);
    fputc('}', f);
}

}  // namespace p0_project_lifecycle
