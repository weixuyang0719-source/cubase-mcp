#pragma once
#include "pending_reply.h"
#include <utility>
#include <type_traits>

// Only completed, closed response files cross the boundary. Never pass a
// handler, a broker, a window or a project reference to this worker.
// One in flight: the UI can return to Cubase while disk I/O is in progress,
// but it cannot reuse either file or run the next ordinary handler yet.
class BridgeArchiveSlot {
    enum : LONG { empty, submitted, complete };
    volatile LONG state_=empty, stopping_=0;
    HANDLE wake_=nullptr, thread_=nullptr, doorbell_=nullptr, response_=nullptr;
    unsigned long long id_=0, submittedAt_=0, publishedAt_=0, publishedUtc_=0;
    wchar_t temp_[1024]{}, output_[1024]{};
    BridgePendingReply work_;
    static_assert(std::is_nothrow_move_assignable<BridgePendingReply>::value);
    static DWORD WINAPI run(void* opaque) noexcept {
        static_cast<BridgeArchiveSlot*>(opaque)->serve();
        return 0;
    }
    LONG state() noexcept { return InterlockedCompareExchange(&state_,empty,empty); }
    void serve() noexcept {
        while (WaitForSingleObject(wake_, INFINITE)==WAIT_OBJECT_0) {
            if (state()==submitted) {
                const auto start=BridgePendingReply::nowUs();
                if (work_.publish(temp_,output_,true)) {
                    publishedAt_=BridgePendingReply::nowUs();
                    FILETIME stamp{};
                    GetSystemTimePreciseAsFileTime(&stamp);
                    const auto ticks=bridge_reply_archive::ticks(stamp);
                    publishedUtc_=ticks>116444736000000000ull ? (ticks-116444736000000000ull)/10ull : 0;
                    SetEvent(response_); // deliver before flushing, as in D97
                }
                // A failed singleton rename still archives the exact bytes.
                // The caller retains the pending identity for a later retry.
                work_.completeArchive();
                work_.archive_.queueUs=start-submittedAt_;
                work_.archive_.background=true;
                InterlockedExchange(&state_,complete);
                // Only use an owned event duplicate after releasing the slot.
                // A failed wake still has the ordinary UI timer as fallback.
                SetEvent(doorbell_);
            }
            // A second submit may have raced the tail of the first job.
            if (InterlockedCompareExchange(&stopping_,0,0) && state()!=submitted) break;
        }
    }
    static void release(HANDLE& h) noexcept { if (h) {CloseHandle(h); h=nullptr;} }
    static bool copyEvent(HANDLE in,HANDLE& result) noexcept {
        const HANDLE process=GetCurrentProcess();
        HANDLE h=nullptr;
        if (!DuplicateHandle(process,in,process,&h,EVENT_MODIFY_STATE,FALSE,0)) return false;
        result=h;
        return true;
    }
public:
    BridgeArchiveSlot() = default;
    BridgeArchiveSlot(const BridgeArchiveSlot&) = delete;
    BridgeArchiveSlot& operator=(const BridgeArchiveSlot&) = delete;
    bool start(HANDLE pickup,HANDLE response) noexcept {
        if (thread_ || state()!=empty || !pickup || !response) return false;
        if (!copyEvent(pickup,doorbell_)) return false;
        if (!copyEvent(response,response_)) {release(doorbell_);return false;}
        InterlockedExchange(&stopping_,0);
        wake_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (wake_) thread_=CreateThread(nullptr,0,run,this,0,nullptr);
        if (thread_) return true;
        release(wake_);release(doorbell_);release(response_);
        return false;
    }
    // On rejection the original publisher still owns the unchanged request.
    bool submit(BridgePendingReply& p,const wchar_t* temp,const wchar_t* output) noexcept {
        if (!thread_ || !p.pending() || !temp || !output || state()!=empty) return false;
        if (wcsnlen(temp,_countof(temp_))>=_countof(temp_) ||
            wcsnlen(output,_countof(output_))>=_countof(output_)) return false;
        wcscpy_s(temp_,temp); wcscpy_s(output_,output);
        id_=p.id();
        publishedAt_=publishedUtc_=0;
        work_=std::move(p);
        p.discard();
        submittedAt_=BridgePendingReply::nowUs();
        InterlockedExchange(&state_,submitted);
        if (SetEvent(wake_)) return true;
        InterlockedExchange(&state_,empty);
        p=std::move(work_);
        work_.discard();
        id_=0;
        return false;
    }
    // UI polls only. A zero id on success is an idle poll. Publication
    // timestamps remain available to the owner until its next submit.
    bool collect(BridgePendingReply& p,unsigned long long& id) noexcept {
        id=0;
        const LONG s=state();
        if (s==empty) return true;
        if (s!=complete) return false;
        p=std::move(work_);
        work_.discard();
        id=id_;
        id_=0;
        InterlockedExchange(&state_,empty);
        return true;
    }
    // Called on the UI owner before collect(). A full acquire is needed:
    // publishedAt_ still belongs to the worker while state_ is submitted.
    unsigned long long paintClock(unsigned long long previous) noexcept {
        return state()==complete && publishedAt_ ? publishedAt_ : previous;
    }
    unsigned long long publishedAt() const noexcept {return publishedAt_;}
    unsigned long long publishedUtc() const noexcept {return publishedUtc_;}
    const wchar_t* temp() const noexcept {return temp_;}
    const wchar_t* output() const noexcept {return output_;}
    // Explicit service termination only. No callbacks back into the UI.
    // A final collect is required before the next start.
    void shutdown() noexcept {
        if (!thread_) return;
        InterlockedExchange(&stopping_,1);
        SetEvent(wake_);
        WaitForSingleObject(thread_,INFINITE);
        release(thread_); release(wake_); release(doorbell_); release(response_);
    }
};
