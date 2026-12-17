#include "bridge-edit-ambient.hpp"
// Pinned Cubase 15.0.6.139 layout. Never use the MixConsole filtered-history wrapper.
// Deploy 23: count VirtualQuery calls of the two hot read guards (readableNative, nativeWindowContextSpan) so a
// capture can report how many it made and how long they took. Counting only; the guards are unchanged.
static unsigned long long nativeVirtualQueryCount=0,nativeVirtualQueryTicks=0,nativeVirtualQueryHits=0;
// Deploy 24: measured on build 23 -- VirtualQuery costs ~30 us per call in Cubase's address space (~170 us in a
// long-running session) and is essentially ALL of a graph capture (~580 calls per Audio event) and ~half of a channel
// automation capture. Inside an explicit read-only stretch on the bridge (UI) thread that pumps no messages, the
// answer for a COMMITTED region is remembered for at most 100 ms and reused for addresses inside it; the callers
// still apply their own State/Protect checks to the remembered answer. Never: other threads, uncommitted/guard/no-access
// regions, after a write (the stretch is cleared before every submit and suspended after the automation memo ends).
// Build 53 (session-age slowdown): 256 entries (was 64). A 2,000-row MIDI edit touches event objects spread over more
// heap regions than 64; round-robin eviction made every row re-query (VirtualQuery ~30 us early, ~170 us late).
constexpr unsigned kNativeRegionCacheEntries=256;
// D103. Direct hint into the existing bounded ring, never a new source of region
// information. Windows x64 query boundaries are page-aligned. Only reuse on the
// exact same page inside the exact same query set, while still inside the old
// interval and lifetime. Every insertion, reset and suspension invalidates hits.
struct NativeRegionCache{
    unsigned depth=0;bool suspended=false;DWORD thread=0;unsigned n=0,next=0;
    struct Hint{unsigned long long epoch=0;uintptr_t page=0;unsigned row=0;};
    static constexpr unsigned hints=1024;
    unsigned long long epoch=1;
    Hint recent[hints]{};
    Hint& cachedPage(uintptr_t page) {
        const auto index=(page^(page>>10))&(hints-1);
        if(index>=hints)return recent[0];
        return recent[index];
    }
    void invalidateHints() noexcept { if(!++epoch){for(auto&x:recent)x=Hint{};epoch=1;} }
    struct Entry{uintptr_t base=0,end=0;ULONGLONG tick=0;MEMORY_BASIC_INFORMATION info{};}e[kNativeRegionCacheEntries];
};
static NativeRegionCache nativeRegionCache;
// Build 48: one serial per OUTERMOST read stretch. NativePinMemo below is valid only inside the stretch it was filled in.
static unsigned long long nativeReadStretchSerial=0;
static void clearNativeRegionCache(){nativeRegionCache.n=0;nativeRegionCache.next=0;nativeRegionCache.invalidateHints();}
static void suspendNativeRegionCache(){clearNativeRegionCache();nativeRegionCache.suspended=true;}
struct NativeRegionCacheScope{
    bool active=false;
    NativeRegionCacheScope(){auto&c=nativeRegionCache;const DWORD t=GetCurrentThreadId();
        if(c.depth==0){c.thread=t;c.suspended=false;clearNativeRegionCache();++nativeReadStretchSerial;}
        if(c.thread==t){++c.depth;active=true;}}
    ~NativeRegionCacheScope(){auto&c=nativeRegionCache;if(active&&c.depth&&--c.depth==0){clearNativeRegionCache();c.suspended=false;c.thread=0;}}
    NativeRegionCacheScope(const NativeRegionCacheScope&)=delete;NativeRegionCacheScope&operator=(const NativeRegionCacheScope&)=delete;
};
// Build 48 (MIDI edit time): a code-byte pin check (PE bytes of a host function or vtable slot) gives the same answer
// for the whole read stretch -- host code is not patched while the bridge thread reads without pumping messages. The
// memo answers from the first check of the CURRENT stretch only; outside a stretch, or in another stretch, or after
// the stretch was suspended, it re-checks. Before build 48 the MIDI snapshots re-ran a dozen pins PER EVENT.
// R70 (build 49): force the read cache off without relying on any destructor: depth 0, cache cleared, NEW serial (so
// every NativePinMemo re-checks). Returns true when a stretch was still open (only possible after a fault skipped the
// scope destructors). Called at the start of every top-level request and from the fault filter.
// R75 (build 50): the reset touches the cache only on the thread that owns the open stretch, or when no stretch is
// open. A fault on any other thread (a host callback, a worker) leaves the bridge thread's stretch alone: that
// thread's own reset (next request start / its own fault) clears it.
static bool nativeReadCacheResetAllowed(){auto&c=nativeRegionCache;return c.depth==0||c.thread==GetCurrentThreadId();}
static bool nativeReadCacheForceReset(){auto&c=nativeRegionCache;if(!nativeReadCacheResetAllowed())return false;const bool was=c.depth!=0;c.depth=0;c.suspended=false;c.thread=0;clearNativeRegionCache();++nativeReadStretchSerial;return was;}
static void nativeReadCacheResetVoid(){nativeReadCacheForceReset();}
static const bool nativeReadCacheResetHooked=(bridge_edit::readCacheResetHook()=&nativeReadCacheResetVoid,true);
// Build 54 (Round 20 follow-up): every cached read window runs under SEH. A fault inside one (e.g. through a region
// answer remembered from before the host decommitted it) becomes a clean refusal of THAT request with nothing submitted
// -- never an unhandled fault in Cubase. The cache is force-reset on the fault. Outside a transaction the fault is kept
// in its own record (it does not taint later requests); inside a transaction item it is recorded as the item's host
// fault (bridge_edit::sehFilter), as every other host fault there. Objects of the skipped frames are not destroyed
// (/EHsc): at worst a few host references leak for that request -- never a crash.
// build 54.1 (Round 21 MEDIUM): hostCode = the faulting instruction is NOT in this bridge DLL (Cubase's own code, another
// host module, or no module): Cubase may have been interrupted half way through its own update, so the reply wrapper
// taints the bridge (writes refused until Cubase restarts, reads stay allowed), as a transaction does after an
// unknown-state fault. A fault inside the bridge's own reader (a stale pointer it dereferenced) changes nothing in Cubase.
struct NativeWindowFault{unsigned long long count=0,hostCount=0;unsigned long code=0;unsigned long long addressRva=0,address=0;const char*where=nullptr;bool hostCode=false;};
static bool nativeAddressInBridge(unsigned long long a){
    HMODULE mine=nullptr,at=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&nativeAddressInBridge),&mine))return false;
    if(!a||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(a)),&at))return false;
    return at==mine;
}
static NativeWindowFault nativeWindowLastFault;
static int nativeWindowFilter(EXCEPTION_POINTERS*e,const char*where){
    const unsigned long code=e&&e->ExceptionRecord?e->ExceptionRecord->ExceptionCode:0;
    if(code==EXCEPTION_STACK_OVERFLOW||code==EXCEPTION_BREAKPOINT||code==EXCEPTION_SINGLE_STEP||code==bridge_edit::kFaultAbort||code==0xE06D7363UL/*C++ exception: its own handlers*/)return EXCEPTION_CONTINUE_SEARCH;
    if(bridge_edit::itemDepth()>0)return bridge_edit::sehFilter(e,where);
    auto&f=nativeWindowLastFault;++f.count;f.code=code;f.where=where;
    const auto image=reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr));const auto a=reinterpret_cast<unsigned long long>(e&&e->ExceptionRecord?e->ExceptionRecord->ExceptionAddress:nullptr);
    f.addressRva=a>image&&a-image<0x10000000ULL?a-image:0;f.address=a;f.hostCode=!nativeAddressInBridge(a);if(f.hostCode)++f.hostCount;
    nativeReadCacheForceReset();return EXCEPTION_EXECUTE_HANDLER;
}
static bool nativeGuardedCall(void(*fn)(void*),void*arg,const char*where){
    __try{fn(arg);return true;}__except(nativeWindowFilter(GetExceptionInformation(),where)){nativeReadCacheForceReset();return false;}
}
template<class F>static bool nativeGuardedWindow(F&body,const char*where){return nativeGuardedCall([](void*p){(*static_cast<F*>(p))();},&body,where);}
// build 54.1: the reply member for the window faults of one request (empty when none): the last fault's code, absolute
// address, Cubase-image RVA (0 = outside Cubase15.exe), site, and whether any fault of this request was in host code.
static std::string nativeWindowFaultMember(unsigned long long countBefore,unsigned long long hostBefore){
    const auto&w=nativeWindowLastFault;if(w.count==countBefore)return std::string();
    auto hex=[](unsigned long long v,int width){std::string s;for(int k=width-1;k>=0;--k){const unsigned n=unsigned((v>>(4*k))&15);s.push_back(char(n<10?'0'+n:'A'+n-10));}return "\"0x"+s+"\"";};
    const bool host=w.hostCount!=hostBefore;
    return std::string(",\"window_fault\":{\"code\":")+hex(w.code,8)+",\"address\":"+hex(w.address,16)+",\"address_rva\":"+hex(w.addressRva,8)+
           ",\"where\":\""+(w.where?w.where:"")+"\",\"faults_this_request\":"+std::to_string(w.count-countBefore)+
           ",\"in_host_code\":"+(host?"true":"false")+",\"writes_blocked_until_cubase_restarts\":"+(host?"true":"false")+"}";
}
static bool nativeReadStretchActive(){auto&c=nativeRegionCache;return c.depth&&!c.suspended&&c.thread==GetCurrentThreadId();}
struct NativePinMemo{
    unsigned long long serial=0;const void*key=nullptr;bool ok=false;
    template<class Check> bool get(const void*k,Check check){
        if(nativeReadStretchActive()&&serial==nativeReadStretchSerial&&key==k)return ok;
        const bool r=check();
        if(nativeReadStretchActive()){serial=nativeReadStretchSerial;key=k;ok=r;}
        return r;
    }
};
static SIZE_T countedVirtualQuery(const void* pointer,MEMORY_BASIC_INFORMATION* region){
    auto&c=nativeRegionCache;const bool usable=c.depth&&!c.suspended&&c.thread==GetCurrentThreadId();
    ULONGLONG now=0;
    if(usable){now=GetTickCount64();const uintptr_t a=reinterpret_cast<uintptr_t>(pointer);
        const auto page=a>>12;
        auto&hint=c.cachedPage(page);
        if(hint.epoch==c.epoch&&hint.page==page&&hint.row<c.n&&hint.row<kNativeRegionCacheEntries){
            const auto&x=c.e[hint.row];
            if(a>=x.base&&a<x.end&&now-x.tick<100){*region=x.info;++nativeVirtualQueryHits;return sizeof(*region);}
        }
        // Misses retain the original newest-first precedence.
        for(unsigned k=0;k<c.n&&k<kNativeRegionCacheEntries;++k){const unsigned i=(c.next+kNativeRegionCacheEntries-1-k)%kNativeRegionCacheEntries;auto&x=c.e[i];if(a>=x.base&&a<x.end&&now-x.tick<100){hint={c.epoch,page,i};*region=x.info;++nativeVirtualQueryHits;return sizeof(*region);}}}
    LARGE_INTEGER qa,qb;QueryPerformanceCounter(&qa);const SIZE_T r=VirtualQuery(pointer,region,sizeof(*region));QueryPerformanceCounter(&qb);
    ++nativeVirtualQueryCount;nativeVirtualQueryTicks+=(unsigned long long)(qb.QuadPart-qa.QuadPart);
    if(usable&&r==sizeof(*region)&&region->State==MEM_COMMIT&&!(region->Protect&(PAGE_GUARD|PAGE_NOACCESS))&&region->RegionSize){
        c.invalidateHints();auto&x=c.e[c.next];x.base=reinterpret_cast<uintptr_t>(region->BaseAddress);x.end=x.base+region->RegionSize;x.tick=now;x.info=*region;
        if(x.end<=x.base)x.base=x.end=0;c.next=(c.next+1)%kNativeRegionCacheEntries;if(c.n<kNativeRegionCacheEntries)++c.n;}
    return r;
}
// Build 53: a span may continue into the NEXT region (VirtualQuery splits committed memory at allocation and protection
// boundaries); every byte must still lie in committed, accessible pages. At most 8 regions per span (spans are <= a few
// KiB); a gap, a guard page or no-access page anywhere in the span refuses as before.
static bool readableNative(const void* pointer,size_t size){
    if(!pointer||!size)return false;
    uintptr_t start=reinterpret_cast<uintptr_t>(pointer),end=start+size;
    if(end<start)return false;
    for(int hop=0;hop<8;++hop){
        MEMORY_BASIC_INFORMATION region={};
        if(!countedVirtualQuery(reinterpret_cast<const void*>(start),&region)||region.State!=MEM_COMMIT||(region.Protect&(PAGE_NOACCESS|PAGE_GUARD)))return false;
        const uintptr_t limit=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(limit<=start)return false;
        if(end<=limit)return true;
        start=limit;
    }
    return false;
}
static bool nativePointerAt(void* base,size_t offset,void** output){
    *output=nullptr;
    if(!base||reinterpret_cast<uintptr_t>(base)>UINTPTR_MAX-offset)return false;
    auto p=reinterpret_cast<unsigned char*>(base)+offset;
    if(!readableNative(p,sizeof(void*)))return false;
    memcpy(output,p,sizeof(void*));return true;
}
static BridgeUnknown* currentProjectOwned(){
    using Lookup=Result(*)(void*,const unsigned char*,void**);using Current=BridgeUnknown*(*)(void*);
    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();return nullptr;}
    BridgeUnknown* root=slot<Current>(service,5)(service);if(root)root->addRef();service->release();return root;
}
static void* checkedProjectHistory(BridgeUnknown* root,const char** error){
    *error="project_history_layout_unavailable";
    void *vt=nullptr,*data=nullptr,*dataVt=nullptr,*history=nullptr,*historyVt=nullptr;
    if(!nativePointerAt(root,0,&vt))return nullptr;
#ifndef CUBASE_BRIDGE_TEST
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if(vt!=host+0x61d9160){*error="unsupported_project_vtable";return nullptr;}
#endif
    if(!nativePointerAt(root,0xe0,&data)||!nativePointerAt(data,0,&dataVt))return nullptr;
#ifndef CUBASE_BRIDGE_TEST
    if(dataVt!=host+0x61d93e8){*error="unsupported_project_data_vtable";return nullptr;}
#endif
    if(!nativePointerAt(data,0xc0,&history)||!nativePointerAt(history,0,&historyVt))return nullptr;
#ifndef CUBASE_BRIDGE_TEST
    if(historyVt!=host+0x6649e50){*error="unsupported_project_history_vtable";return nullptr;}
#endif
    // Root retained by caller; project owns history. No addRef on this borrowed pointer.
    if(!readableNative(historyVt,15*sizeof(void*))){*error="unreadable_project_history_vtable";return nullptr;}
    *error=nullptr;return history;
}
static void inspectProjectHistory(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);
    if(!history){project->release();controlError(f,error);return;}
    using Entry=void*(*)(void*);using Inhibited=bool(*)(void*);
    void* undo=bridge_edit::top<Entry>(history);void* redo=bridge_edit::redo<Entry>(history);
    bool inhibited=bridge_edit::historyBusy(slot<Inhibited>(history,14)(history));
    fprintf(f,"\"ok\":true,\"read_only\":true,\"history_kind\":\"project_unfiltered\",\"undo_entry_present\":%s,\"redo_entry_present\":%s,\"inhibited_or_active_group\":%s,\"undo_executed\":false}",undo?"true":"false",redo?"true":"false",inhibited?"true":"false");
    project->release();
}
