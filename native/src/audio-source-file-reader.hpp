#pragma once
#include "bridge-edit-ambient.hpp"
#include "audio-source-file-pins.hpp"
#include "media-browser-selected-path.hpp"
namespace audio_source_file {
struct Row{uintptr_t file=0,path=0,pathVT=0;audio_event_string::Snapshot filename,directory;std::wstring full;};
struct Frame{uintptr_t source=0,collection=0;std::vector<Row>rows;bool complete=false;const char*error="unobserved";};
static bool absolute(const std::wstring&p){return p.size()>2&&(((p[0]>=L'A'&&p[0]<=L'Z')||(p[0]>=L'a'&&p[0]<=L'z'))&&p[1]==L':'&&(p[2]==L'\\'||p[2]==L'/')||(p[0]==L'\\'&&p[1]==L'\\'));}
template<class Read,class Hold,class Count,class At,class Path,class Format>static Frame capture(Read read,Hold hold,Count count,At at,Path path,Format format,uintptr_t source,uintptr_t base){Frame f;f.source=source;auto fail=[&](const char*e){f.error=e;return f;};auto field=[&](uintptr_t a,uintptr_t&v){return a&&read(a,&v,8);};uintptr_t vt=0,fn=0;if(!field(source,vt)||vt!=base+0x5f97c08||!field(vt+53*8,fn)||fn!=base+0x1e33950||!field(source+0x1a8,f.collection)||!f.collection)return fail("exact_PAudioClip_file_collection_required");int n=count(source);if(n<1||n>64)return fail("complete_PAudioClip_source_file_count_1_to_64_required");
 auto string=[&](uintptr_t a){return audio_event_string::capture([](void*c,uintptr_t a,void*b,size_t n){return (*(Read*)c)(a,b,n);},&read,a,base);};
 for(int i=0;i<n;++i){Row row;row.file=at(f.collection,i);if(!row.file||!field(row.file,vt)||vt!=base+0x5ff9af8||!field(vt+26*8,fn)||fn!=base+0x21e43b0||!hold(row.file))return fail("exact_original_indexed_AudioFile_role_required");row.path=path(row.file);if(!row.path||!field(row.path,vt)||!media_browser_selected_path::exactPathRole(base,row.path+0x10,read)||!field(vt+26*8,fn)||fn!=base+0x45bcd70||!field(vt+44*8,fn)||fn!=base+0x45bd6c0||!hold(row.path))return fail("exact_original_FPath_or_FNPath_main_interface_role_required");row.pathVT=vt;row.filename=string(row.path+0x18);row.directory=string(row.path+0xc8);if(!row.filename.complete||!row.directory.complete||!row.filename.count||row.filename.count+row.directory.count+2>8194)return fail("bounded_complete_FPath_components_required");if(!format(row.path,row.full)||row.full.empty()||row.full.size()>8192||!absolute(row.full))return fail("formal_FPath_local_absolute_path_required_no_URI_guess");uintptr_t again=0;if(path(row.file)!=row.path||!field(row.file,vt)||vt!=base+0x5ff9af8||!field(row.path,vt)||(vt!=row.pathVT||!media_browser_selected_path::exactPathRole(base,row.path+0x10,read))||!audio_event_string::same(row.filename,string(row.path+0x18))||!audio_event_string::same(row.directory,string(row.path+0xc8)))return fail("AudioFile_FPath_identity_or_components_changed");f.rows.push_back(std::move(row));}
 uintptr_t collection=0;if(!field(source,vt)||vt!=base+0x5f97c08||!field(source+0x1a8,collection)||collection!=f.collection||count(source)!=n)return fail("PAudioClip_file_collection_changed");f.complete=true;f.error=nullptr;return f;}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.source!=b.source||a.collection!=b.collection||a.rows.size()!=b.rows.size())return false;for(size_t i=0;i<a.rows.size();++i){auto&x=a.rows[i];auto&z=b.rows[i];if(x.file!=z.file||x.path!=z.path||x.pathVT!=z.pathVT||x.full!=z.full||!audio_event_string::same(x.filename,z.filename)||!audio_event_string::same(x.directory,z.directory))return false;}return true;}
#ifndef AUDIO_SOURCE_FILE_CORE_ONLY
struct Native{std::vector<std::shared_ptr<BridgeUnknown>>held;uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);Frame capture(uintptr_t source){return audio_source_file::capture([](uintptr_t a,void*b,size_t n){return nativeWindowContextRead(a,b,n);},[&](uintptr_t p){if(!midiCensusCallable(midiCensusImage(),(BridgeUnknown*)p,1,nullptr))return false;held.push_back(audio_event_geometry::pin((BridgeUnknown*)p));return bool(held.back());},[](uintptr_t p){return slot<int(*)(void*)>((void*)p,53)((void*)p);},[&](uintptr_t c,int i){return (uintptr_t)((void*(*)(void*,int))(base+0x2210570))((void*)c,i);},[](uintptr_t p){return (uintptr_t)slot<void*(*)(void*)>((void*)p,26)((void*)p);},[&](uintptr_t p,std::wstring&out){std::vector<wchar_t>b(8194,0);auto ptr=b.data();bool ok=((bool(*)(void*,wchar_t**))(base+0x45bdce0))((void*)p,&ptr);if(!ok||ptr!=b.data())return false;auto end=std::find(b.begin(),b.end(),0);if(end==b.end())return false;out.assign(b.begin(),end);return out.size()<=8192&&WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,out.data(),(int)out.size(),nullptr,0,nullptr,nullptr)>0;},source,base);}};
static void pathJson(FILE*f,const std::string&s){fputc('"',f);for(unsigned char c:s){if(c=='"'||c=='\\'){fputc('\\',f);fputc(c,f);}else if(c<32)fprintf(f,"\\u%04x",c);else fputc(c,f);}fputc('"',f);}
static void emit(FILE*f,const Frame&a){fprintf(f,"{\"complete\":%s,\"source_clip\":\"%llx\",\"original_file_collection\":\"%llx\",\"files\":[",a.complete?"true":"false",(unsigned long long)a.source,(unsigned long long)a.collection);for(size_t i=0;i<a.rows.size();++i){auto&r=a.rows[i];if(i)fputc(',',f);int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,r.full.data(),(int)r.full.size(),nullptr,0,nullptr,nullptr);std::string path(n>0?n:0,'\0');if(n>0)WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,r.full.data(),(int)r.full.size(),&path[0],n,nullptr,nullptr);fprintf(f,"{\"index\":%zu,\"AudioFile\":\"%llx\",\"FPath\":\"%llx\",\"absolute_path\":",i,(unsigned long long)r.file,(unsigned long long)r.path);if(n>0)pathJson(f,path);else fputs("null",f);fputs(",\"path_source\":\"original_FPath_45bdce0\",\"disk_contents_hash_verified\":false}",f);}fputs("],\"error\":",f);jsonString(f,a.error);fputc('}',f);}
static void operation(FILE*f,const char*arg){
 using namespace audio_event_geometry;
 // D150 read-only detail projection. Reuse the exact, pinned before/after
 // source frames. Do not return an all-event graph or authorize a write.
 const bool detail=arg && !strncmp(arg,"detail:",7);
 if(detail){arg+=7;native_phases::next("detail_setup");}
 Request r;
 if(!parse(arg,r,false)||r.scope.pid!=GetCurrentProcessId()){
  controlError(f,"explicit_current_PID_root_path_Audio_event_identity_required");return;
 }
 auto p=currentProjectOwned();
 if(!p||(uintptr_t)p!=r.scope.root){if(p)p->release();controlError(f,"expected_active_root_mismatch");return;}
 const char*why=nullptr;auto history=checkedProjectHistory(p,&why);
 if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){
  p->release();controlError(f,"known_idle_history_required");return;
 }
 auto top=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);
 auto image=(const unsigned char*)GetModuleHandleW(nullptr);
 p0_audio_event_properties::ProjectFrame propertyFrame;
 const bool qualified=detail && liveBroker && bridgeThread && GetCurrentThreadId()==bridgeThread &&
  !p0_audio_event::deletionInFlight && propertyFrame.open({r.scope.pid,(uintptr_t)r.scope.root,(uintptr_t)r.event});
 audio_context_probe::Target target,closing;
 Audio before,after;Native native;Frame a,b;
 bool read=false,targetStable=false;const char*error=nullptr;
 // Only the detail reader gets per-snapshot region caching. A guarded
 // window ends before each independent observation. No messages or
 // unrelated project data enter it. Ordinary reads retain the old path.
 auto measured=[&](const char* phase,auto&& fn){
    if(!detail){fn();return true;}
    native_phases::next(phase);
    auto body=[&]{NativeRegionCacheScope regions;fn();};
    return nativeGuardedWindow(body,phase);
 };
 auto resolveTarget=[&](const char* phase,audio_context_probe::Target& out){
    bool found=false;
    return measured(phase,[&]{
      found=audio_context_probe::resolve(p,r.scope,out)&&(uintptr_t)out.event==r.event&&
            audio_context_probe::eventRole(out.event,image);
    }) && found;
 };
 bool binary=false;
 if(!measured("detail_binary",[&]{binary=audioSourceFileBinary((uintptr_t)image)&&audioGeometryBinary(image);}) || !binary)
  error="source_pinned_audio_source_file_methods_required";
 else if(!resolveTarget("detail_resolve",target))
  error=target.event&&(uintptr_t)target.event==r.event?"Audio_target_is_not_an_Audio_event":target.event?"Audio_event_path_points_to_another_event":"fresh_explicit_typed_Audio_target_required";
 else if(!measured("detail_audio",[&]{before=audio(target.event,target.parent,target.own,r.scope.path,image);}) || !before.complete)
  error=before.error?before.error:"complete_target_Audio_frame_required";
 else{
  // The source's own file/path callbacks intentionally remain outside a
  // cached region. Their two independent captures have separate timings.
  if(detail)native_phases::next("detail_source");
  a=native.capture(before.payload.sourceClip);
  if(detail)native_phases::next("detail_source_confirm");
  if(a.complete)b=native.capture(before.payload.sourceClip);
  read=audio_source_file::same(a,b);
  if(!read)error=a.error?a.error:b.error?b.error:"source_file_frame_changed";
  else if(!resolveTarget("detail_resolve_confirm",closing))error="Audio_target_membership_or_identity_changed";
  else{
    bool readOk=measured("detail_audio_confirm",[&]{after=audio(closing.event,closing.parent,closing.own,r.scope.path,image);});
    targetStable=readOk && audioSame(before,after);
    if(!targetStable)error=after.error?after.error:"target_Audio_context_or_payload_changed";
  }
 }
 if(detail)native_phases::next("detail_history");
 // The final history observation follows every target/source read. Unrelated
 // MIDI/Audio payload is outside this read's scope and is never called unchanged.
 auto active=currentProjectOwned();
 bool historyStable=active==p&&checkedProjectHistory(p,&why)==history&&
  !bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==top&&bridge_edit::redo<Entry>(history)==redo;
 if(active)active->release();
 const bool detailAvailable=detail && read && targetStable && historyStable && qualified && after.complete && propertyFrame.unchangedHistory();
 if(detail && read && targetStable && historyStable && !detailAvailable)error="audio_detail_frame_unavailable";
 bool ok=read&&targetStable&&historyStable&&(!detail || detailAvailable);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"live_event_source_file_path_join\":%s,\"two_source_file_frames_identical\":%s,\"target_audio_frame_unchanged\":%s,\"project_history_unchanged\":%s,\"project_graph_history_unchanged\":null,\"unrelated_project_content_observed\":false,\"observation_scope\":\"target_audio_source_and_project_history\",\"event_id\":\"%llx\",\"source_files\":",
  ok?"true":"false",ok?"true":"false",read?"true":"false",targetStable?"true":"false",historyStable?"true":"false",(unsigned long long)r.event);
 if(detail)native_phases::next("detail_emit");
 emit(f,a);
 if(detailAvailable){
  char name[1024]{};
  WideCharToMultiByte(CP_UTF8,0,after.name,-1,name,sizeof(name),nullptr,nullptr);
  fprintf(f,",\"active_root\":\"%llx\",\"detail\":{\"event_id\":\"%llx\",\"name\":",
          (unsigned long long)r.scope.root,(unsigned long long)after.id);
  jsonString(f,name);
  fputs(",\"event_path\":[",f);
  for(size_t i=0;i<after.path.size();++i)fprintf(f,"%s%d",i?",":"",after.path[i]);
  fprintf(f,"],\"state_token\":\"%s\",\"source_sample_rate\":%.9g,"
            "\"project_start_seconds\":%.17g,\"project_end_seconds\":%.17g,"
            "\"Move_source_units_eligible\":true,\"Trim_source_units_eligible\":%s",
            token(after).c_str(),after.sampleRate,after.context.parentStart,after.formalEnd,
            sourceDomain(after)!=audio_source_unit_domain::Kind::Unknown?"true":"false");
  const auto base=(uintptr_t)image;
  native_phases::next("detail_properties");
  // D153: reuse only span queries across this pure profile check.
  // Every byte match still runs. End before property emission or callbacks.
  const bool propertiesProfile=[&]{ NativeRegionCacheScope regions; return p0_audio_event_properties::profile(base); }();
  if(propertiesProfile && p0_audio_event_properties::linearGain(after.payload.gainBits)>=0){
    fputs(",\"properties\":",f);p0_audio_event_properties::emitProperties(f,after);
  }
  native_phases::next("detail_fades");
  // D153: reuse only span queries across this pure profile check.
  // Every byte match still runs. End before property emission or callbacks.
  const bool fadesProfile=[&]{ NativeRegionCacheScope regions; return p0_audio_event_fades::profile(base); }();
  if(fadesProfile){
    fputs(",\"fades\":",f);p0_audio_event_fades::emitFades(f,after,base);
  }
  fputc('}',f);
 }
 fputs(",\"file_hash_or_loaded_PCM_verified\":false,\"Pool_browser_membership_verified\":false,\"query_cache_maintenance_possible\":true,\"setter_called\":false,\"import_or_aggregate_created\":false,\"error\":",f);
 jsonString(f,error?error:historyStable?nullptr:"active_project_or_history_changed");fputc('}',f);p->release();
}
#endif
}
