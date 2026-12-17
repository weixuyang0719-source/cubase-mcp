#include "commit_fixture.hpp"
#include <io.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
static volatile LONG mode=0;
static DWORD mainId=0;
static int commitProbe(int f) {
    assert(GetCurrentThreadId()!=mainId);
    LONG m=InterlockedCompareExchange(&mode,0,0);
    if(m==1)blockCommit();
    if(m==2)return -1;
    return _commit(f);
}
#define _commit commitProbe
#include "volume-wal.hpp"
#undef _commit
using namespace volume_wal;
static const char* op="set_mixer_volume_db:expected_pid=1:expected_active_root=5f:track_id=88-4:expected_raw=0.215:db=-17.08";
static const char* sendOp="set_mixer_volume_db:expected_pid=1:expected_active_root=5f:track_id=88-4:expected_raw=0.215:db=-17.08:send_slot=2";
int main() {
 prepareCommit();
 mainId=GetCurrentThreadId();
 wchar_t root[128]{};
 swprintf_s(root,L".\\wal-%lu-%llu",mainId,now());
 assert(CreateDirectoryW(root,nullptr));wcscat_s(root,L"\\");
 HANDLE pickup=CreateEventW(nullptr,FALSE,FALSE,nullptr); assert(pickup);
 assert(writer.start(pickup,root));
 Target direct,fx;
 assert(!direct.parse(op) && direct.send==-1);assert(!fx.parse(sendOp) && fx.send==2);
 for(const char* v:{"","inspect_mixer_controls_state","inspect_mixer_channel_state","set_mixer_volume_db:", "inspect_project_overview", "set_mixer_volume_db:expected_pid=1:expected_active_root=5f:track_id=88-4:expected_raw=nan:db=-8"})assert(Target{}.parse(v));
 for(const char* v:{":send_slot=8",":send_slot=-1",":send_slot=0:bad",":bogus"})assert(Target{}.parse((std::string(op)+v).c_str()));
 Transport a{false,false,60}, b{false,false,59}, c{true,false,60}, r{true,true,60};

 InterlockedExchange(&mode,1);

 assert(writer.submit(1,op,direct,a));
 assert(WaitForSingleObject(committing,10000)==WAIT_OBJECT_0);
 assert(!writer.submit(1,op,direct,a));assert(writer.waiting());assert(!writer.take(1,op,a));assert(writer.authorize(1,op));
 resumeCommit();
 assert(WaitForSingleObject(pickup,10000)==WAIT_OBJECT_0 && !writer.waiting());
 assert(!writer.authorize(1,op));
 assert(writer.authorize(1,op));assert(!writer.take(2,op,a));assert(!writer.take(1,sendOp,a));
 FILE* f=writer.take(1,op,a);assert(f);fclose(f);assert(!writer.take(1,op,a));writer.finish();assert(!writer.take(1,op,a));
 auto ready=[&](int id,const char* command=op,Transport prior=Transport{false,false,60}){
   assert(writer.submit(id,command,command==op?direct:fx,prior));
   assert(WaitForSingleObject(pickup,3000)==WAIT_OBJECT_0);
   assert(writer.active(id));
 };
 InterlockedExchange(&mode,2);
 ready(2);assert(!strcmp(writer.authorize(2,op),"mixer_volume_write_ahead_not_durable"));assert(!writer.take(2,op,a));
 printf("{\"failed_io\":true%s}\n",writer.receipt(2));writer.finish();
 InterlockedExchange(&mode,0);
 ready(3);assert(!strcmp(writer.authorize(3,sendOp),"volume_intent_request_changed"));assert(!writer.take(3,op,a));writer.finish();
 ready(4);assert(writer.authorize(5,op));assert(!writer.take(4,op,a));writer.finish();
 for(auto changed:{b,c,r}){ready(5);assert(!writer.authorize(5,op));assert(!writer.take(5,op,changed));writer.finish();}
 for(int i=6;i<106;i++){
   const char* p=i%2?op:sendOp;
   ready(i,p,c);assert(!writer.authorize(i,p));assert(!writer.take(i,p,a));assert(!writer.take(i,p,r));
   f=writer.take(i,p,{true,false,66});assert(f);fclose(f);assert(!writer.take(i,p,c));writer.finish();assert(writer.reserved()==0);
 }
 InterlockedExchange(&mode,0);assert(writer.submit(106,op,direct,a));writer.stop();assert(!writer.available() && !writer.take(106,op,a) && !writer.reserved());
 std::wstring marker=std::wstring(root)+L"bridge-volume-journal-sync.on";assert(!_wfopen_s(&f,marker.c_str(),L"wb"));fclose(f);assert(!writer.start(pickup,root));CloseHandle(pickup);
 printf("{\"repetitions\":100,\"stale_denied\":true,\"close_pending\":true,\"marker_sync\":true}\n");
 CloseHandle(committing); CloseHandle(allowCommit);
}
