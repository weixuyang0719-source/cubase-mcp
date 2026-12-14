#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <algorithm>
namespace unified_track_channel_config {
struct Speaker {int id=-1;std::wstring name;std::vector<int>positions;bool operator==(const Speaker&o)const{return id==o.id&&name==o.name&&positions==o.positions;}};
struct Catalog {bool complete=false;std::vector<Speaker>rows;};
template<class Read> static Catalog catalog(uintptr_t image,Read read){
 Catalog c;
 // The exact registry bounds are shared by the original ID->model and model->ID functions.
 for(uintptr_t at=image+0x75c4410;at<image+0x75c5640;at+=0x30){
  Speaker x;uintptr_t label=0,begin=0,end=0;
  if(!read(at,&x.id,4)||!read(at+8,&label,8)||!read(at+0x18,&begin,8)||!read(at+0x20,&end,8)||!label||end<begin||(end-begin)%4||(end-begin)/4>64)return c;
  bool terminated=false;for(unsigned k=0;k<128;++k){wchar_t ch=0;if(!read(label+2*k,&ch,2))return c;if(!ch){terminated=true;break;}x.name+=ch;}if(!terminated||x.name.empty())return c;
  x.positions.resize((end-begin)/4);if(!x.positions.empty()&&(!begin||!read(begin,x.positions.data(),end-begin)))return c;
  for(auto&old:c.rows)if(old.id==x.id)return c;c.rows.push_back(x);
 }
 c.complete=c.rows.size()==97;return c;
}
static uint64_t token(const Catalog&c,unsigned pid,uintptr_t root){uint64_t h=14695981039346656037ULL;auto add=[&](uint64_t v){for(int k=0;k<8;++k){h^=(unsigned char)(v>>(k*8));h*=1099511628211ULL;}};add(pid);add(root);add(c.complete);for(auto&r:c.rows){add((uint32_t)r.id);add(r.name.size());for(auto x:r.name)add(x);add(r.positions.size());for(auto x:r.positions)add((uint32_t)x);}return h;}
static const Speaker*find(const Catalog&c,int id){for(auto&x:c.rows)if(x.id==id&&!x.positions.empty()){auto positions=x.positions;std::sort(positions.begin(),positions.end());for(auto&prior:c.rows){auto other=prior.positions;std::sort(other.begin(),other.end());if(other==positions)return prior.id==id?&x:nullptr;} }return nullptr;}
struct Settings {bool speaker=false,output=false,outside=false;int speakerID=-1,outputID=0;uint64_t speakerToken=0,outputTree=0,anchorEpoch=0;unsigned anchorSerial=0;std::vector<int>outputPath;bool any()const{return speaker||output||outside;}};
struct Applied {uintptr_t ref=0;bool ok=false,descriptorWasEmpty=false,speakerVerified=false,outputVerified=false;std::string error;};
// The native registry contains several other two-channel arrangements, e.g. Ls/Rs.
// Match Mono and front L/R by the registered layout, never by channel count alone.
static bool audioChoice(const Speaker*s){
 return s&&((s->id==0&&s->positions==std::vector<int>{0})||
            (s->id==1&&s->positions==std::vector<int>{1,2}));
}
// Same detached data adapter for Group and FX; caller owns current-project/history/detachment gates.
template<class Runtime> static Applied configure(Runtime&rt,uintptr_t target,const Settings&s,const Speaker*speaker){
 Applied a;a.ref=target;
 if(!rt.fresh()||!rt.detached(target)){a.error="fresh_detached_target_required";return a;}
 if(!s.speaker&&!s.output){a.ok=true;return a;}
 if(s.speaker&&(!speaker||speaker->id!=s.speakerID)){a.error="exact_registered_speaker_choice_required";return a;}
 a.descriptorWasEmpty=rt.emptyDescriptor(target);if(!a.descriptorWasEmpty){a.error="factory_descriptor_has_existing_attributes_no_overwrite";return a;}
 if(!rt.attach(target,s,speaker)){a.error="native_private_descriptor_configuration_failed";return a;}
 a.speakerVerified=!s.speaker||rt.speakerAttribute(target,*speaker);
 a.outputVerified=!s.output||rt.outputAttribute(target,s.outputID);
 a.ok=a.speakerVerified&&a.outputVerified&&rt.fresh()&&rt.detached(target);
 if(!a.ok)a.error="configured_private_descriptor_readback_or_scope_changed";return a;
}
#ifndef CUBASE_CHANNEL_CONFIG_CORE_ONLY
#ifdef CUBASE_CHANNEL_CONFIG_NATIVE_ABI_TEST
static uintptr_t testImage();static uintptr_t testFunction(uintptr_t);
static uintptr_t image(){return testImage();}
template<class T>static T function(uintptr_t rva){return(T)testFunction(rva);}
#else
static uintptr_t image(){return(uintptr_t)GetModuleHandleW(nullptr);}
template<class T>static T function(uintptr_t rva){return(T)(image()+rva);}
#endif
struct Release{BridgeUnknown*p=nullptr;~Release(){if(p)p->release();}};
// MAudioTrackEvent's borrowed state and GetChannel match audio-track-mixer-identity.inc.
// No ownership transfer, and no bus-role fallback when the audio interface is absent.
static bool audioState(uintptr_t primary,uintptr_t&state,uintptr_t&channel){
 uintptr_t vt=0,getter=0;
 return primary&&nativeWindowContextRead(primary+0x50,&state,8)&&state&&
  nativeWindowContextRead(state,&vt,8)&&vt==image()+0x5fa2c80&&
  nativeWindowContextRead(vt+0xe0,&getter,8)&&getter==image()+0x31e5260&&
  nativeWindowContextRead(state+0xc8,&channel,8);
}
static bool descriptor(uintptr_t primary,uintptr_t&state,uintptr_t&desc,int expectedKind){
 uintptr_t vt=0,fn=0;unsigned short tag=0;int kind=0;
 const auto expectedVT=expectedKind==1?0x5fa2c80:0x5f40770;
 return nativeWindowContextRead(primary+0x50,&state,8)&&state&&nativeWindowContextRead(state,&vt,8)&&vt==image()+expectedVT&&nativeWindowContextRead(vt+0xe8,&fn,8)&&fn==image()+0x1bf0030&&((desc=(uintptr_t)slot<void*(*)(void*)>((void*)state,29)((void*)state))==state+0x80)&&nativeWindowContextRead(desc,&tag,2)&&tag==1&&nativeWindowContextRead(desc+0x38,&kind,4)&&kind==expectedKind;
}

// Group/FX are VSTBusChannel descendants, not the track-only speaker QI role.
struct SpeakerRead {bool originalSucceeded=false,nativeModelEmpty=false;uintptr_t nativeModel=0,engine=0;std::string detail;std::string source="original_track_interface",error;bool operator==(const SpeakerRead&o)const{return originalSucceeded==o.originalSucceeded&&nativeModelEmpty==o.nativeModelEmpty&&detail==o.detail&&nativeModel==o.nativeModel&&engine==o.engine&&source==o.source&&error==o.error;}};
static bool busSpeakerProfile(){
 static constexpr const auto& busGetter = ::compat_pins::tokens.k1368;
 {unsigned char actual[sizeof(busGetter)]{};if(!nativeWindowContextRead(image()+0x356fc60,actual,sizeof(actual))|| compat_pins::compare(actual,busGetter,sizeof(actual)))return false;}
 static constexpr const auto& modelAssign = ::compat_pins::tokens.k1369;
 {unsigned char actual[sizeof(modelAssign)]{};if(!nativeWindowContextRead(image()+0x2207070,actual,sizeof(actual))|| compat_pins::compare(actual,modelAssign,sizeof(actual)))return false;}
 static constexpr const auto& engineGetter = ::compat_pins::tokens.k1370;
 {unsigned char actual[sizeof(engineGetter)]{};if(!nativeWindowContextRead(image()+0x36eff50,actual,sizeof(actual))|| compat_pins::compare(actual,engineGetter,sizeof(actual)))return false;}
 return true;
}
struct SpeakerVector {uintptr_t begin=0,end=0,capacity=0;std::vector<int>positions;bool operator==(const SpeakerVector&o)const{return begin==o.begin&&end==o.end&&capacity==o.capacity&&positions==o.positions;}};
static bool speakerVector(uintptr_t model,SpeakerVector&out){
 if(!model||!nativeWindowContextRead(model,&out.begin,8)||!nativeWindowContextRead(model+8,&out.end,8)||!nativeWindowContextRead(model+16,&out.capacity,8)||!out.begin||out.end<=out.begin||out.capacity<out.end||(out.end-out.begin)%4||(out.end-out.begin)/4>64)return false;
 out.positions.resize((out.end-out.begin)/4);return nativeWindowContextRead(out.begin,out.positions.data(),out.end-out.begin);
}
static bool readSpeakerModel(uintptr_t primary,uintptr_t state,int expectedKind,void*model,SpeakerRead&diagnostic){
 diagnostic.originalSucceeded=function<bool(*)(void*,void*)>(0x1e83dd0)((void*)primary,model);
 if(diagnostic.originalSucceeded)return true;
 if(expectedKind==1){diagnostic.error="native_audio_track_speaker_getter_unavailable";return false;}
 diagnostic.source="formal_Group_FX_VSTBusChannel_model";
 if(!busSpeakerProfile()){diagnostic.error="native_bus_speaker_profile_changed";return false;}
 uintptr_t channel=0,vt=0,getter=0,engine=0;
 auto engineRole=[&](uintptr_t e){uintptr_t v=0,g=0;return e&&nativeWindowContextRead(e,&v,8)&&v==image()+0x62b7ef8&&nativeWindowContextRead(v+0xe8,&g,8)&&g==image()+0x36eff50;};
 auto same=[&](){uintptr_t c=0,v=0,g=0,e=0;return nativeWindowContextRead(state+0xc8,&c,8)&&c==channel&&nativeWindowContextRead(c,&v,8)&&v==vt&&nativeWindowContextRead(v+0x470,&g,8)&&g==getter&&nativeWindowContextRead(c+0x1598,&e,8)&&e==engine&&engineRole(e);};
 uintptr_t expectedVT=expectedKind==4?0x628a240:expectedKind==5?0x6289460:0;
 if(!expectedVT||!nativeWindowContextRead(state+0xc8,&channel,8)||!channel||!nativeWindowContextRead(channel,&vt,8)||vt!=image()+expectedVT||!nativeWindowContextRead(vt+0x470,&getter,8)||getter!=image()+0x356fc60){diagnostic.error="exact_Group_FX_bus_channel_speaker_role_required";return false;}
 if(!nativeWindowContextRead(channel+0x1598,&engine,8)||!engine){diagnostic.error="native_bus_engine_unavailable_no_default_model_fallback";return false;}
 if(!engineRole(engine)){diagnostic.error="exact_native_bus_engine_model_role_required";return false;}
 diagnostic.engine=engine;
 // Native getter's non-null branch forwards to existing engine.slot29(false).
 // Never invoke the null-engine global default-model initializer.
 auto source=(uintptr_t)function<const void*(*)(void*)>(0x356fc60)((void*)channel);diagnostic.nativeModel=source;
 SpeakerVector before,after,local;
 if(!same()||!speakerVector(source,before)){
  diagnostic.error="native_bus_speaker_vector_unavailable_or_out_of_bounds"; // compatibility field
  uintptr_t v[3]{};
  if(source&&same()&&nativeWindowContextRead(source,v,sizeof(v))&&!v[0]&&!v[1]&&!v[2]){diagnostic.nativeModelEmpty=true;diagnostic.detail="native_bus_speaker_model_empty_unresolved";}
  else diagnostic.detail="native_bus_speaker_model_unreadable_invalid_bounds_or_scope_changed";
  return false;
 }
 function<void*(*)(void*,const void*)>(0x2207070)(model,(const void*)source);
 auto second=(uintptr_t)function<const void*(*)(void*)>(0x356fc60)((void*)channel);
 if(!same()||second!=source||!speakerVector(source,after)||!(before==after)||!speakerVector((uintptr_t)model,local)||local.positions!=before.positions){diagnostic.error="native_bus_speaker_model_changed_during_copy";return false;}
 return true;
}
// Same 0x58-byte local model as the native factory and the existing Group/FX path.
struct LocalSpeaker {
 alignas(8) unsigned char data[0x58]{};
 explicit LocalSpeaker(int id){function<void*(*)(void*,int)>(0x2206e80)(data,id);}
 ~LocalSpeaker(){function<void(*)(void*)>(0x1d4c7e0)(data);}
 LocalSpeaker(const LocalSpeaker&)=delete;
 LocalSpeaker&operator=(const LocalSpeaker&)=delete;
};
static bool readAudioSpeaker(uintptr_t primary,int&id,std::vector<int>&positions,SpeakerRead&diagnostic){
 uintptr_t state=0,channel=0,again=0,owner=0;
 if(!audioState(primary,state,channel)||!channel){diagnostic.error="native_audio_channel_unavailable";return false;}
 LocalSpeaker model(-1);
 if(!readSpeakerModel(primary,state,1,model.data,diagnostic))return false;
 SpeakerVector v;
 if(!speakerVector((uintptr_t)model.data,v)){diagnostic.error="native_audio_speaker_model_empty_or_invalid";return false;}
 const int observed=function<int(*)(void*)>(0x22085e0)(model.data);
 if(!audioState(primary,again,owner)||again!=state||owner!=channel){diagnostic.error="native_audio_channel_changed_during_read";return false;}
 id=observed;positions=v.positions;return true;
}
static bool isAudioSpeaker(uintptr_t object,const Speaker&speaker){
 uintptr_t vt=0;SpeakerVector v;
 return object&&nativeWindowContextRead(object,&vt,8)&&vt==image()+0x5f77b90&&
  speakerVector(object+0x10,v)&&v.positions==speaker.positions;
}
// The Audio factory (0x1e898d0) stores a speaker object directly, not a Group/FX
// attributes list. Only its own detached default object may be replaced. The
// descriptor setter releases the old object and retains the new one. Release
// only the local constructor reference, never the descriptor's borrowed object.
template<class Runtime> static Applied configureAudio(Runtime&rt,uintptr_t target,uintptr_t primary,
                                                       const Settings&s,const Catalog&registry){
 Applied a;a.ref=target;
 auto*initial=find(registry,0);auto*choice=find(registry,s.speakerID);
 if(!registry.complete||!s.speaker||s.output||s.outside||!audioChoice(initial)||!audioChoice(choice)){
  a.error="registered_audio_mono_or_stereo_required";return a;
 }
 uintptr_t desc=0,original=0;
 auto privateModel=[&](uintptr_t&d,uintptr_t&object){
  uintptr_t state=0,channel=0,descriptorState=0;
  return audioState(primary,state,channel)&&!channel&&descriptor(primary,descriptorState,d,1)&&
   state==descriptorState&&nativeWindowContextRead(d+0x40,&object,8)&&object;
 };
 if(!rt.fresh()||!rt.detached(target)||!privateModel(desc,original)||!isAudioSpeaker(original,*initial)){
  a.error="fresh_detached_audio_factory_speaker_required";return a;
 }
 if(choice->id==initial->id){a.ok=a.speakerVerified=true;return a;}
 LocalSpeaker model(choice->id);
 auto mem=function<void*(*)(size_t)>(0x4ccb324)(0x68);
 if(!mem){a.error="native_audio_speaker_allocation_failed";return a;}
 Release next{function<BridgeUnknown*(*)(void*,const void*)>(0x1d4c010)(mem,model.data)};
 uintptr_t d=0,object=0;
 if(!isAudioSpeaker((uintptr_t)next.p,*choice)||!rt.fresh()||!rt.detached(target)||
    !privateModel(d,object)||d!=desc||object!=original||!isAudioSpeaker(object,*initial)){
  a.error="native_audio_factory_model_or_scope_changed";return a;
 }
 function<void(*)(void*,void*)>(0x3312a60)((void*)desc,next.p);
 a.speakerVerified=privateModel(d,object)&&d==desc&&object==(uintptr_t)next.p&&isAudioSpeaker(object,*choice);
 a.ok=a.speakerVerified&&rt.fresh()&&rt.detached(target);
 if(!a.ok)a.error="configured_private_audio_model_readback_or_scope_changed";
 return a;
}
static uintptr_t attribute(uintptr_t attrs,const char*key){if(!attrs)return 0;return(uintptr_t)function<void*(*)(void*,const char*)>(0x1998210)((void*)(attrs+0x18),key);}
static bool intAttribute(uintptr_t attrs,const char*key,int expected){auto p=attribute(attrs,key);unsigned short flags=0;int64_t value=0;return p&&nativeWindowContextRead(p+0x18,&flags,2)&&(flags&1)&&nativeWindowContextRead(p+0x10,&value,8)&&value==expected;}
static bool speakerAttribute(uintptr_t attrs,const Speaker&s){auto p=attribute(attrs,"speakerArr");unsigned short flags=0;uintptr_t object=0,vt=0,begin=0,end=0;return p&&nativeWindowContextRead(p+0x18,&flags,2)&&(flags&2)&&nativeWindowContextRead(p+0x10,&object,8)&&object&&nativeWindowContextRead(object,&vt,8)&&vt==image()+0x5f77b90&&nativeWindowContextRead(object+0x10,&begin,8)&&nativeWindowContextRead(object+0x18,&end,8)&&end>=begin&&(end-begin)==s.positions.size()*4&&[&](){std::vector<int>got(s.positions.size());return nativeWindowContextRead(begin,got.data(),end-begin)&&got==s.positions;}();}
// Adopt local attributes into the original channel creation descriptor. No live-channel setter.
static bool attach(uintptr_t desc,const Settings&s,const Speaker*speaker){
 auto alloc=function<void*(*)(size_t)>(0x4ccb324);auto raw=alloc(0x20);if(!raw)return false;
 Release attrs{function<BridgeUnknown*(*)(void*)>(0x45cdfb0)(raw)};if(!attrs.p)return false;
 if(s.speaker){alignas(8)unsigned char model[0x58]{};function<void*(*)(void*,int)>(0x2206e80)(model,s.speakerID);
  struct ModelEnd{void*p;~ModelEnd(){function<void(*)(void*)>(0x1d4c7e0)(p);}}end{model};
  auto mem=alloc(0x68);if(!mem)return false;auto obj=function<BridgeUnknown*(*)(void*,const void*)>(0x1d4c010)(mem,model);if(!obj)return false;
  bool stored=function<bool(*)(void*,const char*,void*,bool)>(0x45cf4d0)(attrs.p,"speakerArr",obj,true);
  // Original caller transfers its sole reference for mode1 (FVariant flags0x22, no AddRef).
  if(!stored){obj->release();return false;}if(!speakerAttribute((uintptr_t)attrs.p,*speaker))return false;
 }
 if(s.output){function<void(*)(void*,const char*,int)>(0x19989c0)(attrs.p,"outputBusID",s.outputID);if(!intAttribute((uintptr_t)attrs.p,"outputBusID",s.outputID))return false;}
 function<void(*)(void*,void*)>(0x3312a60)((void*)desc,attrs.p);uintptr_t stored=0;return nativeWindowContextRead(desc+0x40,&stored,8)&&stored==(uintptr_t)attrs.p;
}
#endif
}
