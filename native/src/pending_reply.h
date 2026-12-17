#pragma once
#include <windows.h>
#include "bridge_reply_archive.h"
#include <memory>
#include <io.h>

// One UI-thread-owned reply. Re-publish bytes, never execute the handler again.
// The caller must not open/overwrite its temp while pending() is true.
class BridgePendingReply {
    friend class BridgeArchiveSlot;
    unsigned long long id_ = 0;
    unsigned attempts_ = 0;
    DWORD error_ = 0;
    DWORD pid_ = 0, thread_ = 0;
    bridge_reply_archive::Result archive_;
    // D106. Only the already formatted append stream is moved. No host object,
    // operation or callback may cross threads. The move-only owner also drains
    // when a handler aborts before publication. Never defer the BEFORE record.
    struct FinishJournal {
        static bool drain(FILE* f) noexcept {
            const bool written=!ferror(f)&&fflush(f)==0&&_commit(_fileno(f))==0;
            return fclose(f)==0&&written;
        }
        void operator()(FILE*f)const noexcept{if(f)drain(f);}
    };
    std::unique_ptr<FILE,FinishJournal> finish_;
    bool allowSlot_=false,allowVolume_=false,strictSlot_=false,failedJournal_=false,needsError_=false;
    unsigned long long commitUs_=0;
    const char* build_=nullptr;
    bool finishBeforeStage(const wchar_t*temp) noexcept {
        if(finish_){
            const auto t=nowUs();
            failedJournal_=!FinishJournal::drain(finish_.release());
            commitUs_=nowUs()-t;
            needsError_=failedJournal_&&strictSlot_;
        }
        // No successful slot result may be staged or renamed on a failed
        // commit. Rewrite only a private, not-yet-staged temp. If that fails,
        // retain this obligation for the next publication attempt.
        if(!needsError_)return true;
        FILE*out=nullptr;
        if(!temp||_wfopen_s(&out,temp,L"wb")||!out)return false;
        const bool ok=fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"build_id\":\"%s\","
            "\"ok\":false,\"submitted\":true,\"result_unknown\":true,\"receipt_id\":%llu,\"receipt_preserved\":true,"
            "\"automatic_retry\":false,\"error\":\"SetFx_after_journal_failed\"}",id_,pid_,thread_,build_,id_)>0&&
            !ferror(out)&&!fflush(out);
        if(fclose(out)!=0||!ok)return false;
        needsError_=false;
        return true;
    }
public:
    void directJournalOp(const char*op,const char*build) noexcept{
        if(!op||!build||!pending())return;
        build_=build;
        allowSlot_=!strncmp(op,"insert_plugin_suppress_editor_window:",sizeof("insert_plugin_suppress_editor_window:")-1)||
                   !strncmp(op,"load_instrument_suppress_editor_window:",sizeof("load_instrument_suppress_editor_window:")-1);
        allowVolume_=!strncmp(op,"set_mixer_volume_db:",sizeof("set_mixer_volume_db:")-1);
    }
    bool takeAfterJournal(FILE*f,unsigned long long request,bool slot) noexcept{
        if(!f||!request||request!=id_||attempts_||finish_||!build_||
           !(slot?allowSlot_:allowVolume_)||ferror(f)||GetCurrentThreadId()!=thread_)return false;
        strictSlot_=slot;finish_.reset(f);
        return true;
    }
    bool hasAfterJournal()const noexcept{return bool(finish_);}
    bool postJournalFailed()const noexcept{return failedJournal_;}
    unsigned long long postJournalUs()const noexcept{return commitUs_;}
    bool pending() const { return id_ != 0; }
    unsigned long long id() const { return id_; }
    unsigned attempts() const { return attempts_; }
    DWORD error() const { return error_; }
    const bridge_reply_archive::Result& archive() const { return archive_; }
    // Lifecycle termination abandons receipt delivery, never execution deduplication.
    unsigned long long discard() {
        const auto abandoned = id_;
        finish_.reset();allowSlot_=allowVolume_=strictSlot_=needsError_=false;build_=nullptr;
        id_ = 0; attempts_ = 0; error_ = 0;
        return abandoned;
    }
    bool ready(unsigned long long id) {
        if (!id || pending()) return false;
        allowSlot_=allowVolume_=strictSlot_=needsError_=failedJournal_=false;commitUs_=0;build_=nullptr;
        id_ = id; attempts_ = 0; error_ = 0; pid_=GetCurrentProcessId();thread_=GetCurrentThreadId();archive_={};stageUs_=renameUs_=archiveUs_=0;
        return true;
    }
    // Deploy 31: deferArchive=true copies the bytes into the archive, renames the reply into place, and leaves the
    // archive's flush/rename/prune to completeArchive() -- called by the caller AFTER it signalled the client.
    // Without it (recovery paths) both halves run here, as before. Phase durations are kept for the timing member.
    bool publish(const wchar_t* temp, const wchar_t* output, bool deferArchive = false) {
        if (!pending()) return true;
        ++attempts_;
        if(!finishBeforeStage(temp)){error_=ERROR_WRITE_FAULT;return false;}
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
