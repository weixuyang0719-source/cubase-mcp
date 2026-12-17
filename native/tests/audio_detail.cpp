#include <windows.h>
#include <cstdio>
#include <cassert>
#include <string>
#include <vector>
static int issue=0,windows=0,inside=0,visits=0,files=0,lookups=0,tops=0;
struct NativeRegionCacheScope{NativeRegionCacheScope(){assert(!inside++);}~NativeRegionCacheScope(){assert(--inside==0);}};
template<class F>bool nativeGuardedWindow(F&fn,const char*){++windows;if(issue==10 && windows==4)return false;fn();return true;}
namespace native_phases{void next(const char*){}}
struct Project{void release(){}}project;
Project* currentProjectOwned(){return &project;}
void* checkedProjectHistory(Project*,const char**){return &project;}
bool partLengthHistoryTransitionBinary(void*){return true;}
using Entry=void*(*)(void*);
using Flag=bool(*)(void*);
static Flag slotFlag=[](void*){return false;};
template<class T>static T slot(void*,int){return slotFlag;}
namespace bridge_edit{
 bool historyBusy(bool flag){return flag;}
 template<class T>void*top(void*){return ++tops>1&&issue==5?nullptr:&project;}
 template<class T>void*redo(void*){return nullptr;}
}
DWORD bridgeThread;
int liveBroker=1;
void controlError(FILE*,const char*){assert(false);}
void jsonString(FILE*f,const char* s){if(s)fprintf(f,"\"%s\"",s);else fputs("null",f);}
namespace audio_source_unit_domain{enum class Kind{Unknown,Samples};}
namespace audio_event_geometry{
 struct Scope{unsigned pid=0;uintptr_t root=uintptr_t(&project);int path=0;};
 struct Request{Scope scope;uintptr_t event=100;};
 bool parse(const char*s,Request&r,bool){r.scope.pid=GetCurrentProcessId();return !strcmp(s,"a");}
 struct Audio{
    bool complete=true;const char* error=nullptr;uintptr_t id=100;
    struct{uintptr_t sourceClip=42;int gainBits=10;}payload;
    struct{double parentStart=2;}context;
    double formalEnd=3,sampleRate=44100;
    wchar_t name[16]=L"Hello";std::vector<int>path{1,2,3};
 };
 Audio audio(void*,int,int,int,const unsigned char*){++visits;return {};}
 bool audioSame(const Audio&,const Audio&){return issue!=4;}
 std::string token(const Audio&){return "sampletoken";}
 auto sourceDomain(const Audio&){return audio_source_unit_domain::Kind::Samples;}
}
namespace p0_audio_event{bool deletionInFlight=false;}
namespace p0_audio_event_properties{
 struct Scope{unsigned pid;uintptr_t root,event;};
 struct ProjectFrame {bool open(const Scope&){return issue!=2;}bool unchangedHistory(){return issue!=3;}};
 bool profile(uintptr_t){assert(inside==1);return issue!=8;}
 double linearGain(int){return 0.5;}
 void emitProperties(FILE*f,const audio_event_geometry::Audio&){assert(!inside);fputs("{\"gain\":0.5}",f);}
}
namespace p0_audio_event_fades{
 bool profile(uintptr_t){assert(inside==1);return issue!=9;}
 void emitFades(FILE*f,const audio_event_geometry::Audio&,uintptr_t){assert(!inside);fputs("{\"fade_in\":42}",f);}
}
namespace audio_context_probe{
 struct Target{void*event=(void*)100;int parent=0,own=0;};
 bool resolve(Project*,const audio_event_geometry::Scope&,Target& t){++lookups;if(issue==7&&lookups==2)t.event=(void*)102;return true;}
 bool eventRole(void*,const unsigned char*){return true;}
}
bool audioSourceFileBinary(uintptr_t){return true;}
bool audioGeometryBinary(const unsigned char*){return true;}
namespace audio_source_file{
 struct Frame{bool complete=true;const char*error=nullptr;};
 struct Native{Frame capture(uintptr_t){assert(!inside);++files;return {};}};
 bool same(const Frame&,const Frame&){return issue!=6;}
 void emit(FILE*f,const Frame&){fputs("[\"fixture.wav\"]",f);}
 #include "detail-subject.inc"
}
int main(){
 bridgeThread=GetCurrentThreadId();
 for(issue=0;issue<=10;issue++){
  windows=inside=visits=files=lookups=tops=0;
  fprintf(stdout,"{\"id\":%d,",issue);
  audio_source_file::operation(stdout,issue?"detail:a":"a");fputc('\n',stdout);
  assert(!inside&&lookups==(issue==10||issue==6?1:2)&&files==2);
  if(!issue)assert(!windows);
  if(issue==1)assert(visits==2&&windows==5);
 }
}
