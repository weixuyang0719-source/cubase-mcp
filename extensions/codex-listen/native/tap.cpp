#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstchannelcontextinfo.h"
#include <windows.h>
#include <objbase.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <algorithm>
#include <immintrin.h>
#include <type_traits>
using namespace Steinberg;
using namespace Steinberg::Vst;
using U=unsigned long long;
namespace {
constexpr size_t slots=65536, page=4096;
struct Control {
    volatile LONG64 request, ack; // high 32 bits: requesting server PID, low: command nonce (odd=on)
    DWORD host, owner, generation, error;
    double rate;
    volatile LONG64 labelSeq;
    wchar_t label[256];
};
struct Header {
    U capacity;
    volatile LONG64 reserved, published, status, discontinuity, alive, labelAtBlock;
};
struct Block {
    U id, offset; int64 project, continuous, stamp;
    double qn, bar, begin, end, tempo;
    int32 num,den,frames,channels;
    uint32 flags, epoch;
};
static_assert(sizeof(Block)==104 && offsetof(Control,label)==48);
struct Ring {
    HANDLE file=nullptr,owner=nullptr; Header* h=nullptr;
    Block* meta=nullptr;float* data=nullptr;
    ~Ring(){ if(h){InterlockedExchange64(&h->alive,0);UnmapViewOfFile(h);}
             if(file) CloseHandle(file);if(owner) CloseHandle(owner); }
};
class Tap final:public SingleComponentEffect, public ChannelContext::IInfoListener {
    Control* ctl=nullptr;
    wchar_t key[90]{},label[256]{};
    HANDLE file=nullptr,marker=INVALID_HANDLE_VALUE,event=nullptr;
    PTP_WAIT waiter=nullptr; SRWLOCK gate=SRWLOCK_INIT;
    bool exiting=false;
    std::atomic<Ring*> active{nullptr}; std::atomic<unsigned> readers{0};
    std::atomic<unsigned> epoch{0}; int lastState=0;
    static_assert(std::atomic<Ring*>::is_always_lock_free);
    void drop(){
        auto* r=active.exchange(nullptr);
        if(r){while(readers.load()!=0)SwitchToThread();delete r;}
        ctl->owner=0;
    }
    DWORD arm(DWORD pid){
        if(ctl->owner)return ctl->owner==pid?0:ERROR_BUSY;
        auto r=new(std::nothrow) Ring();
        if(!r)return ERROR_OUTOFMEMORY;
        auto fail=[&](){DWORD e=GetLastError();delete r;return e?e:ERROR_GEN_FAILURE;};
        r->owner=OpenProcess(SYNCHRONIZE,FALSE,pid);if(!r->owner)return fail();
        wchar_t name[120];swprintf_s(name,L"%s-%lu",key,++ctl->generation);
        U cap=U(std::ceil(ctl->rate*32.0));
        U size=page+slots*sizeof(Block)+cap*8;
        r->file=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,DWORD(size>>32),DWORD(size),name);
        if(!r->file||GetLastError()==ERROR_ALREADY_EXISTS)return fail();
        r->h=(Header*)MapViewOfFile(r->file,FILE_MAP_ALL_ACCESS,0,0,size);
        if(!r->h)return fail();
        memset(r->h,0,size); // pre-touch on the control worker
        r->h->capacity=cap;r->h->alive=1;
        r->meta=(Block*)((char*)r->h+page);r->data=(float*)(r->meta+slots);
        ctl->owner=pid;active.store(r);return 0;
    }
    static void CALLBACK work(PTP_CALLBACK_INSTANCE,void* obj,PTP_WAIT,TP_WAIT_RESULT){
        auto t=static_cast<Tap*>(obj);auto c=t->ctl;
        auto r=t->active.load();
        if(r && WaitForSingleObject(r->owner,0)!=WAIT_TIMEOUT)t->drop();
        auto cmd=InterlockedCompareExchange64(&c->request,0,0);
        if(cmd!=c->ack){
            DWORD pid=DWORD(U(cmd)>>32);
            c->error=0;
            if(cmd&1)c->error=t->arm(pid);
            else t->drop(); // any authorised controller may turn capture off
            InterlockedExchange64(&c->ack,cmd);
        }
        AcquireSRWLockExclusive(&t->gate);
        LARGE_INTEGER dt;dt.QuadPart=-5000000;
        if(!t->exiting)SetThreadpoolWait(t->waiter,t->event,t->active.load()?reinterpret_cast<FILETIME*>(&dt):nullptr);
        ReleaseSRWLockExclusive(&t->gate);
    }
    void close(){
        if(waiter){
            AcquireSRWLockExclusive(&gate);exiting=true;SetThreadpoolWait(waiter,nullptr,nullptr);ReleaseSRWLockExclusive(&gate);
            WaitForThreadpoolWaitCallbacks(waiter,TRUE);CloseThreadpoolWait(waiter);waiter=nullptr;
        }
        if(ctl){drop();ctl->host=0;UnmapViewOfFile(ctl);ctl=nullptr;}
        if(marker!=INVALID_HANDLE_VALUE){CloseHandle(marker);marker=INVALID_HANDLE_VALUE;}
        if(event){CloseHandle(event);event=nullptr;}
        if(file){CloseHandle(file);file=nullptr;}
    }
    void open(){
        if(ctl||!std::isfinite(processSetup.sampleRate)||processSetup.sampleRate<1)return;
        GUID g{};if(FAILED(CoCreateGuid(&g)))return;
        wchar_t id[48],path[1024],tmp[640],ev[112];
        if(!StringFromGUID2(g,id,48))return;
        DWORD n=GetTempPathW(640,tmp);if(!n||n>=640)return;
        swprintf_s(path,L"%sCubaseListen-%s.tap",tmp,id);
        swprintf_s(key,L"Local\\CubaseListen-%s",id);swprintf_s(ev,L"%s-change",key);
        file=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,page,key);
        if(!file||GetLastError()==ERROR_ALREADY_EXISTS){close();return;}
        ctl=(Control*)MapViewOfFile(file,FILE_MAP_ALL_ACCESS,0,0,page);
        event=CreateEventW(nullptr,FALSE,FALSE,ev);
        if(!ctl||!event){close();return;}
        ctl->host=GetCurrentProcessId();ctl->rate=processSetup.sampleRate;
        memcpy(ctl->label,label,sizeof(label));exiting=false;
        waiter=CreateThreadpoolWait(work,this,nullptr);if(!waiter){close();return;}
        SetThreadpoolWait(waiter,event,nullptr);
        marker=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
        if(marker==INVALID_HANDLE_VALUE)close();
    }
public:
    ~Tap() override{close();}
    REFCOUNT_METHODS(SingleComponentEffect)
    tresult PLUGIN_API queryInterface(const TUID _iid,void** obj) override{
        DEF_INTERFACE(ChannelContext::IInfoListener)
        return SingleComponentEffect::queryInterface(_iid,obj);
    }
    tresult PLUGIN_API setChannelContextInfos(IAttributeList* list) override{
        String128 name{};
        if(list&&list->getString(ChannelContext::kChannelNameKey,name,sizeof(name))==kResultTrue){
            name[127]=0;memcpy(label,name,sizeof(name));
            if(ctl && memcmp(ctl->label,label,sizeof(label))){InterlockedIncrement64(&ctl->labelSeq);memcpy(ctl->label,label,sizeof(label));
                ++epoch;InterlockedIncrement64(&ctl->labelSeq);}
        }
        return kResultOk;
    }
    tresult PLUGIN_API initialize(FUnknown* host)override{
        auto v=SingleComponentEffect::initialize(host);if(v!=kResultOk)return v;
        addAudioInput(STR16("In"),SpeakerArr::kStereo);addAudioOutput(STR16("Out"),SpeakerArr::kStereo);
        processContextRequirements.needContinousTimeSamples().needProjectTimeMusic().needBarPositionMusic()
            .needTempo().needTimeSignature().needCycleMusic().needTransportState();
        return kResultOk;
    }
    tresult PLUGIN_API terminate()override{close();return SingleComponentEffect::terminate();}
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* in,int32 ni,SpeakerArrangement* out,int32 no)override{
        if(ni!=1||no!=1||!in||!out||*in!=*out||(*in!=SpeakerArr::kStereo&&*in!=SpeakerArr::kMono))return kResultFalse;
        return SingleComponentEffect::setBusArrangements(in,ni,out,no);
    }
    tresult PLUGIN_API canProcessSampleSize(int32 k)override{return k==kSample32||k==kSample64?kResultTrue:kResultFalse;}
    tresult PLUGIN_API setActive(TBool state)override{if(state)open();else close();return kResultOk;}
    tresult PLUGIN_API setProcessing(TBool state)override{++epoch;return kResultOk;}
    template<class T>void fill(ProcessData& d, T** in, T** out){
        int ch=d.inputs[0].numChannels;auto n=d.numSamples;
        for(int i=0;i<ch;++i)if(out[i]!=in[i])memcpy(out[i],in[i],n*sizeof(T));
        d.outputs[0].silenceFlags=d.inputs[0].silenceFlags;
        // Reader count protects the second load. Only the control worker waits on drop.
        if(!active.load(std::memory_order_relaxed))return;
        readers.fetch_add(1);
        if(auto r=active.load()){
            auto h=r->h;auto c=d.processContext;
            int st=d.processMode==kOffline?3:!c?4:!(c->state&ProcessContext::kPlaying)?2:1;
            if(U(n)>h->capacity)st=5;
            if(st!=lastState){++epoch;lastState=st;}
            h->status=st;
            if(st==1){
                U id=h->published+1;
                auto& b=r->meta[(id-1)%slots];U off=id==1?0:h->reserved;
                // Reserve before overwrite. Readers recheck after copying and reject lapped slices.
                InterlockedExchange64(&h->reserved,off+n);
                LARGE_INTEGER stamp;QueryPerformanceCounter(&stamp);
                b={id,off,c->projectTimeSamples,c->continousTimeSamples,stamp.QuadPart,
                   c->projectTimeMusic,c->barPositionMusic,c->cycleStartMusic,c->cycleEndMusic,
                   c->tempo,c->timeSigNumerator,c->timeSigDenominator,n,ch,c->state | (d.processMode==kPrefetch?0x80000000u:0u),epoch.load()};
                U pos=off%h->capacity;
                const int first=int(std::min<U>(n,h->capacity-pos));
                auto interleave=[&](float* dst,int at,int count){
                    const T* left=in[0]+at;const T* right=in[ch-1]+at;
                    int j=0;
                    if constexpr(std::is_same_v<T,float>){
                        for(;j+4<=count;j+=4){
                            const __m128 l=_mm_loadu_ps(left+j),r=_mm_loadu_ps(right+j);
                            _mm_storeu_ps(dst+2*j,_mm_unpacklo_ps(l,r));
                            _mm_storeu_ps(dst+2*j+4,_mm_unpackhi_ps(l,r));
                        }
                    }
                    for(;j<count;++j){
                        dst[j*2]=float(left[j]);dst[j*2+1]=float(right[j]);
                    }
                };
                interleave(r->data+pos*2,0,first);
                if(first<n)interleave(r->data,first,n-first);
                h->labelAtBlock=ctl->labelSeq;
                InterlockedExchange64(&h->published,id);
            }else if(st==5)++h->discontinuity;
        }
        readers.fetch_sub(1);
    }
    tresult PLUGIN_API process(ProcessData& d)override{
        if(d.numSamples<=0||!d.numInputs||!d.numOutputs)return kResultOk;
        if(d.inputs[0].numChannels!=d.outputs[0].numChannels||d.inputs[0].numChannels<1)return kResultFalse;
        if(d.symbolicSampleSize==kSample32)fill(d,d.inputs[0].channelBuffers32,d.outputs[0].channelBuffers32);
        else fill(d,d.inputs[0].channelBuffers64,d.outputs[0].channelBuffers64);
        return kResultOk;
    }
    static FUnknown* make(void*){return static_cast<IComponent*>(new Tap);}
};
const FUID cid(0x9A3821E7,0xC12641BD,0x9935A56C,0x113DED70);
}
BEGIN_FACTORY_DEF("Local Studio","", "")
DEF_CLASS2(INLINE_UID_FROM_FUID(cid),PClassInfo::kManyInstances,kVstAudioEffectClass,
           "Cubase Listen",0,"Fx|Tools","1.0.0",kVstVersionString,Tap::make)
END_FACTORY