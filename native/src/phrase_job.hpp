#pragma once
// A private per-pass completion page. The mailbox is still the only way to start.
// The reader can attest to the requested samples or abandon, never issue commands.
// Consume once on the UI thread, independently of the Python Play reply.
#include "phrase_tap.hpp"
#include <string_view>
namespace phrase_job {
enum Signal : LONG { waiting=0, ready=1, abandon=2, cleanup=3 };
enum Status : LONG { empty=0, active=1, claiming=2, submitted=3, rejected=4, lost=5,
    moved=6, unavailable=7, cancelled=8, denied=9, detached=10, uncertain=11, noEvidence=12 };
struct Spec {
    uint32_t magic, version, pid, owner, generation, reserved;
    uint64_t label, armed;
    double rate, origin, left, right;
    int64_t target;
    char uid[40];
};
struct Page {
    Spec in;
    volatile LONG signal, status;
    uint64_t id;
    double position;
    int64_t qpc;
    uint64_t serial;
    uint32_t epoch, witnessEpoch;
    uint64_t witnessSerial;
    int64_t lastSample;
    uint32_t flags;
    uint32_t spare;
    int64_t startQpc;
};
static_assert(sizeof(Spec)==120 && offsetof(Page,status)==124 && offsetof(Page,id)==128 &&
    offsetof(Page,witnessSerial)==168 && offsetof(Page,startQpc)==192 && sizeof(Page)<=256);
inline int64_t clockTick() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}
struct Transport {
    double position, left, right;
    bool playing, recording, cycle;
};
class Job {
    phrase_tap::Reader reader;
    Spec spec{};
    Page* page=nullptr;
    HANDLE owner=nullptr;
    uint64_t id=0;
    int64_t start=0, freq=0, cleanupSince=0;
    phrase_tap::Head head{};
    LONG signal() const { return InterlockedCompareExchange(&page->signal,0,0); }
    bool live() const {
        return owner && WaitForSingleObject(owner,0)==WAIT_TIMEOUT && page && page->id==id;
    }
    bool locatorMatch(const Transport& t) const {
        return !t.recording && !t.cycle && t.left==spec.left && t.right==spec.right &&
               std::isfinite(t.position);
    }
    bool current() {
        if(!live() || !reader.poll(head))return false;
        if(head.serial==spec.armed)return true;
        // The actual native Start gate has already witnessed the exact cursor.
        // ASIO Guard prefetch can start several blocks BEFORE it. Require
        // contiguous coverage through the cursor, not equality with block one.
        const double lead=spec.origin*spec.rate-double(reader.first());
        return lead>=-1.1 && (reader.firstPrefetch() || lead<=1.1);
    }
public:
    bool pending() const {return page!=nullptr;}
    void close(Status state) {
        if(page){
            InterlockedExchange(&page->status,state);
            UnmapViewOfFile(page); page=nullptr;
        }
        if(owner){ CloseHandle(owner); owner=nullptr; }
        reader.close(); head={};
    }
    bool open(std::string_view token,uint64_t requestId){
        if(page || token.size()!=32 || !requestId)return false;
        wchar_t name[80]=L"Local\\CubasePhrase-";
        size_t at=wcslen(name);
        for(char ch:token) {
            if(!(('0'<=ch&&ch<='9')||('a'<=ch&&ch<='f')))return false;
            name[at++]=wchar_t(ch);
        }
        HANDLE h=OpenFileMappingW(FILE_MAP_WRITE|FILE_MAP_READ,FALSE,name);
        if(!h)return false;
        Page* view=static_cast<Page*>(MapViewOfFile(h,FILE_MAP_WRITE|FILE_MAP_READ,0,0,256));
        CloseHandle(h);
        if(!view)return false;
        spec=view->in;
        if(spec.magic!=0x37395043u || spec.version!=1 || spec.pid!=GetCurrentProcessId() ||
           !spec.owner || spec.reserved || !std::isfinite(spec.rate) || spec.rate<1 ||
           !std::isfinite(spec.origin) || !std::isfinite(spec.left) || !std::isfinite(spec.right) ||
           !(spec.target>spec.origin*spec.rate) || view->signal!=waiting || view->status!=empty ||
           view->id!=0) {UnmapViewOfFile(view);return false;}
        phrase_tap::Source src{};
        src.host=spec.pid; src.owner=spec.owner; src.generation=spec.generation;
        src.rate=spec.rate; src.armed=spec.armed; src.label=spec.label;
        static_assert(sizeof(src.uid)==40 && sizeof(spec.uid)==40);
        for(size_t i=0;i<40;++i)src.uid[i]=spec.uid[i];
        LARGE_INTEGER f{};
        page=view; id=requestId; page->id=id;
        if(!QueryPerformanceFrequency(&f) || f.QuadPart<=0 || !reader.arm(src) ||
           !(owner=OpenProcess(SYNCHRONIZE,FALSE,spec.owner))){
            close(rejected);return false;
        }
        freq=f.QuadPart;cleanupSince=0;
        return true;
    }
    bool startGate(const Transport& t) {
        if(!page || !locatorMatch(t) || t.playing ||
           std::abs(t.position-spec.origin)*spec.rate>1.1 || !current() ||
           head.serial!=spec.armed || signal()!=waiting)return false;
        page->startQpc=start=clockTick();
        return true;
    }
    void accepted() {InterlockedExchange(&page->status,active);}
    // No timer-based Stop. A valid audio witness or an explicit cancellation
    // from this client and a second fresh check at dispatch are both required.
    template<class Attempt>
    void poll(Attempt attempt) {
        if(!page)return;
        LONG why=signal();
        if(why==abandon){close(cancelled);return;}
        if(!current()){close(lost);return;}
        if(why==waiting)return;
        if(why!=ready && why!=cleanup){close(rejected);return;}
        if(why==cleanup && (head.serial==spec.armed || head.end<spec.origin*spec.rate-1.1)) {
            // Cancellation can precede the first callback. Remain idle until a
            // matching block arrives. Without it there is no owned Stop.
            const auto now=clockTick();
            if(!cleanupSince)cleanupSince=now;
            if(now-cleanupSince>=freq)close(noEvidence);
            return;
        }
        if(why==ready && (head.serial<=spec.armed || head.end<spec.target ||
            page->witnessSerial<=spec.armed || head.serial<page->witnessSerial ||
            head.epoch!=page->witnessEpoch)){close(lost);return;}
        bool claimed=false;
        if(head.serial>spec.armed && double(reader.first())<spec.origin*spec.rate-1.1)
            page->flags=reader.firstPrefetch()?3u:1u;
        auto permit=[&](const Transport& t){
            if(claimed || !current() || signal()!=why || !locatorMatch(t) || !t.playing)return false;
            const double dt=double(clockTick()-start)/double(freq);
            if(t.position<spec.origin-1.1/spec.rate || t.position>spec.origin+dt+.5)return false;
            if(head.serial>spec.armed) {
                double allowed=4.*head.frames/spec.rate;
                if(allowed<.5)allowed=.5;
                if(std::abs(t.position-double(head.end)/spec.rate)>allowed+head.age)return false;
            }
            if(InterlockedCompareExchange(&page->status,claiming,active)!=active)return false;
            // Claim once, then resolve a concurrent withdrawal before dispatch.
            if(signal()!=why || !live())return false;
            claimed=true;
            page->position=t.position; page->serial=head.serial; page->epoch=head.epoch;
            page->lastSample=head.end; page->qpc=clockTick();
            return true;
        };
        Status refusal=moved;
        const bool ok=attempt(permit,refusal);
        close(!claimed ? refusal : ok ? submitted : denied);
    }
};
} // namespace phrase_job
