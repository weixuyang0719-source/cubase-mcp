// Minimal VST-MA Service lifecycle probe. No DSP, MIDI, UI, injection or writes to host objects.
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#include <intrin.h>
#include <math.h>
#include <float.h>
#include <io.h>
#include "compat-pins.hpp"
#include "desktop-mailbox.hpp"

using Result=int32_t; using UID=unsigned char[16];
constexpr Result OK=0, NO_INTERFACE=(Result)0x80004002, INVALID=(Result)0x80070057;
static const UID unknownID={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
static const UID baseID={0xdb,0x8d,0x88,0x22,0x6e,0x15,0xae,0x45,0x83,0x58,0xb3,0x48,0x08,0x19,0x06,0x25};
static const UID factory1={0x1c,0x81,0x4d,0x7a,0x11,0x52,0x1f,0x4a,0xae,0xd9,0xd2,0xee,0x0b,0x43,0xbf,0x9f};
static const UID classID={0x37,0x28,0x35,0x6f,0x19,0x7d,0x48,0x4a,0x91,0x12,0x6a,0x8c,0x23,0x81,0x04,0xb2};
static const UID brokerID={0x83,0x96,0xc8,0xee,0xdb,0x80,0x36,0x43,0x91,0x77,0x27,0x3e,0x13,0x8a,0x76,0x3b};
static HMODULE module;
static SRWLOCK bridgeLogLock=SRWLOCK_INIT;
static void bridgeLogString(FILE* f,const char* text){
    fputc('"',f);
    if(text)for(const unsigned char* p=reinterpret_cast<const unsigned char*>(text);*p;++p){
        if(*p=='"'||*p=='\\'){fputc('\\',f);fputc(*p,f);}
        else if(*p<32||*p>=127)fprintf(f,"\\u%04x",*p);
        else fputc(*p,f);
    }
    fputc('"',f);
}
static void logEvent(const char* event,Result value=0,const unsigned char* iid=nullptr,void* caller=nullptr) {
    wchar_t path[32768];
    if(!GetModuleFileNameW(module,path,32768))return;
    // A fixed, user-owned workspace log; no host settings or project files.
    AcquireSRWLockExclusive(&bridgeLogLock);
    struct LogGuard{~LogGuard(){ReleaseSRWLockExclusive(&bridgeLogLock);}} logGuard;
    FILE* f=nullptr;
    const auto home = desktop_mailbox::root();
    if (!*home) return;
    wchar_t logPath[640]{};
    swprintf_s(logPath,L"%lsservice-crud-bridge.jsonl",home);
    _wfopen_s(&f,logPath,L"ab");
    if(!f)return;
    wchar_t exe[32768]={};GetModuleFileNameW(nullptr,exe,32768);
    const wchar_t* name=wcsrchr(exe,L'\\'); name=name?name+1:exe;
    char utf8[512]={};WideCharToMultiByte(CP_UTF8,0,name,-1,utf8,512,nullptr,nullptr);
    char id[33]={}; if(iid)for(int i=0;i<16;++i)sprintf_s(id+2*i,3,"%02x",iid[i]);
    fprintf(f,"{\"pid\":%lu,\"thread\":%lu,\"process\":",GetCurrentProcessId(),GetCurrentThreadId());
    bridgeLogString(f,utf8);fputs(",\"event\":",f);bridgeLogString(f,event);
    fprintf(f,",\"result\":%d,\"iid\":\"%s\",\"caller_host_rva\":\"0x%llx\"}\n",value,id,
            caller?(unsigned long long)((uintptr_t)caller-(uintptr_t)GetModuleHandleW(nullptr)):0);
    fclose(f);
}
#include "host_fingerprint.inc"
struct BridgeUnknown {virtual Result query(const unsigned char*,void**)=0;virtual uint32_t addRef()=0;virtual uint32_t release()=0;};
#include "crud_bridge.inc"
struct PluginBase:BridgeUnknown {virtual Result initialize(BridgeUnknown*)=0;virtual Result terminate()=0;};
struct FactoryInfo {char vendor[64],url[256],email[128];int32_t flags;};
struct ClassInfo {UID cid;int32_t cardinality;char category[32],name[64];};
struct Factory:BridgeUnknown {virtual Result getFactoryInfo(FactoryInfo*)=0;virtual int32_t countClasses()=0;virtual Result getClassInfo(int32_t,ClassInfo*)=0;virtual Result createInstance(const unsigned char*,const unsigned char*,void**)=0;};
static_assert(sizeof(FactoryInfo)==452);static_assert(sizeof(ClassInfo)==116);
class Service final:public PluginBase {
    std::atomic<uint32_t> refs{1};
public:
    Result query(const unsigned char* id,void**out)override {if(!out||!id)return INVALID;logEvent("query.request",0,id,_ReturnAddress());*out=nullptr;if(! compat_pins::compare(id,baseID,16)||! compat_pins::compare(id,unknownID,16)){*out=static_cast<PluginBase*>(this);addRef();return OK;}logEvent("query.unsupported",NO_INTERFACE,id);return NO_INTERFACE;}
    uint32_t addRef()override{return ++refs;}
    uint32_t release()override {auto n=--refs;if(!n)delete this;return n;}
    Result initialize(BridgeUnknown*context)override {
        logEvent("initialize.enter");if(!context)return INVALID;if(!*desktop_mailbox::root()||!supportedHostBinary()){logEvent("initialize.unsupported_host");return NO_INTERFACE;}
        BridgeUnknown* broker=nullptr;
        Result r=context->query(brokerID,reinterpret_cast<void**>(&broker));
        logEvent("initialize.query_broker",r);
        if(r==OK&&broker){logEvent("initialize.broker_present");startBridge(broker);broker->release();}
        // No private methods, service creation, or project object traversal in this probe.
        logEvent("initialize.complete");return OK;
    }
    Result terminate()override{stopBridge();logEvent("terminate");return OK;}
};
class ProbeFactory final:public Factory {
    std::atomic<uint32_t> refs{1};
public:
    Result query(const unsigned char* id,void**out)override {if(!out||!id)return INVALID;logEvent("query.request",0,id,_ReturnAddress());*out=nullptr;if(! compat_pins::compare(id,factory1,16)||! compat_pins::compare(id,unknownID,16)){*out=static_cast<Factory*>(this);addRef();return OK;}logEvent("query.unsupported",NO_INTERFACE,id);return NO_INTERFACE;}
    uint32_t addRef()override{return ++refs;}
    uint32_t release()override{auto n=--refs;if(!n)delete this;return n;}
    Result getFactoryInfo(FactoryInfo*out)override{logEvent("getFactoryInfo",0,nullptr,_ReturnAddress());if(!out)return INVALID;memset(bridgeTrivialBytes(out),0,sizeof(*out));strcpy_s(out->vendor,"Local Cubase Interface Research");out->flags=16;return OK;}
    int32_t countClasses()override{logEvent("countClasses",1,nullptr,_ReturnAddress());return 1;}
    Result getClassInfo(int32_t index,ClassInfo*out)override{if(index||!out)return INVALID;memset(bridgeTrivialBytes(out),0,sizeof(*out));memcpy(out->cid,classID,16);out->cardinality=1;strcpy_s(out->category,"Service");strcpy_s(out->name,"Codex Readonly Interface Probe");logEvent("getClassInfo",0,nullptr,_ReturnAddress());return OK;}
    Result createInstance(const unsigned char*cid,const unsigned char*iid,void**out)override{if(!out||!cid||!iid)return INVALID;*out=nullptr;if( compat_pins::compare(cid,classID,16))return NO_INTERFACE;logEvent("createInstance",0,iid);auto obj=new Service;auto r=obj->query(iid,out);obj->release();logEvent("createInstance.result",r);return r;}
};
extern "C" __declspec(dllexport) bool InitDll(){logEvent("InitDll");return true;}
extern "C" __declspec(dllexport) bool ExitDll(){logEvent("ExitDll");return true;}
extern "C" __declspec(dllexport) Factory* GetPluginFactory(){logEvent("GetPluginFactory");return new ProbeFactory;}
BOOL WINAPI DllMain(HINSTANCE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){module=h;DisableThreadLibraryCalls(h);}return TRUE;}
