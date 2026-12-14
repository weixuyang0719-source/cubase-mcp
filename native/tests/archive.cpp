// Isolated Windows integration: compile the actual D98 harvest and worker against a synthetic owner.
#include <windows.h>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <filesystem>
#include <fstream>
#include <vector>
#include <cstring>
using U=unsigned long long;
#define MUST(x) do { if(!(x)){fprintf(stderr,"FAIL line %u %s, win32 %lu\n",__LINE__,#x,GetLastError());std::_Exit(1);} } while(0)
static HANDLE pauseHere,continueIO;
static volatile LONG held=0,flushCount=0;
static void hook(){
    InterlockedIncrement(&flushCount);
    if(InterlockedCompareExchange(&held,0,0)){
        MUST(SetEvent(pauseHere));
        MUST(WaitForSingleObject(continueIO,5000)==WAIT_OBJECT_0);
    }
}
#define D98_ARCHIVE_TEST_HOOK() hook()
#include "compat-pins.hpp"
#include "archive_slot.hpp"
static BridgePendingReply pendingReply;
static DWORD owner=0;
static char bridgeTimedOp[64]="test_op";
static void logEvent(const char*,int=0){MUST(GetCurrentThreadId()==owner);}
static int pubs=0,failures=0,recovered=0,checks=0;
static U lastId=0;
static void bridgePublicationLog(const char* name,U id,unsigned,int){
    MUST(GetCurrentThreadId()==owner);lastId=id;
    if(!strcmp(name,"published"))++pubs;
    else if(!strcmp(name,"published_recovered"))++recovered;
    else if(!strcmp(name,"publish_failed"))++failures;
    else MUST(false);
}
static void bridgeReplySelfCheck(const wchar_t* path,const char* op){
    MUST(GetCurrentThreadId()==owner && !strcmp(op,"test_op"));
    MUST(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES);++checks;
}
namespace bridge_event_pickup {static HANDLE requestEvent, responseEvent;}
namespace bridge_timing {
    static bool eventsAvailable=true;
    static U lastPublishId=0,lastPublishQpc=0,lastPublishUtc=0;
    static U qpcUs(){return bridge_reply_archive::phaseUs();}
    static void phases(U,U,U,U){
        MUST(GetCurrentThreadId()==owner && lastPublishId && lastPublishQpc && lastPublishUtc);
        MUST(lastPublishQpc<=qpcUs());
    }
}
#include "harvest.inc"
namespace fs=std::filesystem;
static std::wstring temp,out;
static std::string get(const fs::path& p){
    std::ifstream s(p,std::ios::binary);MUST(s.good());
    return std::string((std::istreambuf_iterator<char>(s)),std::istreambuf_iterator<char>());
}
static void put(const fs::path& p,const std::string& b){
    std::ofstream s(p,std::ios::binary);s.write(b.data(),b.size());s.close();MUST(s.good());
}
static std::wstring archive(U id){
    wchar_t name[128]{};
    swprintf_s(name,L"p%lu-t%lu-r%llu.json",GetCurrentProcessId(),owner,id);
    return (fs::path(temp).parent_path()/L"bridge-results"/name).wstring();
}
static void setup(){
    using namespace bridge_event_pickup;
    requestEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    responseEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    MUST(requestEvent&&responseEvent);
    d98_archive::start();
}
static void releaseUI(){
    using namespace bridge_event_pickup;
    CloseHandle(requestEvent);CloseHandle(responseEvent);requestEvent=responseEvent=nullptr;
}
static void wait(HANDLE h){MUST(WaitForSingleObject(h,5000)==WAIT_OBJECT_0);}
static void quiet(HANDLE h){MUST(WaitForSingleObject(h,0)==WAIT_TIMEOUT);}
static void submit(){
    MUST(d98_archive::slot.submit(pendingReply,temp.c_str(),out.c_str()));
}
static unsigned handlers=0;
static void dispatch(U id,const std::string& b){
    MUST(d98_archive::collect());
    MUST(!pendingReply.pending() && pendingReply.ready(id));
    ++handlers;
    put(temp,b);
    submit();
}
static void ack(U id){
    wait(bridge_event_pickup::responseEvent);
    wait(bridge_event_pickup::requestEvent);
    MUST(d98_archive::collect() && !pendingReply.pending());
    MUST(lastId==id && bridge_timing::lastPublishId==id && pendingReply.archive().background);
}
int main(){
    owner=GetCurrentThreadId();
    using namespace bridge_event_pickup;
    const auto dir=fs::current_path()/(L"case-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    MUST(fs::create_directory(dir));
    temp=(dir/L"reply.tmp").wstring();out=(dir/L"reply.json").wstring();
    pauseHere=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    continueIO=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    // Event pickup disabled, unchanged synchronous fallback.
    BridgeArchiveSlot sync;
    MUST(!sync.start(nullptr,nullptr));
    MUST(pendingReply.ready(1));put(temp,"sync");
    MUST(!sync.submit(pendingReply,temp.c_str(),out.c_str()));
    MUST(pendingReply.publish(temp.c_str(),out.c_str()) && pendingReply.archive().saved);
    MUST(get(out)==get(archive(1)) && !pendingReply.archive().background);
    setup();
    MUST(!d98_archive::slot.start(requestEvent,responseEvent));
    // Deliberately hold the archive at flush. Response is immediately readable,
    // the owner thread can keep running and the next ordinary command waits.
    InterlockedExchange(&held,1);
    std::string large(1058576,'a');large[52]=0;
    dispatch(2,large);wait(responseEvent);wait(pauseHere);
    MUST(get(out)==large && !fs::exists(archive(2)));
    MUST(d98_archive::paintClock()==0);
    for(int i=0;i<500;++i)MUST(!d98_archive::collect());
    BridgePendingReply other;MUST(other.ready(3));
    MUST(!d98_archive::slot.submit(other,temp.c_str(),out.c_str()) && other.id()==3);
    quiet(requestEvent);
    InterlockedExchange(&held,0);SetEvent(continueIO);wait(requestEvent);
    const auto paint=d98_archive::paintClock();
    MUST(paint>0);
    MUST(d98_archive::collect() && lastId==2 && pendingReply.archive().saved);
    MUST(paint==bridge_timing::lastPublishQpc && d98_archive::paintClock()==paint);
    MUST(get(archive(2))==large && pubs==1 && checks==1);
    MUST(d98_archive::collect() && pubs==1);
    // Real Windows sharing violation. A retry reuses the bytes without running the operation.
    HANDLE block=CreateFileW(out.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    MUST(block!=INVALID_HANDLE_VALUE);
    dispatch(3,"retry");
    wait(requestEvent);quiet(responseEvent);
    MUST(!d98_archive::collect() && pendingReply.pending() && pendingReply.id()==3);
    MUST(failures==1 && pendingReply.error()!=0 && get(temp)=="retry" && get(archive(3))=="retry");
    MUST(get(out)==large);
    submit();wait(requestEvent);quiet(responseEvent);
    MUST(!d98_archive::collect() && pendingReply.attempts()==2 && failures==1);
    CloseHandle(block);
    submit();wait(responseEvent);wait(requestEvent);
    MUST(!d98_archive::collect() && !pendingReply.pending() && recovered==1);
    MUST(handlers==2 && get(out)=="retry" && get(archive(3))=="retry");
    MUST(pendingReply.attempts()==3 && checks==2);
    // Same id with different durable contents must not clobber evidence.
    put(archive(4),"prior");
    dispatch(4,"different");ack(4);
    MUST(!pendingReply.archive().saved && pendingReply.archive().error==ERROR_FILE_EXISTS);
    MUST(get(archive(4))=="prior" && fs::exists(archive(4)+L".collision") && get(out)=="different");
    // Stage failure still delivers a legitimate direct reply.
    MUST(fs::create_directory(archive(5)+L".tmp"));
    dispatch(5,"no_stage");ack(5);
    MUST(!pendingReply.archive().saved && pendingReply.archive().error && get(out)=="no_stage");
    // Terminate with the last job active. UI event handles go away first.
    InterlockedExchange(&held,1);
    dispatch(6,"drain");wait(pauseHere);releaseUI();
    InterlockedExchange(&held,0);SetEvent(continueIO);
    d98_archive::stop();
    MUST(lastId==6 && get(archive(6))=="drain" && get(out)=="drain");
    d98_archive::stop();
    // Fresh session, back-to-back submit/stop. Failures would leave a missing file or a late duplicate.
    DWORD a=0,b=0;MUST(GetProcessHandleCount(GetCurrentProcess(),&a));
    for(U i=7;i<39;++i){
        setup();
        dispatch(i,std::to_string(i));releaseUI();d98_archive::stop();
        MUST(lastId==i && get(out)==get(archive(i)) && get(out)==std::to_string(i));
    }
    MUST(GetProcessHandleCount(GetCurrentProcess(),&b));
    MUST(b<=a+1 && checks==37 && pubs==36 && recovered==1 && handlers==37);
    CloseHandle(pauseHere);CloseHandle(continueIO);
    printf("PASS sync; large binary; held archive; 500 idle polls; occupied response x2 and same-byte recovery; collision; stage error; drain; 32 restarts. handlers=%u published=%d failed=%d recovered=%d checks=%d handles=%lu->%lu\n",handlers,pubs,failures,recovered,checks,a,b);
}
