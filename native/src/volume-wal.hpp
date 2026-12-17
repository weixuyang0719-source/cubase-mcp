#pragma once
#include <windows.h>
#include <io.h>
#include <cstdio>
#include <cmath>
#include <cstring>
// D149. Standalone fader/send volume only. No host object, operation dispatch
// or mutable project data reaches the I/O thread. No write may be submitted
// before an intent for EXACTLY that request has durably completed.
namespace volume_wal {
using U64 = unsigned long long;
struct Target {
    unsigned pid=0, serial=0;
    U64 root=0, epoch=0;
    float expected=0;
    double requested=0;
    int send=-1;
    const char* parse(const char* op) {
        int end=0, tail=0;
        if(!op || strlen(op)>512 ||
           sscanf_s(op,"set_mixer_volume_db:expected_pid=%u:expected_active_root=%llx:track_id=%llx-%u:expected_raw=%f:db=%lf%n",
                    &pid,&root,&epoch,&serial,&expected,&requested,&end)!=6 ||
           end<=0 || !pid||!root||!epoch||!serial||!std::isfinite(expected)||
           !std::isfinite(requested)||requested< -60||requested>6)
            return "invalid_mixer_volume_db_request";
        if(op[end] && (sscanf_s(op+end,":send_slot=%d%n",&send,&tail)!=1 ||
                       tail<=0 || op[end+tail] || send<0 || send>7))
            return "invalid_mixer_send_slot";
        return nullptr;
    }
};
struct Transport {
    bool playing=false, recording=false;
    double position=0;
    bool permits(const Transport& other) const noexcept {
        return recording==other.recording && playing==other.playing &&
               (playing || recording || position==other.position);
    }
};
static inline U64 now() noexcept {
    LARGE_INTEGER t{},f{};
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return f.QuadPart ? t.QuadPart/f.QuadPart*1000000ull+(t.QuadPart%f.QuadPart)*1000000ull/f.QuadPart : 0;
}
class Slot {
    enum : LONG { idle, writing, completed };
    volatile LONG state_=idle, stopping_=0;
    HANDLE thread_=nullptr, wake_=nullptr, pickup_=nullptr;
    wchar_t path_[1024]{},pluginPath_[1024]{};
    // D150. One mailbox, one thread, one in-flight row. Mode and bytes
    // are immutable until the completed release/acquire handshake.
    bool pluginEnabled_=false, plugin_=false, durable_=false;
    char row_[2048]{};
    size_t bytes_=0;
    FILE* file_=nullptr;
    U64 start_=0, opened_=0, flushed_=0, done_=0;
    // UI owner only from here onwards.
    U64 id_=0,queued_=0,enqueued_=0,issued_=0,reported_=0;
    char command_[513]{}, metadata_[480]{};
    bool consumed_=false;
    Transport prior_{};
    LONG state() noexcept {return InterlockedCompareExchange(&state_,idle,idle);}
    static void release(HANDLE& h) noexcept {if(h){CloseHandle(h);h=nullptr;}}
    static DWORD WINAPI run(void* ctx) noexcept {
        static_cast<Slot*>(ctx)->serve();return 0;
    }
    void serve() noexcept {
        while(WaitForSingleObject(wake_,INFINITE)==WAIT_OBJECT_0) {
            if(state()==writing){
                start_=now();
                FILE* f=nullptr;
                const bool opened=_wfopen_s(&f,plugin_?pluginPath_:path_,L"ab")==0 && f;
                opened_=now();
                const bool wrote=opened && fwrite(row_,1,bytes_,f)==bytes_ && !ferror(f) && fflush(f)==0;
                flushed_=now();
                const bool durable=wrote && _commit(_fileno(f))==0;
                durable_=durable;
                // The scoped plug-in contract includes fclose. Faders keep
                // their stream open for the existing completion handoff.
                if((plugin_ || !durable) && f){if(fclose(f)!=0)durable_=false;f=nullptr;}
                file_=f;
                done_=now();
                InterlockedExchange(&state_,completed);
                SetEvent(pickup_);
            }
            if(InterlockedCompareExchange(&stopping_,0,0) && state()!=writing)break;
        }
    }
public:
    Slot()=default;
    Slot(const Slot&)=delete;
    Slot& operator=(const Slot&)=delete;
    bool start(HANDLE pickup,const wchar_t* root) noexcept {
        if(thread_ || !pickup || state()!=idle || !root || wcsnlen(root,970)>=970)return false;
        wchar_t off[1024]{};
        swprintf_s(off,L"%lsbridge-volume-journal-sync.on",root);
        if(GetFileAttributesW(off)!=INVALID_FILE_ATTRIBUTES)return false;
        swprintf_s(path_,L"%lscontrol-journal.jsonl",root);
        swprintf_s(off,L"%lsbridge-plugin-journal-sync.on",root);
        pluginEnabled_=GetFileAttributesW(off)==INVALID_FILE_ATTRIBUTES;
        swprintf_s(pluginPath_,L"%lsscoped-plugin-load-journal.jsonl",root);
        const HANDLE p=GetCurrentProcess();
        if(!DuplicateHandle(p,pickup,p,&pickup_,EVENT_MODIFY_STATE,FALSE,0))return false;
        InterlockedExchange(&stopping_,0);
        wake_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(wake_)thread_=CreateThread(nullptr,0,run,this,0,nullptr);
        if(thread_)return true;
        release(wake_);release(pickup_);return false;
    }
    bool available()const noexcept{return thread_!=nullptr;}
    bool waiting() noexcept{return state()==writing;}
    U64 reserved()const noexcept{return id_;}
    bool submit(U64 id,const char* op,const Target& target,Transport transport,U64 entered=0) noexcept{
        if(!thread_ || !id || id_ || !op || strnlen(op,513)>512 || state()!=idle)return false;
        queued_=entered?entered:now();
        int n=snprintf(row_,sizeof row_,
            "{\"request\":%llu,\"kind\":\"mixer_volume_db\",\"phase\":\"intent\",\"pid\":%u,"
            "\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"send_slot\":%d,"
            "\"expected_raw\":%.9g,\"requested_db\":%.17g,\"requires_live_raw_match\":true}\n",
            id,target.pid,target.root,target.epoch,target.serial,target.send,double(target.expected),target.requested);
        if(n<=0 || size_t(n)>=sizeof row_)return false;
        return launch(id,op,transport,size_t(n),false);
    }
    bool acceptsPlugin()const noexcept{return available()&&pluginEnabled_;}
    bool pluginActive(U64 id)const noexcept{return active(id)&&plugin_;}
    bool submitPlugin(U64 id,const char* op,const char* row,Transport transport,U64 entered) noexcept{
        if(!acceptsPlugin() || !id || id_ || !op || strnlen(op,513)>512 || state()!=idle || !row)return false;
        const size_t len=strnlen(row,sizeof row_);
        if(!len || len>=sizeof row_ || row[len-1]!='\n')return false;
        queued_=entered?entered:now();
        memcpy(row_,row,len+1);
        return launch(id,op,transport,len,true);
    }
private:
    bool launch(U64 id,const char* op,Transport transport,size_t n,bool plugin) noexcept{
        plugin_=plugin;durable_=false;
        bytes_=size_t(n);strcpy_s(command_,op);prior_=transport;
        id_=id;consumed_=false;issued_=0;reported_=0;
        InterlockedExchange(&state_,writing);
        enqueued_=now();if(SetEvent(wake_))return true;
        InterlockedExchange(&state_,idle);id_=0;return false;
    }
public:
    // Called only after an acquire sees completed. Never execute a waiter
    // or a continuation from the worker thread.
    const char* authorize(U64 id,const char* op) noexcept {
        if(state()!=completed || !id || id!=id_ || issued_)return "volume_intent_not_available";
        const auto resumed=now();
        bool same=op && !strcmp(op,command_);
        const int n=snprintf(metadata_,sizeof metadata_,
            ",\"%s_journal_us\":{\"prepare_total\":%llu,\"worker\":%llu,\"open\":%llu,"
            "\"write_flush\":%llu,\"commit\":%llu,\"resume_wait\":%llu,\"enqueue_ui\":%llu,\"queue\":%llu},"
            "\"%s_intent_durable\":%s",plugin_?"plugin":"volume",
            resumed-queued_,done_-start_,opened_-start_,flushed_-opened_,done_-flushed_,
            resumed-done_,enqueued_-queued_,start_-enqueued_,plugin_?"plugin":"volume",durable_?"true":"false");
        if(n<0||size_t(n)>=sizeof metadata_)metadata_[0]=0;
        reported_=id;
        if(!same)return plugin_?"plugin_intent_request_changed":"volume_intent_request_changed";
        if(!durable_)return plugin_?"plugin_write_ahead_not_durable":"mixer_volume_write_ahead_not_durable";
        issued_=id;
        return nullptr;
    }
    bool active(U64 id) const noexcept {return id && id==id_;}
    const char* receipt(U64 id)const noexcept{return reported_==id?metadata_:"";}
    bool takePlugin(U64 id,const char* row,Transport fresh) noexcept{
        if(!pluginActive(id)||issued_!=id||consumed_||!row||state()!=completed||
           !durable_||!prior_.permits(fresh)||strcmp(row,row_))return false;
        consumed_=true;return true;
    }
    FILE* take(U64 id,const char* op,Transport fresh) noexcept{
        if(plugin_ || !active(id) || issued_!=id || consumed_ || !op || strcmp(op,command_) ||
            state()!=completed || !prior_.permits(fresh))return nullptr;
        consumed_=true;
        FILE* result=file_;file_=nullptr;
        return result;
    }
    void finish() noexcept {
        if(!id_ || state()!=completed)return;
        if(file_){fclose(file_);file_=nullptr;}
        id_=issued_=0;consumed_=false;
        InterlockedExchange(&state_,idle);
    }
    void stop() noexcept{
        if(thread_){
            InterlockedExchange(&stopping_,1);SetEvent(wake_);
            WaitForSingleObject(thread_,INFINITE);
            release(thread_);release(wake_);release(pickup_);
        }
        finish();
    }
};
static Slot writer;
}
