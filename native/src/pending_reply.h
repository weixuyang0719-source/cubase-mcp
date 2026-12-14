#pragma once
#include <windows.h>
#include "bridge_reply_archive.h"

// One UI-thread-owned reply. Re-publish bytes, never execute the handler again.
// The caller must not open/overwrite its temp while pending() is true.
class BridgePendingReply {
    friend class BridgeArchiveSlot;
    unsigned long long id_ = 0;
    unsigned attempts_ = 0;
    DWORD error_ = 0;
    DWORD pid_ = 0, thread_ = 0;
    bridge_reply_archive::Result archive_;
public:
    bool pending() const { return id_ != 0; }
    unsigned long long id() const { return id_; }
    unsigned attempts() const { return attempts_; }
    DWORD error() const { return error_; }
    const bridge_reply_archive::Result& archive() const { return archive_; }
    // Lifecycle termination abandons receipt delivery, never execution deduplication.
    unsigned long long discard() {
        const auto abandoned = id_;
        id_ = 0; attempts_ = 0; error_ = 0;
        return abandoned;
    }
    bool ready(unsigned long long id) {
        if (!id || pending()) return false;
        id_ = id; attempts_ = 0; error_ = 0; pid_=GetCurrentProcessId();thread_=GetCurrentThreadId();archive_={};stageUs_=renameUs_=archiveUs_=0;
        return true;
    }
    // Deploy 31: deferArchive=true copies the bytes into the archive, renames the reply into place, and leaves the
    // archive's flush/rename/prune to completeArchive() -- called by the caller AFTER it signalled the client.
    // Without it (recovery paths) both halves run here, as before. Phase durations are kept for the timing member.
    bool publish(const wchar_t* temp, const wchar_t* output, bool deferArchive = false) {
        if (!pending()) return true;
        ++attempts_;
        // Caller has completed fclose; archive these final bytes before singleton replace.
        // Archive failure never reexecutes a handler or suppresses its normal response.
        const unsigned long long t0 = nowUs();
        staged_ = bridge_reply_archive::stage(temp, output, pid_, thread_, id_);
        archive_ = staged_.r;
        const unsigned long long t1 = nowUs();
        stageUs_ = t1 - t0;
        const BOOL moved = MoveFileExW(temp, output, MOVEFILE_REPLACE_EXISTING);
        const DWORD moveError = moved ? 0 : GetLastError();
        renameUs_ = nowUs() - t1;
        if (!deferArchive) completeArchive();
        if (!moved) {
            error_ = moveError;
            return false;
        }
        id_ = 0; error_ = 0;
        return true;
    }
    void completeArchive() {
        const unsigned long long t0 = nowUs();
        if (staged_.active) archive_ = bridge_reply_archive::complete(staged_);
        archiveUs_ = nowUs() - t0;
    }
    unsigned long long stageUs() const { return stageUs_; }
    unsigned long long renameUs() const { return renameUs_; }
    unsigned long long archiveUs() const { return archiveUs_; }
private:
    bridge_reply_archive::Staged staged_;
    unsigned long long stageUs_ = 0, renameUs_ = 0, archiveUs_ = 0;
    static unsigned long long nowUs() {
        LARGE_INTEGER n{}, f{}; QueryPerformanceCounter(&n); QueryPerformanceFrequency(&f);
        return f.QuadPart ? (unsigned long long)(n.QuadPart / f.QuadPart * 1000000ull + (n.QuadPart % f.QuadPart) * 1000000ull / f.QuadPart) : 0ull;
    }
};
