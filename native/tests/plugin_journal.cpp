#include "commit_fixture.hpp"
#include <cstdio>
#include <string>
#include <string_view>
#include <charconv>
#include <cstdint>
#include <io.h>
#include <cmath>
#include <cstring>
#include "p0_background_plugin_load_core.hpp"
#include "p0_background_plugin_load_power.hpp"
static DWORD ownerThread;
static volatile LONG mode=0;
int commitProbe(int f) {
    assert(GetCurrentThreadId()!=ownerThread);
    const auto n=InterlockedCompareExchange(&mode,0,0);
    if(n==1)blockCommit();
    if(n==2)return -1;
    return _commit(f);
}
#define _commit commitProbe
#include "volume-wal.hpp"
#undef _commit
namespace native_phases{void next(const char*){}}
struct NativePluginUID {char value[33]{};};
static constexpr char fixtureCid[]="223344556677889900AABBCCDDEEFF11";
static void instrumentLoadUidText(const NativePluginUID& x,char* dst,size_t n){strcpy_s(dst,n,x.value);}
static bool parsePluginCID(const char* src,NativePluginUID* dst){strcpy_s(dst->value,src);return true;}
static bool pluginUIDZero(const NativePluginUID& p){return !p.value[0];}
static bool pluginUIDEqual(const NativePluginUID&a,const NativePluginUID&b){return !strcmp(a.value,b.value);}
static bool bridgeStopping=false;
static volume_wal::Transport tr{false,false,33};
static bool mixerVolumeStamp(volume_wal::Transport& out){out=tr;return true;}
static unsigned char fixturePrefs[2]{1,2};
static HWND fg=(HWND)123;
namespace p0_background_plugin_load {
struct Ref{
 uintptr_t x=0;
 Ref(uintptr_t x=0):x(x){}
 Ref(void* p):x(uintptr_t(p)){}
 void* get()const{return (void*)x;}
 explicit operator bool()const{return x!=0;}
};
struct Snapshot {
    Ref project{1},channelIdentity{2},parameter{3},instance{4};
    uintptr_t slotOwner=5,device=6;
    void* channel=(void*)7;
    NativePluginUID cid{};
    int32_t category=10;
    float raw=0.1f;
    bool empty=false,editorKnown=true,editorOpen=false,powerKnown=true,powerOn=true,activationKnown=true;
    struct {bool sourceOn=true,deviceOn=true,adapterOn=true,componentActive=true;}activation;
    bool processorActive()const{return activationKnown&&activation.sourceOn&&activation.deviceOn&&activation.adapterOn&&activation.componentActive;}
};
static Snapshot initial;
static const char* jsonBool(bool x){return x?"true":"false";}
static const char* section(TargetKind k){return k==TargetKind::Insert?"Inserts":"Synth";}
#include "plugin-journal-row.inc"
}
static void* liveBroker=(void*)9;
static unsigned controlEpoch=42;
static unsigned char mixerID[16]{};
using Result=int;
using BridgeUnknown=int;
static const Result OK=0;
static Result lookup(void*,const unsigned char*,void**p){*p=(void*)10;return OK;}
static void* findM(void*,const char*,int){return (void*)21;}
static int countM(void*){return 1;}
static void* childM(void*,int){return (void*)22;}
static const char* nameM(void*){return "Channels";}
template<class T>static T slot(void*,int i){
 switch(i){case 3:return T(&nameM);case 6:return T(&findM);case 10:return T(&countM);case 11:return T(&childM);default:assert(false);return nullptr;}
}
using LookupType=Result(*)(void*,const unsigned char*,void**);
template<>LookupType slot<LookupType>(void*,int i){assert(i==3);return lookup;}
namespace bridge_edit {struct Tx{bool on=false,any=false;};Tx txr(){return {};}int itemDepth(){return 0;}Tx fault(){return {};}}
namespace bridge_transaction {bool taintRefuses(const char*){return false;}bool retainSuffix(const char*,std::string&){return false;}}
namespace plugin_file_drop {int disabledVisibleRoots(){return 0;}}
namespace project_track_tree {struct TrackRoute{};}
namespace p0_background_plugin_load_profile {template <class T>bool binary(uintptr_t,T){return true;}}
bool nativeWindowContextRead(uintptr_t,void* dst,size_t n){assert(n==2);memcpy(dst,fixturePrefs,n);return true;}
static HWND hostMenuOwner(){return fg;}
#define GetWindowThreadProcessId(a,b) GetCurrentThreadId()
#define GetForegroundWindow() fg
enum class NativeEditConflictDomain{MixerParameter};
struct Inv {bool ownerVerified=true;struct {bool any()const{return false;}} blockers;struct {int count=0;bool overflow=false;} recoveries;};
static Inv collectNativeEditInventory(NativeEditConflictDomain){return {};}
namespace p0_background_plugin_load {
bool owned(){return false;}
bool sameActiveProject(const Request&){return true;}
bool pendingOnly(int){return true;}
bool categoryAccepts(const Snapshot&,const NativePluginUID&){return true;}
bool capture(void*,const Request&,Snapshot& dst,const char*&,project_track_tree::TrackRoute&){dst=initial;return true;}
}
#include "plugin-load-preparation.inc"
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
using namespace p0_background_plugin_load;
int main() {
 prepareCommit();
 ownerThread=GetCurrentThreadId();
 wchar_t root[128]{};swprintf_s(root,L".\\slot-%llu",volume_wal::now());assert(CreateDirectoryW(root,nullptr));wcscat_s(root,L"\\");
 auto& writer=volume_wal::writer;
 HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);assert(writer.start(event,root));
 std::string scope="expected_pid="+std::to_string(GetCurrentProcessId())+":expected_root=11:track_id=2a-42:";
 std::string ins="insert_plugin_suppress_editor_window:"+scope+"slot=0:cid="+fixtureCid+":suppress_editor_window=1";
 std::string inst="load_instrument_suppress_editor_window:"+scope+"track_ref=5f:cid="+fixtureCid+":suppress_editor_window=1";
 std::string clear="clear_scoped_plugin_slot:"+scope+"section=Inserts:slot=0:cid="+fixtureCid+":discard_state=1";
 std::string strict=ins+":require_empty=1";
 Request test{};
 assert(parse(strict,test)&&test.requireEmpty);test={};assert(parse(ins,test)&&!test.requireEmpty);
 for(auto text:{strict+":require_empty=1",ins+":require_empty=0",ins+":require_empty=yes",inst+":require_empty=1",clear+":require_empty=1",strict+":junk"}){test={};assert(!parse(text,test));}
 std::string args=strict+":with_parameters=all";int n=0;assert(takeWithParameters(args,n)&&n==256&&parse(args,test)&&test.requireEmpty);
 for(auto a:{"inspect_mixer_controls_state","inspect_audio_event_source_files:detail:","retain_scoped_plugin_load:","undo_scoped_plugin_load:","open_plugin_editor:","transaction:"})assert(!stageCandidate(a));
 NativePluginUID wanted{};assert(parsePluginCID(fixtureCid,&wanted));
 auto populated=[&]{initial={};initial.cid=wanted;};auto vacant=[&]{initial={};initial.empty=true;initial.raw=0;initial.device=0;initial.instance=Ref{};initial.powerKnown=initial.activationKnown=initial.editorKnown=false;};
 const char* error=nullptr;
 populated();assert(!stageBefore(1001,strict.c_str(),error)&&!error&&!writer.reserved());
 vacant();assert(!stageBefore(1002,clear.c_str(),error)&&!error&&!writer.reserved());
 unsigned accepted=0,denied=0;
 for(unsigned i=1;i<=26;i++){
    std::string wire=(i==2||i==4)?clear:i==3?inst:i==5?strict:ins;
    Request q{};assert(parse(wire,q));if(i==1||i==3||i==5)vacant();else populated();
    tr={false,false,33};error=nullptr;
    InterlockedExchange(&mode,i==1?1:i==26?2:0);
    assert(stageBefore(i,wire.c_str(),error)&&!error);
    if(i==1){
        assert(WaitForSingleObject(committing,10000)==WAIT_OBJECT_0);
        assert(writer.waiting() && writer.authorize(i,wire.c_str()));
        resumeCommit();
    }
    assert(WaitForSingleObject(event,10000)==WAIT_OBJECT_0);
    if(i==25){assert(!strcmp(writer.authorize(i,clear.c_str()),"plugin_intent_request_changed"));writer.finish();++denied;continue;}
    if(i==26){assert(!strcmp(writer.authorize(i,wire.c_str()),"plugin_write_ahead_not_durable"));writer.finish();++denied;continue;}
    assert(!writer.authorize(i,wire.c_str()));
    Snapshot fresh=initial;auto foreground=fg;unsigned char options[2]{fixturePrefs[0],fixturePrefs[1]};
    switch(i){
      case 5:fresh.empty=false;break;
      case 6:fresh.device++;break;
      case 7:fresh.project.x++;break;
      case 8:fresh.channelIdentity.x++;break;
      case 9:fresh.parameter.x++;break;
      case 10:fresh.instance.x++;break;
      case 11:fresh.slotOwner++;break;
      case 12:fresh.raw=.23f;break;
      case 13:fresh.editorOpen=true;break;
      case 14:fresh.powerOn=false;break;
      case 15:fresh.activation.componentActive=false;break;
      case 16:fresh.category++;break;
      case 17:fresh.channel=(void*)121;break;
      case 18:options[0]++;break;
      case 19:foreground=nullptr;break;
      case 20:tr.position=34;break;
      case 21:tr.recording=true;break;
      case 22:tr.playing=true;break;
      case 23:bridgeStopping=true;break;
      case 24:fresh.cid.value[0]='7';break;
    }
    auto take=[&]{return takePrepared(i,q,q.action==Action::Clear?0:i,q.action==Action::Clear?"before_clear":"before_load",wanted,fresh,foreground,options);};
    if(i<=4){assert(take());assert(!take());accepted++;}else{assert(!take());++denied;}
    bridgeStopping=false;writer.finish();
 }
 assert(accepted==4&&denied==22);
 unsigned total=0,powerCalls=0;
 for(unsigned i=0;i<64;i++){
    using namespace p0_background_plugin_load_power;
    bool loading=i&1,verified=i&2;
    Observation o{bool(i&4),bool(i&8),bool(i&16),bool(i&32)};
    bool yes=needsSwitchOn(loading,verified,o);
    assert(yes==(loading&&verified&&o.known&&!o.on));powerCalls+=yes;++total;
 }
 writer.stop();std::wstring marker=std::wstring(root)+L"bridge-plugin-journal-sync.on";FILE* f=nullptr;assert(!_wfopen_s(&f,marker.c_str(),L"wb"));fclose(f);assert(writer.start(event,root)&&!writer.acceptsPlugin()&&writer.available());writer.stop();CloseHandle(event);
 printf("{\"accepted\":%u,\"stale_or_error_denied\":%u,\"power_cases\":%u,\"on_cases\":%u,\"plugin_only_sync_marker\":true}\n",accepted,denied,total,powerCalls);
 CloseHandle(committing); CloseHandle(allowCommit);
}
