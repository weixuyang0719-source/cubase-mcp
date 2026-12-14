#pragma once
#include <unordered_map>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
#include "unified-track-create-kind.hpp"
#include "unified-audio-track-factory-profile.hpp"
#include "unified-track-create-observer.hpp"
#include "unified-track-create-profile.hpp"
#include "unified-track-color.hpp"
#include "unified-track-channel-config.hpp"
#include "unified-track-channel-config-profile.hpp"
// D94. Do not carry a speaker registry or its name data across a host action.
template<class Read>
static unified_track_channel_config::Catalog observeSpeakerCatalog(uintptr_t image,Read read,bool* fault=nullptr){
 unified_track_channel_config::Catalog result;
 auto scan=[&]{NativeRegionCacheScope regions;result=unified_track_channel_config::catalog(image,read);};
 if(!nativeGuardedWindow(scan,"track_speaker_catalog")){if(fault)*fault=true;return {};}
 return result;
}
struct UnifiedTrackFresh {

 unified_track_channel_config::Settings settings;unified_track_channel_config::Catalog speakerCatalog;std::vector<unified_track_channel_config::Applied>configurationApplied;unsigned outsideQueued=0;bool settingsVerified=false;BridgeUnknown*mixerService=nullptr;void*channelDirectory=nullptr,*anchorChannel=nullptr;mixer_routing_provider::Row outputBefore;
 ~UnifiedTrackFresh(){if(mixerService)mixerService->release();}
 RouteRead routingMemory(){auto b=(uintptr_t)GetModuleHandleW(nullptr);auto dos=(IMAGE_DOS_HEADER*)b;auto nt=(IMAGE_NT_HEADERS64*)(b+dos->e_lfanew);return RouteRead{mixer_routing_provider::copy,nullptr,b,nt->OptionalHeader.SizeOfImage,true};}
 bool acquireMixer(){using Lookup=Result(*)(void*,const unsigned char*,void**);if(!liveBroker||slot<Lookup>(liveBroker,3)(liveBroker,mixerID,(void**)&mixerService)!=OK||!mixerService)return false;auto root=slot<void*(*)(void*,const char*,int)>(mixerService,6)(mixerService,"VST Mixer",0);int count=root?slot<int(*)(void*)>(root,10)(root):-1;unsigned found=0;if(count<0||count>512)return false;for(int i=0;i<count;++i){auto node=slot<void*(*)(void*,int)>(root,11)(root,i);auto name=node?slot<const char*(*)(void*)>(node,3)(node):nullptr;if(name&&!strcmp(name,"Channels")){channelDirectory=node;++found;}}return found==1;}
 bool mixerCurrent(){if(!mixerService||!channelDirectory)return false;auto root=slot<void*(*)(void*,const char*,int)>(mixerService,6)(mixerService,"VST Mixer",0);int count=root?slot<int(*)(void*)>(root,10)(root):-1;unsigned found=0;bool same=false;if(count<0||count>512)return false;for(int i=0;i<count;++i){auto node=slot<void*(*)(void*,int)>(root,11)(root,i);auto name=node?slot<const char*(*)(void*)>(node,3)(node):nullptr;if(name&&!strcmp(name,"Channels")){++found;same=node==channelDirectory;}}return found==1&&same;}
 bool settingsCurrent(){
  auto read=[](uintptr_t p,void*d,size_t n){return nativeWindowContextRead(p,d,n);};
  if(settings.speaker){auto now=observeSpeakerCatalog((uintptr_t)GetModuleHandleW(nullptr),read);if(!now.complete||now.rows!=speakerCatalog.rows)return false;}
  if(settings.output){if(!mixerCurrent()||settings.anchorEpoch!=controlEpoch||pluginResolveChannel(channelDirectory,settings.anchorSerial)!=anchorChannel)return false;auto memory=routingMemory();auto now=mixer_routing_provider::inspect(anchorChannel,"outputBus",memory);if(!now.role||!now.stable||now.binding!=outputBefore.binding||now.current!=outputBefore.current||now.filterRole!=outputBefore.filterRole||!mixer_routing_provider::same(now.options,outputBefore.options))return false;}
  return true;
 }
 static bool configureSettings(void*c,BridgeUnknown*g){auto&r=*(UnifiedTrackFresh*)c;if(!configureColor(c,g))return false;if(!r.settings.speaker&&!r.settings.output)return true;if(r.kind=="audio"&&observedKind(g)!="audio")return false;auto*p=r.colorPrimary(g);if(!p)return false;
  struct Runtime{UnifiedTrackFresh&r;BridgeUnknown*p;uintptr_t desc=0,state=0;
   bool fresh(){return r.current()&&r.settingsCurrent();}
   bool detached(uintptr_t target){if(unified_track_observer::find(r.beforeTree,target))return false;auto project=currentProjectOwned();if(!project)return false;auto f=UnifiedTrackFresh::stable(project);project->release();return unified_track_observer::same(r.beforeTree,f);}
   bool emptyDescriptor(uintptr_t){uintptr_t attrs=1;return unified_track_channel_config::descriptor((uintptr_t)p,state,desc,r.kind=="group"?4:5)&&nativeWindowContextRead(desc+0x40,&attrs,8)&&!attrs;}
   bool attach(uintptr_t,const unified_track_channel_config::Settings&s,const unified_track_channel_config::Speaker*speaker){return unified_track_channel_config::attach(desc,s,speaker);}
   bool speakerAttribute(uintptr_t,const unified_track_channel_config::Speaker&s){uintptr_t a=0;return nativeWindowContextRead(desc+0x40,&a,8)&&unified_track_channel_config::speakerAttribute(a,s);}
   bool outputAttribute(uintptr_t,int id){uintptr_t a=0;return nativeWindowContextRead(desc+0x40,&a,8)&&unified_track_channel_config::intAttribute(a,"outputBusID",id);}
  };Runtime runtime{r,p};auto result=r.kind=="audio"?
   unified_track_channel_config::configureAudio(runtime,(uintptr_t)g,(uintptr_t)p,r.settings,r.speakerCatalog):
   unified_track_channel_config::configure(runtime,(uintptr_t)g,r.settings,unified_track_channel_config::find(r.speakerCatalog,r.settings.speakerID));r.configurationApplied.push_back(result);p->release();return result.ok;
 }

 bool verifySettings(const std::vector<BridgeUnknown*>&refs){if(!settings.any())return true;if(settings.output&&!mixerCurrent())return false;if(settings.speaker){auto read=[](uintptr_t p,void*d,size_t n){return nativeWindowContextRead(p,d,n);};auto now=observeSpeakerCatalog((uintptr_t)GetModuleHandleW(nullptr),read);if(!now.complete||now.rows!=speakerCatalog.rows)return false;}if(kind=="audio"){
   auto*expected=unified_track_channel_config::find(speakerCatalog,settings.speakerID);
   if(!settings.speaker||settings.output||settings.outside||!unified_track_channel_config::audioChoice(expected))return false;
   for(auto*g:refs){
    if(observedKind(g)!="audio")return false;
    unified_track_channel_config::Release p{colorPrimary(g)};
    int id=-1;std::vector<int>positions;unified_track_channel_config::SpeakerRead diagnostic;
    if(!p.p||!unified_track_channel_config::readAudioSpeaker((uintptr_t)p.p,id,positions,diagnostic)||
       id!=expected->id||positions!=expected->positions)return false;
   }
   return !refs.empty();
  }
  for(auto*g:refs){auto*p=colorPrimary(g);if(!p)return false;uintptr_t state=0,desc=0;bool valid=unified_track_channel_config::descriptor((uintptr_t)p,state,desc,kind=="group"?4:5);if(valid&&settings.speaker){alignas(8)unsigned char model[0x58]{};unified_track_channel_config::function<void*(*)(void*,int)>(0x2206e80)(model,-1);unified_track_channel_config::SpeakerRead speakerRead;bool got=unified_track_channel_config::readSpeakerModel((uintptr_t)p,state,kind=="group"?4:5,model,speakerRead);int id=got?unified_track_channel_config::function<int(*)(void*)>(0x22085e0)(model):-1;unified_track_channel_config::function<void(*)(void*)>(0x1d4c7e0)(model);valid=got&&id==settings.speakerID;}
   if(valid&&settings.output){auto channel=slot<BridgeUnknown*(*)(void*)>((void*)state,28)((void*)state);BridgeUnknown*identity=channel?pluginStandardIdentity(channel):nullptr;auto resolved=identity?pluginResolveChannel(channelDirectory,0,identity):nullptr;if(identity)identity->release();auto memory=routingMemory();auto row=resolved?mixer_routing_provider::inspect(resolved,"outputBus",memory):mixer_routing_provider::Row{};valid=row.role&&row.stable&&row.currentKnown&&row.current==settings.outputID;}
   p->release();if(!valid)return false;
  }if(settings.outside)for(auto*g:refs){auto*n=unified_track_observer::find(afterTree,(uintptr_t)g);if(!n||n->parent!=beforeTree.nodes[0].id)return false;}return true;
 }
 static void emitSettings(FILE*f,UnifiedTrackFresh&r){
 fprintf(f,"\"configuration\":{\"policy\":\"%s\",\"available\":%s,\"observed\":",r.settings.speaker?"speaker_arrangement_id":"native_default",r.settings.speaker&&r.settingsVerified?"true":"false");if(r.settings.speaker&&r.settingsVerified)fprintf(f,"%d",r.settings.speakerID);else fputs("null",f);fputs(",\"reason\":\"explicit_registered_ID_native_getter_or_unqualified_native_default\"},",f);
 fprintf(f,"\"output_routing\":{\"policy\":\"%s\",\"available\":%s,\"observed\":",r.settings.output?"native_destination":"native_default",r.settings.output&&r.settingsVerified?"true":"false");if(r.settings.output&&r.settingsVerified)fprintf(f,"%d",r.settings.outputID);else fputs("null",f);fputs(",\"reason\":\"explicit_formal_output_menu_ID_native_integer_getter_or_unqualified_native_default\"},",f);
fprintf(f,"\"requested_channel_settings\":{\"speaker_explicit\":%s,\"speaker_arrangement_id\":%d,\"output_explicit\":%s,\"native_output_bus_id\":%d,\"outside_folder_explicit\":%s,\"outside_insert_commands_queued\":%u,\"post_Submit_native_readback_verified\":%s,\"global_AddTrack_settings_changed\":false,\"detached_results\":[",r.settings.speaker?"true":"false",r.settings.speakerID,r.settings.output?"true":"false",r.settings.outputID,r.settings.outside?"true":"false",r.outsideQueued,r.settingsVerified?"true":"false");for(size_t i=0;i<r.configurationApplied.size();++i){auto&a=r.configurationApplied[i];if(i)fputc(',',f);fprintf(f,"{\"ref\":\"%llx\",\"ok\":%s,\"descriptor_was_empty\":%s,\"speaker_attribute_verified\":%s,\"output_attribute_verified\":%s,\"error\":",(unsigned long long)a.ref,a.ok?"true":"false",a.descriptorWasEmpty?"true":"false",a.speakerVerified?"true":"false",a.outputVerified?"true":"false");jsonString(f,a.error.c_str());fputc('}',f);}fputs("]},",f);}

 unsigned pid=0;uintptr_t root=0;
 NativeTransportState before{};
 bool colorRequested=false;int colorIndex=-1;uint64_t paletteToken=0;uintptr_t projectPrimary=0;std::string kind;
 // R61 (build 47): kind=mixed -- the requested kind per created track, and the class each one was observed as.
 std::vector<std::string> perItemKinds,observedKinds;bool kindsVerified=false;
 // The native class of one created track (generic reference), by the source-proven class map; Group / FX by their
 // shared channel-track class (vt 0x61e3b18 / 0x61e3fd8) and the role word at +0x1b0 (1 group, 7 fx), the same test
 // colorPrimary uses. "audio" = MAudioTrackEvent (its UI subtype is not assessed). "unknown" otherwise.
 static std::string observedKind(BridgeUnknown*g){auto image=(uintptr_t)GetModuleHandleW(nullptr);if(!g)return "unknown";auto*p=normalLeftPrimary(g,(const unsigned char*)image);if(!p)return "unknown";void*pv=nullptr,*gv=nullptr;std::string out="unknown";if(nativePointerAt(p,0,&pv)&&nativePointerAt(g,0,&gv)){auto type=project_track_type::inspect(image,(uintptr_t)g,(uintptr_t)gv,nativeWindowContextRead);if(type.verified&&type.primary==(uintptr_t)p&&type.type){const std::string n=type.type->name;out=n=="MMidiTrackEvent"?"midi":n=="MInstrumentTrackEvent"?"instrument":n=="MAudioTrackEvent"?"audio":n=="MFolderTrack"?"folder":"unknown";}else{int role=0;if((uintptr_t)pv==image+0x61e3b18&&(uintptr_t)gv==image+0x61e3fd8&&nativeWindowContextRead((uintptr_t)p+0x1b0,&role,4))out=role==1?"group":role==7?"fx":"unknown";}}p->release();return out;}
 unified_track_color::Palette paletteBefore;std::vector<std::pair<uintptr_t,unified_track_color::Apply>> colorApplied;bool finalColorsVerified=false;
 bool paletteCurrent(){return !colorRequested||unified_track_color::same(paletteBefore,unified_track_color::capture(projectPrimary));}
 BridgeUnknown*colorPrimary(BridgeUnknown*g){auto image=(uintptr_t)GetModuleHandleW(nullptr);auto*p=normalLeftPrimary(g,(const unsigned char*)image);if(!p)return nullptr;void*pv=nullptr,*gv=nullptr;bool known=nativePointerAt(p,0,&pv)&&nativePointerAt(g,0,&gv);auto type=project_track_type::inspect(image,(uintptr_t)g,(uintptr_t)gv,nativeWindowContextRead);if(type.verified)known=known&&type.primary==(uintptr_t)p;else{int role=0;known=known&&(kind=="group"||kind=="fx")&&(uintptr_t)pv==image+0x61e3b18&&(uintptr_t)gv==image+0x61e3fd8&&nativeWindowContextRead((uintptr_t)p+0x1b0,&role,4)&&role==(kind=="group"?1:7);}BridgeUnknown*back=nullptr;known=known&&p->query(genericEventID,(void**)&back)==OK&&back==g;if(back)back->release();if(!known){p->release();return nullptr;}return p;}
 static bool configureColor(void*c,BridgeUnknown*g){auto&r=*(UnifiedTrackFresh*)c;if(!r.colorRequested)return true;auto*p=r.colorPrimary(g);if(!p)return false;struct Runtime {UnifiedTrackFresh&r;BridgeUnknown*g,*p;
  unified_track_color::Palette palette(){return unified_track_color::capture(r.projectPrimary);}
  bool detached(void*target){if(target!=g||unified_track_observer::find(r.beforeTree,(uintptr_t)g)||!r.current())return false;auto project=currentProjectOwned();if(!project)return false;auto now=UnifiedTrackFresh::stable(project);project->release();return unified_track_observer::same(r.beforeTree,now);}
  unified_track_color::Index get(void*){return unified_track_color::readPrimary(p);}void set(void*,int i){unified_track_color::setPrimary(p,i);}void clearOverride(void*){unified_track_color::clearPrimaryOverride(p);}
 };Runtime rt{r,g,p};auto result=unified_track_color::applyDetached(rt,r.paletteBefore,r.paletteToken,r.pid,r.root,g,r.colorIndex);r.colorApplied.emplace_back((uintptr_t)g,result);p->release();return result.ok;}
 bool verifyColors(const std::vector<BridgeUnknown*>&refs){if(!colorRequested)return true;if(colorApplied.size()!=refs.size()||!paletteCurrent())return false;for(auto*g:refs){auto*p=colorPrimary(g);if(!p)return false;auto index=unified_track_color::readPrimary(p);p->release();if(!index.available||index.value!=colorIndex||index.customColorPresent||index.overridePresent)return false;}return true;}
 static void emitColors(FILE*f,UnifiedTrackFresh&r){fprintf(f,"\"color\":{\"policy\":\"%s\",\"palette_index\":%d,\"native_GetColorIndex_after_Submit_verified\":%s,\"global_AddTrack_configuration_changed\":false,\"detached_results\":[",r.colorRequested?"palette_index":"native_default",r.colorIndex,r.finalColorsVerified?"true":"false");for(size_t i=0;i<r.colorApplied.size();++i){auto&x=r.colorApplied[i];if(i)fputc(',',f);fprintf(f,"{\"generic_ref\":\"%llx\",\"ok\":%s,\"before_available\":%s,\"before_index\":%d,\"after_available\":%s,\"after_index\":%d,\"native_setter_calls\":%u,\"native_override_clear_calls\":%u}",(unsigned long long)x.first,x.second.ok?"true":"false",x.second.before.available?"true":"false",x.second.before.value,x.second.after.available?"true":"false",x.second.after.value,x.second.setterCalls,x.second.overrideClearCalls);}fputs("]},",f);}

 unified_track_observer::Frame beforeTree,afterTree;unified_track_observer::Result treeResult;bool allowNativeFolder=false;
 static unified_track_observer::Frame convert(const project_track_tree::Frame&f){unified_track_observer::Frame out;out.complete=f.complete;for(auto&x:f.nodes){unified_track_observer::Node n;n.id=x.id;n.parent=x.parent;n.vt=x.vt;n.primary=x.type.primary;n.path=x.path;n.name=x.name;n.role=x.type.verified?x.type.type->name:"";n.error=x.type.error?x.type.error:"";n.track=x.track;n.nameKnown=x.nameKnown;n.iteratorKnown=x.iteratorKnown;n.verified=x.type.verified;out.nodes.push_back(n);}return out;}
 static unified_track_observer::Frame stable(BridgeUnknown*p){auto a=project_track_tree::channelSettingsTree(p);if(!a.complete)return convert(a);auto b=project_track_tree::channelSettingsTree(p);auto f=convert(a);if(!project_track_tree::same(a,b))f.complete=false;return f;}
 static bool preflight(void*c,BridgeUnknown*p){auto&r=*(UnifiedTrackFresh*)c;return r.current()&&r.paletteCurrent()&&r.settingsCurrent()&&unified_track_observer::same(r.beforeTree,stable(p));}
 static bool verify(void*c,BridgeUnknown*p,const std::vector<BridgeUnknown*>&refs,const std::vector<std::wstring>&names,bool present){auto&r=*(UnifiedTrackFresh*)c;r.afterTree=stable(p);if(!present)return unified_track_observer::same(r.beforeTree,r.afterTree);std::vector<uintptr_t>ids;for(auto*x:refs)ids.push_back((uintptr_t)x);r.treeResult=unified_track_observer::verify(r.beforeTree,r.afterTree,ids,names,r.allowNativeFolder);r.finalColorsVerified=r.colorRequested&&r.verifyColors(refs);r.settingsVerified=r.settings.any()&&r.verifySettings(refs);if(!r.perItemKinds.empty()){r.observedKinds.clear();r.kindsVerified=refs.size()==r.perItemKinds.size();for(size_t i=0;i<refs.size();++i){r.observedKinds.push_back(observedKind(refs[i]));if(i>=r.perItemKinds.size()||r.observedKinds.back()!=r.perItemKinds[i])r.kindsVerified=false;}}return r.treeResult.ok&&(!r.colorRequested||r.finalColorsVerified)&&(!r.settings.any()||r.settingsVerified)&&(r.perItemKinds.empty()||r.kindsVerified);}
 static void emit(FILE*f,void*c){auto&r=*(UnifiedTrackFresh*)c;emitColors(f,r);emitSettings(f,r);if(!r.perItemKinds.empty()){fputs("\"per_item_kinds\":[",f);for(size_t i=0;i<r.perItemKinds.size();++i){fprintf(f,"%s{\"index\":%zu,\"requested_kind\":",i?",":"",i);jsonString(f,r.perItemKinds[i].c_str());fputs(",\"observed_kind\":",f);if(i<r.observedKinds.size())jsonString(f,r.observedKinds[i].c_str());else fputs("null",f);fputc('}',f);}fprintf(f,"],\"per_item_kinds_verified\":%s,",r.kindsVerified?"true":"false");}fprintf(f,"\"recursive_tree_observation\":{\"complete\":%s,\"verified\":%s,\"original_node_count\":%zu,\"observed_node_count\":%zu,\"error\":",r.afterTree.complete?"true":"false",r.treeResult.ok?"true":"false",r.beforeTree.nodes.size(),r.afterTree.nodes.size());jsonString(f,r.treeResult.error.c_str());fputs(",\"native_automatic_folder_refs\":[",f);for(size_t i=0;i<r.treeResult.automaticFolders.size();++i)fprintf(f,"%s\"%llx\"",i?",":"",(unsigned long long)r.treeResult.automaticFolders[i]);fputs("],\"requested_root_context_not_actual_direct_root_placement_promise\":true,\"new_target_placements\":[",f);bool comma=false;for(auto&n:r.afterTree.nodes){if(unified_track_observer::find(r.beforeTree,n.id))continue;bool folder=false;for(auto id:r.treeResult.automaticFolders)if(id==n.id)folder=true;if(folder)continue;if(comma)fputc(',',f);comma=true;fprintf(f,"{\"ref\":\"%llx\",\"parent_ref\":\"%llx\",\"placement\":\"%s\",\"path\":[",(unsigned long long)n.id,(unsigned long long)n.parent,n.parent==r.beforeTree.nodes[0].id?"direct_root":"native_auto_folder");for(size_t i=0;i<n.path.size();++i)fprintf(f,"%s%u",i?",":"",n.path[i]);fputs("]}",f);}fputs("]},",f);}

 bool current(){
  if(pid!=GetCurrentProcessId())return false;
  NativeProjectActivationRuntime rt;auto a=rt.snapshot();auto broker=rt.brokerRoot();auto b=rt.snapshot();
  NativeTransportState now;const char*why=nullptr;
  HWND hwnd=hostMenuOwner();
  return nativeActivationSameRegistry(a,b)&&rt.brokerAvailable()&&!a.busy&&!a.blocked&&a.activeRoot==root&&broker==root&&hwnd&&GetWindowThreadProcessId(hwnd,nullptr)==GetCurrentThreadId()&&readNativeTransport(now,&why)&&transportHeld(now,before);
 }
 static bool check(void*p){return ((UnifiedTrackFresh*)p)->current();}
};
static bool unifiedTrackHexDecode(const char*in,char*out,size_t capacity){size_t n=strlen(in);if(!n||(n&1)||n/2>=capacity)return false;for(size_t i=0;i<n/2;++i){auto nib=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};int a=nib(in[2*i]),b=nib(in[2*i+1]);if(a<0||b<0)return false;out[i]=(char)((a<<4)|b);if(!out[i])return false;}out[n/2]=0;return true;}
static bool unifiedTrackScope(FILE*f,UnifiedTrackFresh&r){const char*why=nullptr;if(!readNativeTransport(r.before,&why)||!r.current()){controlError(f,"fresh_current_PID_project_GUI_and_readable_transport_required");return false;}return true;}
static void unifiedCreateTracks(FILE*f,unsigned long long id,const char*op){
 if(!op||strlen(op)>=bridge_ceiling::kWireBytes){controlError(f,"bounded_channel_creation_request_required");return;}   /* L5 (build 46a): was 2800 */
 unified_track_channel_config::Settings requested;std::string original=op?op:"",baseRequest=original;auto offset=original.find(":speaker_id=");
 if(offset!=std::string::npos){char token[17]{},tree[17]{},path[64]{},placement[24]{};unsigned long long epoch=0;int used=0;
  if(sscanf(original.c_str()+offset,":speaker_id=%d:speaker_token=%16[0-9a-f]:output_anchor=%llx-%u:output_id=%d:output_tree=%16[0-9a-f]:output_path=%63[0-9.a-z]:placement=%23[a-z_]%n",&requested.speakerID,token,&epoch,&requested.anchorSerial,&requested.outputID,tree,path,placement,&used)!=8||original[offset+used]||strlen(token)!=16||strlen(tree)!=16){controlError(f,"canonical_shared_channel_settings_suffix_required");return;}
  requested.speaker=requested.speakerID>=0;requested.speakerToken=strtoull(token,nullptr,16);requested.output=requested.anchorSerial!=0;requested.anchorEpoch=epoch;requested.outputTree=strtoull(tree,nullptr,16);requested.outside=false;
  if(requested.output){std::string q=path;size_t at=0;while(at<q.size()){auto stop=q.find('.',at);if(stop==std::string::npos)stop=q.size();auto part=q.substr(at,stop-at);int value=atoi(part.c_str());if(part.empty()||std::to_string(value)!=part||value>1023||requested.outputPath.size()>=5){controlError(f,"canonical_output_option_path_required");return;}requested.outputPath.push_back(value);at=stop+1;}if(!epoch||requested.outputPath.empty()){controlError(f,"formal_output_choice_required");return;}}
  if((!requested.speaker&&(requested.speakerID!=-1||requested.speakerToken))||(!requested.output&&(epoch||requested.outputID||requested.outputTree||strcmp(path,"none")))||strcmp(placement,"native_default")||!requested.any()){controlError(f,"explicit_settings_or_native_default_sentinels_required");return;}
  char canonical[400];snprintf(canonical,sizeof(canonical),":speaker_id=%d:speaker_token=%016llx:output_anchor=%llx-%u:output_id=%d:output_tree=%016llx:output_path=%s:placement=%s",requested.speakerID,(unsigned long long)requested.speakerToken,(unsigned long long)requested.anchorEpoch,requested.anchorSerial,requested.outputID,(unsigned long long)requested.outputTree,path,placement);if(original.substr(offset)!=canonical){controlError(f,"noncanonical_channel_settings");return;}baseRequest=original.substr(0,offset);op=baseRequest.c_str();
 }

 // Build 45: was count 1..64 with a 2048-byte name list in a 2800-byte wire. Any count up to the mixer-channel ceiling
 // (a track that has a channel cannot outnumber the channels); the name list is as long as the wire allows.
 unsigned pid=0,count=0;unsigned long long root=0;char kind[24]{};std::string hexText;int n=0;
 // Build 46: several kinds in one request: kind=mixed:count=N:kinds=<kind>,<kind>,... (one per name, in order). The
 // tracks are made by the same factory chain into ONE aggregate and ONE Submit, so they are one History entry.
 std::string mixedKinds;const char*mixedKindsAt=nullptr;std::vector<std::string> mixedTypes;std::vector<std::string> mixedKindNames;
 {static const char kTail[]=":configuration=native_default:output=native_default:parent=project_root";int head=0;
  const char*nameAt=op?strstr(op,":name_hex="):nullptr;const char*tailAt=nameAt?strstr(nameAt,kTail):nullptr;
  if(op&&nameAt&&!strncmp(op,"create_tracks:",14)){const char*kindsAt=strstr(op,":kinds=");if(kindsAt&&kindsAt<nameAt){mixedKinds.assign(kindsAt+7,nameAt);mixedKindsAt=kindsAt;}}
  if(!op||strlen(op)>=bridge_ceiling::kWireBytes||!nameAt||!tailAt||sscanf(op,"create_tracks:expected_pid=%u:expected_root=%llx:kind=%23[^:]:count=%u%n",&pid,&root,kind,&count,&head)!=4||op+head!=(mixedKindsAt?mixedKindsAt:nameAt)||
     !pid||!root||count<1||count>bridge_ceiling::kMixerChannels){controlError(f,"one_to_" BRIDGE_CEILING_CHANNELS_TEXT "_same_kind_explicit_names_native_default_project_root_required");return;}
  hexText.assign(nameAt+10,tailAt);if(hexText.empty()||hexText.find(':')!=std::string::npos){controlError(f,"explicit_name_hex_list_required");return;}
  n=int((tailAt-op)+(sizeof(kTail)-1));}
 const char*hex=hexText.c_str();
 int colorIndex=-1;char paletteHex[17]{};bool colorRequested=op[n]!=0;int consumed=0;
 if(colorRequested&&(sscanf(op+n,":color_index=%d:palette_token=%16[0-9a-f]%n",&colorIndex,paletteHex,&consumed)!=2||strlen(paletteHex)!=16||op[n+consumed]||colorIndex<0||colorIndex>511)){controlError(f,"canonical_explicit_palette_index_token_required");return;}
 std::string canonical;{char head[160];snprintf(head,sizeof(head),"create_tracks:expected_pid=%u:expected_root=%llx:kind=%s:count=%u:name_hex=",pid,root,kind,count);canonical=head;if(mixedKindsAt){canonical.resize(canonical.size()-10);canonical+=":kinds=";canonical+=mixedKinds;canonical+=":name_hex=";}canonical+=hexText;canonical+=":configuration=native_default:output=native_default:parent=project_root";}if(colorRequested){char suffix[100];snprintf(suffix,sizeof(suffix),":color_index=%d:palette_token=%s",colorIndex,paletteHex);canonical+=suffix;}if(canonical!=op){controlError(f,"noncanonical_create_tracks_request");return;}
 const bool mixed=!strcmp(kind,"mixed");
 if(mixed!=(mixedKindsAt!=nullptr)){controlError(f,"kinds_list_only_with_kind_mixed_and_required_for_it");return;}
 bool anyAudio=false,anyGroupFx=false;
 if(mixed){size_t at=0;while(at<=mixedKinds.size()){size_t next=mixedKinds.find(',',at);std::string k=mixedKinds.substr(at,next==std::string::npos?std::string::npos:next-at);
   const auto*t=k.empty()?nullptr:unifiedTrackKind(k.c_str());if(!t){controlError(f,"mixed_kind_entry_unsupported_or_empty");return;}
   if(k=="marker"){controlError(f,"marker_track_not_allowed_in_mixed_kinds_create_it_alone_count1");return;}
   anyAudio=anyAudio||k=="audio";anyGroupFx=anyGroupFx||k=="group"||k=="fx";mixedTypes.emplace_back(t->factory);mixedKindNames.push_back(k);if(next==std::string::npos)break;at=next+1;}
  if(mixedTypes.size()!=count){controlError(f,"mixed_kinds_count_mismatch");return;}
  if(colorRequested){controlError(f,"mixed_kinds_with_color_not_supported_create_per_kind_or_color_after");return;}}
 static const UnifiedTrackKind kMixedKind{"mixed","folder"};
 const auto*type=mixed?&kMixedKind:unifiedTrackKind(kind);if(!type){controlError(f,"unsupported_unified_track_kind");return;}
 std::vector<std::wstring> names;std::string list=hexText;char*context=nullptr;
 for(char*part=strtok_s(&list[0],",",&context);part;part=strtok_s(nullptr,",",&context)){char utf8[1024]{};wchar_t name[128]{};if(!unifiedTrackHexDecode(part,utf8,sizeof(utf8))||!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8,-1,name,128)||!name[0]){controlError(f,"valid_one_to127_UTF16_names_required");return;}for(auto*c=name;*c;++c)if(*c<32){controlError(f,"control_character_in_track_name");return;}names.emplace_back(name);}
 if(names.size()!=count||strstr(hex,",,")||hex[0]==','||hex[strlen(hex)-1]==','){controlError(f,"explicit_count_names_mismatch");return;}
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);auto read=[](uintptr_t p,void*out,size_t size){return nativeWindowContextRead(p,out,size);};if(!unifiedTrackFactoryProfile(image,read)){controlError(f,"unified_track_factory_source_profile_failed");return;}
 if((!strcmp(kind,"audio")||anyAudio)&&!unifiedAudioTrackFactoryProfile(image,read)){controlError(f,"Audio_Track_Class_registration_or_factory_profile_changed_no_factory");return;}
 if(!strcmp(kind,"marker")&&(count!=1||colorRequested||requested.any())){controlError(f,"marker_track_creation_requires_count1_native_defaults_no_factory");return;}
 if(!strcmp(kind,"marker")&&!unifiedMarkerTrackFactoryProfile(image,read)){controlError(f,"Marker_Track_Class_registration_or_factory_profile_changed_no_factory");return;}
 UnifiedTrackFresh fresh;fresh.pid=pid;fresh.root=(uintptr_t)root;if(!unifiedTrackScope(f,fresh))return;
 if(mixed&&requested.any()){controlError(f,"mixed_kinds_take_native_default_channel_settings_only");return;}
 fresh.settings=requested;if(requested.any()){
  const bool audio=!strcmp(kind,"audio");
  if(audio&&(!requested.speaker||requested.output||requested.outside)){controlError(f,"audio_only_accepts_registered_speaker_setting_no_factory");return;}
  if(!audio&&strcmp(kind,"group")&&strcmp(kind,"fx")){controlError(f,"explicit_channel_settings_only_Audio_Group_FX_no_factory");return;}
  if(!unifiedTrackChannelConfigurationProfile(image,read)){controlError(f,"shared_channel_configuration_profile_changed_no_factory");return;}
  if(requested.speaker){fresh.speakerCatalog=observeSpeakerCatalog(image,read);if(!fresh.speakerCatalog.complete||!unified_track_channel_config::find(fresh.speakerCatalog,requested.speakerID)||unified_track_channel_config::token(fresh.speakerCatalog,pid,(uintptr_t)root)!=requested.speakerToken){controlError(f,"registered_speaker_catalog_or_choice_changed_no_factory");return;}}
  if(audio&&!unified_track_channel_config::audioChoice(unified_track_channel_config::find(fresh.speakerCatalog,requested.speakerID))){controlError(f,"registered_audio_mono_or_stereo_required_no_factory");return;}
  if(requested.output){if(requested.anchorEpoch!=controlEpoch||!fresh.acquireMixer()||!(fresh.anchorChannel=pluginResolveChannel(fresh.channelDirectory,requested.anchorSerial))){controlError(f,"fresh_exact_output_reference_channel_required_no_factory");return;}auto memory=fresh.routingMemory();fresh.outputBefore=mixer_routing_provider::inspect(fresh.anchorChannel,"outputBus",memory);auto&row=fresh.outputBefore;unsigned matches=0;for(size_t i=0;i<row.options.items.size();++i){auto&q=row.options.items[i];if(q.path==requested.outputPath&&q.idKnown&&q.id==requested.outputID&&i<row.itemStates.size()&&row.itemStates[i].known&&row.itemStates[i].selectable)++matches;}if(!row.role||!row.stable||!row.provider||!row.options.available||row.options.truncated||row.filterRole!=(!strcmp(kind,"fx")?0x2718:0x2714)||mixer_routing_provider::treeToken(row.options)!=requested.outputTree||matches!=1){controlError(f,"same_kind_formal_native_output_menu_choice_required_no_factory");return;}}
  if(!audio&&(requested.speaker||requested.output)&&!fresh.channelDirectory&&!fresh.acquireMixer()){controlError(f,"existing_Mixer_directory_for_post_Submit_readback_required_no_factory");return;}
 }
 auto project=currentProjectOwned();if(!project){controlError(f,"current_project_unavailable");return;}fresh.beforeTree=UnifiedTrackFresh::stable(project);project->release();if(!unified_track_observer::valid(fresh.beforeTree)){controlError(f,"complete_stable_recursive_creation_baseline_required");return;}fresh.allowNativeFolder=!strcmp(kind,"group")||!strcmp(kind,"fx")||anyGroupFx;if(requested.outside)fresh.allowNativeFolder=false;fresh.kind=kind;fresh.perItemKinds=mixedKindNames;fresh.colorRequested=colorRequested;fresh.colorIndex=colorIndex;
 if(colorRequested){if(!unified_track_color::binary(image,read)){controlError(f,"track_color_original_profile_changed_no_factory");return;}NativeProjectActivationRuntime rt;auto registry=rt.snapshot();fresh.projectPrimary=registry.activeObject;if(!registry.available||registry.activeRoot!=fresh.root||!fresh.projectPrimary){controlError(f,"fresh_project_primary_for_palette_unavailable");return;}fresh.paletteBefore=unified_track_color::capture(fresh.projectPrimary);fresh.paletteToken=strtoull(paletteHex,nullptr,16);if(!fresh.paletteBefore.available||(size_t)colorIndex>=fresh.paletteBefore.colors.size()||unified_track_color::token(fresh.paletteBefore,pid,(uintptr_t)root)!=fresh.paletteToken){controlError(f,"palette_changed_or_requested_index_unavailable_no_factory");return;}}

 TrackFactoryCommonOptions options;options.names=&names;if(mixed)options.types=&mixedTypes;options.fresh=UnifiedTrackFresh::check;options.context=&fresh;options.preflight=UnifiedTrackFresh::preflight;options.verify=UnifiedTrackFresh::verify;options.emitObservation=UnifiedTrackFresh::emit;options.configureDetached=UnifiedTrackFresh::configureSettings;
 fprintf(f,"\"operation\":\"create_tracks\",\"common_factory_and_aggregate\":true,\"count\":%u,\"kind\":",count);jsonString(f,kind);
 if(mixed){fputs(",\"kinds\":[",f);size_t at=0,k=0;while(at<=mixedKinds.size()){size_t next=mixedKinds.find(',',at);if(k++)fputc(',',f);jsonString(f,mixedKinds.substr(at,next==std::string::npos?std::string::npos:next-at).c_str());if(next==std::string::npos)break;at=next+1;}fputs("],\"one_history_entry_for_all_kinds\":true",f);}
 fputs(",\"parent_policy\":\"project_root\",\"placement_policy\":\"native_default\",\"placement_observed_after_submit\":true,\"outside_folder_not_requested_or_promised\":true,\"routing_selected_tracks_or_sends_requested\":false,\"project_save_requested\":false,\"whole_original_music_routes_Mixer_verified\":false,\"name_encoding\":\"UTF16_JSON_u_escape\",",f);
 char argument[80];snprintf(argument,sizeof(argument),"%s:keep",type->factory);
 // One real shared native transaction: never per-kind copied engine.
 createTrackFactory(f,id,argument,&options);
}
static void unifiedUndoCreatedTracks(FILE*f,const char*op){
 unsigned pid=0;unsigned long long root=0;char labelhex[1024]{};int n=0;
 if(!op||strlen(op)>1300||sscanf(op,"undo_created_tracks:expected_pid=%u:expected_root=%llx:undo_label_hex=%1023s%n",&pid,&root,labelhex,&n)!=3||op[n]||!pid||!root){controlError(f,"explicit_creation_PID_root_exact_returned_label_required");return;}
 char canonical[1300];snprintf(canonical,sizeof(canonical),"undo_created_tracks:expected_pid=%u:expected_root=%llx:undo_label_hex=%s",pid,root,labelhex);if(strcmp(op,canonical)){controlError(f,"noncanonical_creation_undo_request");return;}
 UnifiedTrackFresh fresh;fresh.pid=pid;fresh.root=(uintptr_t)root;if(!unifiedTrackScope(f,fresh))return;
 char label[512]{};if(!unifiedTrackHexDecode(labelhex,label,sizeof(label))){controlError(f,"valid_returned_creation_label_hex_required");return;}
 for(auto*c=label;*c;++c)if((unsigned char)*c<32||(unsigned char)*c>126){controlError(f,"only_actual_ASCII_creation_label_supported");return;}
 // The original shared Undo independently requires this exact label at current native top,
 // calls native history once, and reports redo identity. Caller must separately read absence.
 undoBridgeTrack(f,label);
}

static void unifiedInspectCreationPalette(FILE*f,const char*op){unsigned pid=0;unsigned long long root=0;int n=0;if(!op||sscanf(op,"inspect_track_creation_palette:expected_pid=%u:expected_root=%llx%n",&pid,&root,&n)!=2||op[n]||!pid||!root){controlError(f,"canonical_fresh_PID_root_required");return;}char canonical[140];snprintf(canonical,sizeof(canonical),"inspect_track_creation_palette:expected_pid=%u:expected_root=%llx",pid,root);if(strcmp(op,canonical)){controlError(f,"noncanonical_palette_request");return;}UnifiedTrackFresh fresh;fresh.pid=pid;fresh.root=(uintptr_t)root;if(!unifiedTrackScope(f,fresh))return;uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);if(!unified_track_color::binary(image,nativeWindowContextRead)){controlError(f,"track_color_original_profile_changed");return;}NativeProjectActivationRuntime rt;auto registry=rt.snapshot();if(!registry.available||registry.activeRoot!=fresh.root){controlError(f,"fresh_project_primary_for_palette_unavailable");return;}auto palette=unified_track_color::capture(registry.activeObject);bool valid=palette.available&&fresh.current();fprintf(f,"\"ok\":true,\"read_only\":true,\"available\":%s,\"native_mutation_calls\":0,\"fallback_palette_creation_called\":false,\"global_AddTrack_configuration_changed\":false,\"palette_token\":",valid?"true":"false");if(valid)fprintf(f,"\"%016llx\"",(unsigned long long)unified_track_color::token(palette,pid,(uintptr_t)root));else fputs("null",f);fprintf(f,",\"palette_ref\":\"%llx\",\"choices\":[",(unsigned long long)palette.object);for(size_t i=0;valid&&i<palette.colors.size();++i)fprintf(f,"%s{\"palette_index\":%zu,\"native_color_uint32\":%u}",i?",":"",i,palette.colors[i]);fputs("],\"error\":",f);jsonString(f,valid?nullptr:palette.error?palette.error:"current_project_changed");fputs(",\"scope\":\"existing_project_UColorSet_native_indices_and_packed_values_not_color_space_conversion\"}",f);}

static void unifiedInspectTrackColor(FILE*f,const char*op){unsigned pid=0;unsigned long long root=0,target=0;int n=0;if(!op||sscanf(op,"inspect_project_track_color:expected_pid=%u:expected_root=%llx:track_ref=%llx%n",&pid,&root,&target,&n)!=3||op[n]||!pid||!root||!target){controlError(f,"canonical_fresh_PID_root_track_ref_required");return;}char canonical[180];snprintf(canonical,sizeof(canonical),"inspect_project_track_color:expected_pid=%u:expected_root=%llx:track_ref=%llx",pid,root,target);if(strcmp(op,canonical)){controlError(f,"noncanonical_track_color_read");return;}UnifiedTrackFresh fresh;fresh.pid=pid;fresh.root=(uintptr_t)root;if(!unifiedTrackScope(f,fresh))return;auto image=(uintptr_t)GetModuleHandleW(nullptr);if(!unified_track_color::binary(image,nativeWindowContextRead)){controlError(f,"track_color_original_profile_changed");return;}struct Held{BridgeUnknown*p=nullptr;~Held(){if(p)p->release();}} project,current,primary;project.p=currentProjectOwned();if(!project.p){controlError(f,"active_project_unavailable");return;}auto tree=UnifiedTrackFresh::stable(project.p);auto*node=unified_track_observer::find(tree,(uintptr_t)target);if(!tree.complete||!node||!node->track){controlError(f,"unique_complete_formal_track_ref_required");return;}if(project.p->query(genericEventID,(void**)&current.p)!=OK||!current.p){controlError(f,"project_generic_unavailable");return;}for(unsigned wanted:node->path){using It=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);Held it,next;it.p=slot<It>(current.p,28)(current.p);if(!it.p){controlError(f,"track_path_iterator_unavailable");return;}for(unsigned i=0;i<=wanted&&!slot<End>(it.p,4)(it.p);++i){auto child=slot<Next>(it.p,3)(it.p);if(i==wanted&&child)child->query(genericEventID,(void**)&next.p);}if(!next.p){controlError(f,"track_path_changed");return;}current.p->release();current.p=next.p;next.p=nullptr;}if((uintptr_t)current.p!=target){controlError(f,"track_path_identity_changed");return;}if(!node->verified){int role=0;auto*p=normalLeftPrimary(current.p,(const unsigned char*)image);if(p){nativeWindowContextRead((uintptr_t)p+0x1b0,&role,4);p->release();}fresh.kind=role==1?"group":role==7?"fx":"";}primary.p=fresh.colorPrimary(current.p);if(!primary.p){controlError(f,"track_primary_and_source_class_unverified");return;}auto before=unified_track_color::readPrimary(primary.p),after=unified_track_color::readPrimary(primary.p);bool same=before.available==after.available&&before.value==after.value&&before.customColorPresent==after.customColorPresent&&before.overridePresent==after.overridePresent&&fresh.current()&&unified_track_observer::same(tree,UnifiedTrackFresh::stable(project.p));fprintf(f,"\"ok\":%s,\"read_only\":true,\"track_ref\":\"%llx\",\"two_reads_stable\":%s,\"native_mutation_calls\":0,\"index_available\":%s,\"palette_index\":%d,\"custom_color_property_present\":%s,\"color_override_property_present\":%s,\"scope\":\"formal_target_native_color_index_not_rendered_RGB_or_inherited_effective_color\"}",same?"true":"false",target,same?"true":"false",after.available?"true":"false",after.value,after.customColorPresent?"true":"false",after.overridePresent?"true":"false");}

static void unifiedInspectCreationConfigurations(FILE*f,const char*op){unsigned pid=0;unsigned long long root=0;char kind[12]{};int used=0;if(!op||sscanf(op,"inspect_track_creation_configurations:expected_pid=%u:expected_root=%llx:kind=%11[a-z]%n",&pid,&root,kind,&used)!=3||op[used]||!pid||!root||(strcmp(kind,"group")&&strcmp(kind,"fx")&&strcmp(kind,"audio"))){controlError(f,"fresh_PID_root_Audio_Group_or_FX_configuration_catalog_required");return;}char canonical[180];snprintf(canonical,sizeof(canonical),"inspect_track_creation_configurations:expected_pid=%u:expected_root=%llx:kind=%s",pid,root,kind);if(strcmp(op,canonical)){controlError(f,"noncanonical_configuration_catalog");return;}UnifiedTrackFresh scope;scope.pid=pid;scope.root=(uintptr_t)root;if(!unifiedTrackScope(f,scope))return;auto image=(uintptr_t)GetModuleHandleW(nullptr);auto read=[](uintptr_t a,void*d,size_t n){return nativeWindowContextRead(a,d,n);};if(!unifiedTrackChannelConfigurationProfile(image,read)){controlError(f,"source_configuration_registry_profile_changed");return;}auto first=observeSpeakerCatalog(image,read),second=observeSpeakerCatalog(image,read);bool same=first.complete&&second.complete&&first.rows==second.rows&&scope.current();fprintf(f,"\"ok\":%s,\"read_only\":true,\"complete_registered_catalog\":%s,\"native_mutation_calls\":0,\"global_AddTrack_settings_changed\":false,\"kind\":",same?"true":"false",same?"true":"false");jsonString(f,kind);fprintf(f,",\"configuration_token\":\"%016llx\",\"choices\":[",(unsigned long long)unified_track_channel_config::token(second,pid,(uintptr_t)root));for(size_t i=0;i<second.rows.size();++i){auto&r=second.rows[i];if(i)fputc(',',f);fprintf(f,"{\"speaker_arrangement_id\":%d,\"registered_native_label\":",r.id);trackFactoryEmitWide(f,r.name.c_str());fprintf(f,",\"selectable\":%s,\"channel_count\":%zu,\"native_speaker_position_codes\":[",r.id>=0&&unified_track_channel_config::find(second,r.id)&&(strcmp(kind,"audio")||unified_track_channel_config::audioChoice(&r))?"true":"false",r.positions.size());for(size_t k=0;k<r.positions.size();++k)fprintf(f,"%s%d",k?",":"",r.positions[k]);fputs("]}",f);}fputs("],\"scope\":\"native_registered_speaker_ID_not_SDK_bitmask; Audio_private_model_or_Group_FX_shared_descriptor; no_global_preferences_or_output_menu_preparation\"}",f);}

namespace unified_track_channel_read {
namespace cfg=unified_track_channel_config;
static bool validKind(const char*k){
 return !strcmp(k,"auto")||!strcmp(k,"audio")||!strcmp(k,"group")||!strcmp(k,"fx");
}
struct Observation {
 std::string kind;
 const char*error=nullptr;
 uintptr_t primary=0,state=0,channel=0,identity=0,resolved=0;
 cfg::SpeakerRead speakerRead;
 bool speaker=false,output=false;
 int speakerID=-1,outputID=0;
 std::vector<int>positions;
 bool same(const Observation&o)const{
  return kind==o.kind&&((!error&&!o.error)||(error&&o.error&&!strcmp(error,o.error)))&&
   primary==o.primary&&state==o.state&&channel==o.channel&&identity==o.identity&&resolved==o.resolved&&
   speakerRead==o.speakerRead&&speaker==o.speaker&&output==o.output&&
   speakerID==o.speakerID&&outputID==o.outputID&&positions==o.positions;
 }
};
// Borrow the current directory for one read pass only. A new index is built for
// the closing pass. Match by canonical identity, never by name or channel order.
// Audio-only requests skip the Mixer entirely.
struct MixerIndex {
 bool built=false;
 std::unordered_map<uintptr_t,void*> channels;
 void*lookup(UnifiedTrackFresh&scope,uintptr_t identity){
  if(!identity)return nullptr;
  if(!built){
   built=true;
   const auto dir=scope.channelDirectory;
   const auto count=slot<int(*)(void*)>(dir,10)(dir);
   if(count<0||count>bridge_ceiling::kMixerChannels)return nullptr;
   channels.reserve((size_t)count);
   for(int i=0;i<count;++i){
    auto*node=slot<BridgeUnknown*(*)(void*,int)>(dir,11)(dir,i);
    cfg::Release canonical{pluginStandardIdentity(node)};
    if(!canonical.p)continue;
    auto inserted=channels.emplace((uintptr_t)canonical.p,(void*)node);
    if(!inserted.second)inserted.first->second=nullptr;
   }
  }
  auto it=channels.find(identity);
  return it==channels.end()?nullptr:it->second;
 }
};
static void capture(UnifiedTrackFresh&scope,MixerIndex&index,const char*requested,uintptr_t ref,
                    bool isTrack,bool&mixerAttempted,bool&mixerAvailable,Observation&r){
 if(!isTrack){r.error="fresh_unique_complete_formal_track_required";return;}
 auto*g=(BridgeUnknown*)ref;
 r.kind=UnifiedTrackFresh::observedKind(g);
 if(r.kind!="audio"&&r.kind!="group"&&r.kind!="fx"){r.error="audio_group_or_fx_track_required";return;}
 if(strcmp(requested,"auto")&&r.kind!=requested){r.error="track_kind_mismatch";return;}
 scope.kind=r.kind;
 cfg::Release primary{scope.colorPrimary(g)};
 if(!primary.p){r.error="formal_track_primary_role_unverified";return;}
 r.primary=(uintptr_t)primary.p;
 if(r.kind=="audio"){
  if(!cfg::audioState(r.primary,r.state,r.channel)){r.error="native_audio_track_state_unverified";return;}
  r.speaker=cfg::readAudioSpeaker(r.primary,r.speakerID,r.positions,r.speakerRead);
  return;
 }
 const int role=r.kind=="group"?4:5;
 uintptr_t desc=0;
 if(!cfg::descriptor(r.primary,r.state,desc,role)){r.error="formal_Group_FX_state_descriptor_unverified";return;}
 if(!mixerAttempted){mixerAttempted=true;mixerAvailable=scope.acquireMixer();}
 if(!mixerAvailable){r.error="formal_Group_FX_Mixer_directory_unavailable";return;}
 cfg::LocalSpeaker model(-1);
 r.speaker=cfg::readSpeakerModel(r.primary,r.state,role,model.data,r.speakerRead);
 if(r.speaker){
  cfg::SpeakerVector vector;
  if(!cfg::speakerVector((uintptr_t)model.data,vector)){
   r.speaker=false;r.speakerRead.error="native_bus_speaker_model_empty_or_invalid";
  }else{
   r.speakerID=cfg::function<int(*)(void*)>(0x22085e0)(model.data);
   r.positions=std::move(vector.positions);
  }
 }
 auto*channel=slot<BridgeUnknown*(*)(void*)>((void*)r.state,28)((void*)r.state);
 r.channel=(uintptr_t)channel;
 cfg::Release canonical{pluginStandardIdentity(channel)};
 r.identity=(uintptr_t)canonical.p;
 auto*resolved=index.lookup(scope,r.identity);
 r.resolved=(uintptr_t)resolved;
 if(resolved){
  auto memory=scope.routingMemory();
  const auto row=mixer_routing_provider::inspect(resolved,"outputBus",memory);
  r.output=row.role&&row.stable&&row.currentKnown;
  if(r.output)r.outputID=row.current;
 }
}
static void emit(FILE*f,uintptr_t ref,const Observation&r,const cfg::Speaker*layout){
 fprintf(f,"\"read_only\":true,\"track_ref\":\"%llx\",\"native_mutation_calls\":0,",(unsigned long long)ref);
 if(r.error){
  fputs("\"ok\":false,\"two_reads_stable\":false,\"speaker_available\":false,\"output_available\":false,\"error\":",f);
  jsonString(f,r.error);fputc('}',f);return;
 }
 fprintf(f,"\"kind\":\"%s\",\"ok\":true,\"two_reads_stable\":true,\"speaker_available\":%s,\"speaker_arrangement_id\":%d,\"native_speaker_position_codes\":[",
         r.kind.c_str(),r.speaker?"true":"false",r.speakerID);
 for(size_t k=0;k<r.positions.size();++k)fprintf(f,"%s%d",k?",":"",r.positions[k]);
 fputs("],\"speaker_reader_source\":",f);jsonString(f,r.speakerRead.source.c_str());
 fprintf(f,",\"original_track_speaker_getter_succeeded\":%s,\"native_bus_model_ref\":\"%llx\",\"speaker_reader_error\":",
         r.speakerRead.originalSucceeded?"true":"false",(unsigned long long)r.speakerRead.nativeModel);
 jsonString(f,r.speakerRead.error.empty()?nullptr:r.speakerRead.error.c_str());
 fprintf(f,",\"native_bus_speaker_model_empty\":%s,\"speaker_reader_error_detail\":",r.speakerRead.nativeModelEmpty?"true":"false");
 jsonString(f,r.speakerRead.detail.empty()?nullptr:r.speakerRead.detail.c_str());
 fputs(",\"channel_count\":",f);
 if(r.speaker&&!r.positions.empty())fprintf(f,"%zu",r.positions.size());else fputs("null",f);
 fputs(",\"registered_native_label\":",f);
 if(r.speaker&&layout&&layout->positions==r.positions)trackFactoryEmitWide(f,layout->name.c_str());else fputs("null",f);
 fprintf(f,",\"output_available\":%s,\"native_output_bus_id\":%d,\"scope\":",r.output?"true":"false",r.outputID);
 jsonString(f,r.kind=="audio"?"formal_Audio_track_native_speaker_getter_no_output_routing_query":"formal_Group_FX_native_speaker_getter_and_canonical_Mixer_outputBus_integer; no_SDK_mask_or_route_audio_claim");fputc('}',f);
}
static void read(FILE*f,unsigned pid,uintptr_t root,const std::vector<uintptr_t>&refs,const char*kind,bool batch){
 UnifiedTrackFresh scope;scope.pid=pid;scope.root=root;
 if(!unifiedTrackScope(f,scope))return;
 const auto base=(uintptr_t)GetModuleHandleW(nullptr);
 if(!unifiedTrackChannelConfigurationProfile(base,nativeWindowContextRead)){controlError(f,"native_configuration_reader_profile_changed");return;}
 cfg::Release project{currentProjectOwned()};
 if(!project.p||(uintptr_t)project.p!=root){controlError(f,"current_project_unavailable");return;}
 // Never share captures between requests. The project tree and speaker registry
 // bracket the whole page rather than being recaptured for every requested ref.
 const auto before=UnifiedTrackFresh::stable(project.p);
 if(!unified_track_observer::valid(before)){controlError(f,"fresh_unique_complete_formal_track_required");return;}
 bool catalogFault=false;
 const auto registry=observeSpeakerCatalog(base,nativeWindowContextRead,&catalogFault);
 if(catalogFault){controlError(f,"channel_catalog_read_window_fault");return;}
 std::unordered_set<uintptr_t>tracks;tracks.reserve(before.nodes.size());
 for(auto&n:before.nodes)if(n.track)tracks.insert(n.id);
 std::vector<Observation>rows(refs.size());
 bool mixerAttempted=false,mixerAvailable=false;
 for(int pass=0;pass<2;++pass){
  if(!scope.current()||(mixerAvailable&&!scope.mixerCurrent())){controlError(f,"channel_configuration_scope_changed_during_read");return;}
  MixerIndex index;
  for(size_t i=0;i<refs.size();++i){
   Observation next;
   auto&out=pass?next:rows[i];
   capture(scope,index,kind,refs[i],tracks.count(refs[i])!=0,mixerAttempted,mixerAvailable,out);
   if(pass&&!rows[i].same(next))rows[i].error="channel_configuration_changed_during_read";
  }
 }
 const auto finalRegistry=observeSpeakerCatalog(base,nativeWindowContextRead,&catalogFault);
 if(catalogFault){controlError(f,"channel_catalog_read_window_fault");return;}
 if(!scope.current()||(mixerAvailable&&!scope.mixerCurrent())||
    registry.complete!=finalRegistry.complete||registry.rows!=finalRegistry.rows||
    !unified_track_observer::same(before,UnifiedTrackFresh::stable(project.p))||!scope.current()){
  controlError(f,"channel_configuration_scope_changed_during_read");return;
 }
 std::unordered_map<int,const cfg::Speaker*>labels;
 if(registry.complete)for(auto&item:registry.rows)labels.emplace(item.id,&item);
 if(batch)fputs("\"ok\":true,\"read_only\":true,\"native_mutation_calls\":0,\"items\":[",f);
 for(size_t i=0;i<refs.size();++i){
  if(batch)fputs(i?",{":"{",f);
  auto label=labels.find(rows[i].speakerID);
  emit(f,refs[i],rows[i],label==labels.end()?nullptr:label->second);
 }
 if(batch)fputs("]}",f);
}
}
static void unifiedInspectTrackChannelSettings(FILE*f,const char*op){
 unsigned pid=0;unsigned long long root=0,ref=0;char kind[12]{};int used=0;
 if(!op||sscanf(op,"inspect_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:kind=%11[a-z]%n",&pid,&root,&ref,kind,&used)!=4||op[used]||!pid||!root||!ref||!unified_track_channel_read::validKind(kind)){
  controlError(f,"fresh_Audio_Group_FX_track_configuration_scope_required");return;
 }
 char canonical[220];
 snprintf(canonical,sizeof(canonical),"inspect_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:kind=%s",pid,root,ref,kind);
 if(strcmp(op,canonical)){controlError(f,"noncanonical_track_configuration_request");return;}
 unified_track_channel_read::read(f,pid,(uintptr_t)root,{(uintptr_t)ref},kind,false);
}
static void unifiedInspectTrackChannelSettingsBatch(FILE*f,const char*op){
 unsigned pid=0;unsigned long long root=0;int used=0;
 if(!op||strlen(op)>=bridge_ceiling::kWireBytes||
    sscanf(op,"inspect_project_track_channel_settings_batch:expected_pid=%u:expected_root=%llx:tracks=%n",&pid,&root,&used)!=2||
    !used||!pid||!root){controlError(f,"invalid_track_configuration_batch_request");return;}
 char header[160]{};
 snprintf(header,sizeof(header),"inspect_project_track_channel_settings_batch:expected_pid=%u:expected_root=%llx:tracks=",pid,root);
 const char*at=op+used;const char*end=strchr(at,':');
 if((size_t)used!=strlen(header)||strncmp(op,header,used)||!end||strncmp(end,":kind=",6)||
    !unified_track_channel_read::validKind(end+6)){controlError(f,"noncanonical_track_configuration_batch_request");return;}
 std::vector<uintptr_t>refs;
 for(;;){
  const char*stop=at;while(stop!=end&&*stop!=',')++stop;
  unsigned long long id=0;
  if(at==stop||*at=='0'||!pluginWireUInt(at,stop,16,~0ull,&id)||!id||refs.size()>=size_t(bridge_ceiling::kRequestItems)){
   controlError(f,"invalid_track_configuration_batch_ref");return;
  }
  refs.push_back((uintptr_t)id);
  if(stop==end)break;
  at=stop+1;
 }
 unified_track_channel_read::read(f,pid,(uintptr_t)root,refs,end+6,true);
}

// D74. An attached track may only be changed through the same named Mixer
// parameter interface and edit gesture used by other mixer writes. The private
// descriptor and internal Binding objects are never written here. Never press
// a toggle, undo, retry, or dismiss the host's channel configuration warning.
static void unifiedSetTrackChannelSettings(FILE*f,unsigned long long requestId,const char*op){
 namespace cfg=unified_track_channel_config;
 auto refuse=[&](const char*error){
  fputs("\"ok\":false,\"submitted\":false,\"mutation_submitted\":false,\"write_attempted\":false,\"submit_count\":0,\"confirmed\":false,\"setter_calls\":0,\"error\":",f);
  jsonString(f,error);fputc('}',f);
 };
 unsigned pid=0;unsigned long long root=0,ref=0;char expected[7]{},target[7]{},expectedKind[6]{};int used=0;
 if(!requestId||!op||strlen(op)>=220||
    sscanf(op,"set_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:expected=%6[a-z]:target=%6[a-z]:expected_kind=%5[a-z]%n",
           &pid,&root,&ref,expected,target,expectedKind,&used)!=6||!used||op[used]||!pid||!root||!ref||
    (strcmp(expectedKind,"audio")&&strcmp(expectedKind,"group")&&strcmp(expectedKind,"fx"))||
    !((!strcmp(expected,"mono")&&!strcmp(target,"stereo"))||(!strcmp(expected,"stereo")&&!strcmp(target,"mono")))){
  refuse("invalid_channel_configuration_transition");return;
 }
 char canonical[220]{};
 snprintf(canonical,sizeof(canonical),"set_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:expected=%s:target=%s:expected_kind=%s",
          pid,root,ref,expected,target,expectedKind);
 if(strcmp(op,canonical)){refuse("noncanonical_channel_configuration_transition");return;}
 UnifiedTrackFresh scope;scope.pid=pid;scope.root=(uintptr_t)root;
 const char*why=nullptr;
 if(!readNativeTransport(scope.before,&why)||!scope.current()){refuse("channel_configuration_project_or_transport_changed");return;}
 if(scope.before.recording){refuse("channel_configuration_unavailable_while_recording");return;}
 auto pending=[](){return collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any();};
 if(pending()){refuse("pending_receipt_requires_explicit_resolution");return;}
 auto base=(uintptr_t)GetModuleHandleW(nullptr);
 if(!unifiedTrackChannelConfigurationProfile(base,nativeWindowContextRead)){refuse("native_configuration_reader_profile_changed");return;}
 cfg::Release project{currentProjectOwned()},owner{pluginStandardIdentity(project.p)};
 if((uintptr_t)project.p!=root||!owner.p){refuse("channel_configuration_project_identity_changed");return;}
 const auto tree=UnifiedTrackFresh::stable(project.p);
 const auto*node=unified_track_observer::find(tree,(uintptr_t)ref);
 if(!tree.complete||!node||!node->track){refuse("fresh_unique_complete_formal_track_required");return;}
 auto*g=(BridgeUnknown*)(uintptr_t)ref;
 scope.kind=UnifiedTrackFresh::observedKind(g);
 if(scope.kind!="audio"&&scope.kind!="group"&&scope.kind!="fx"){refuse("audio_group_or_fx_track_required");return;}
 if(scope.kind!=expectedKind){refuse("track_kind_mismatch");return;}
 const bool audio=scope.kind=="audio";
 const int kind=audio?1:scope.kind=="group"?4:5;
 const int expectedID=!strcmp(expected,"mono")?0:1;
 cfg::Release primary{scope.colorPrimary(g)};
 if(!primary.p||!scope.acquireMixer()){refuse("channel_configuration_mixer_identity_unavailable");return;}
 const uintptr_t p=(uintptr_t)primary.p;
 auto channelOf=[&](uintptr_t&state,uintptr_t&channel){
  if(audio)return cfg::audioState(p,state,channel)&&channel;
  uintptr_t desc=0;
  if(!cfg::descriptor(p,state,desc,kind))return false;
  channel=(uintptr_t)slot<BridgeUnknown*(*)(void*)>((void*)state,28)((void*)state);
  return channel!=0;
 };
 uintptr_t state=0,channel=0;
 if(!channelOf(state,channel)){refuse("channel_configuration_track_channel_unavailable");return;}
 cfg::Release identity{pluginStandardIdentity((BridgeUnknown*)channel)};
 auto*resolved=identity.p?pluginResolveChannel(scope.channelDirectory,0,identity.p):nullptr;
 if(!resolved){refuse("channel_configuration_no_unique_mixer_channel");return;}
 auto roleMatches=[&](){
  const char*expectedRole=audio?"AudioChannel":scope.kind=="group"?"GroupChannel":"FxChannel";
  const char*name=slot<const char*(*)(void*)>(resolved,3)(resolved);
  char role[64]{};const size_t n=strlen(expectedRole)+1;
  return name&&n<=sizeof(role)&&nativeWindowContextRead((uintptr_t)name,role,n)&&! compat_pins::compare(role,expectedRole,n);
 };
 if(!roleMatches()){refuse("channel_configuration_mixer_role_mismatch");return;}
 auto current=[&](){
  NativeTransportState now{};
  if(!scope.current()||!pluginSameProject(owner.p)||pending()||!readNativeTransport(now,&why)||now.recording||
     !scope.mixerCurrent()||!unified_track_observer::same(tree,UnifiedTrackFresh::stable(project.p))||
     UnifiedTrackFresh::observedKind(g)!=scope.kind)return false;
  cfg::Release samePrimary{scope.colorPrimary(g)};
  uintptr_t nextState=0,nextChannel=0;
  if(samePrimary.p!=primary.p||!channelOf(nextState,nextChannel)||nextState!=state||nextChannel!=channel)return false;
  cfg::Release sameOwner{pluginStandardIdentity((BridgeUnknown*)nextChannel)};
  if(!sameOwner.p||sameOwner.p!=identity.p||pluginResolveChannel(scope.channelDirectory,0,identity.p)!=resolved)return false;
  cfg::Release mixerOwner{pluginStandardIdentity((BridgeUnknown*)resolved)};
  return mixerOwner.p==identity.p&&roleMatches();
 };
 // The channel layout comes from the native speaker getter, not button state,
 // presentation strings, routing width, or the number of channels in an event.
 auto expectedModel=[&](){
  cfg::Speaker observed;cfg::SpeakerRead diagnostic;
  if(audio){
   if(!cfg::readAudioSpeaker(p,observed.id,observed.positions,diagnostic))return false;
  }else{
   cfg::LocalSpeaker model(-1);cfg::SpeakerVector vector;
   if(!cfg::readSpeakerModel(p,state,kind,model.data,diagnostic)||!cfg::speakerVector((uintptr_t)model.data,vector))return false;
   observed.id=cfg::function<int(*)(void*)>(0x22085e0)(model.data);
   observed.positions=vector.positions;
  }
  return cfg::audioChoice(&observed)&&observed.id==expectedID;
 };
 if(!current()||!expectedModel()){refuse("channel_configuration_expected_or_identity_changed");return;}
 constexpr const char*keys[]={"monoChannelArrangementValue","stereoChannelArrangementValue"};
 struct Controls {
  cfg::Release parameterRef[2],id[2];
  bool qualified=false,missing=false;
 };
 auto readControls=[&](Controls&out){
  bool missing=false;
  for(int i=0;i<2;++i){
   auto*param=parameter(resolved,keys[i]);
   out.parameterRef[i].p=param;
   if(!param){missing=true;continue;}
   out.id[i].p=pluginStandardIdentity(param);
   if(!out.id[i].p)return;
   const float value=slot<float(*)(void*)>(param,28)(param);
   if(!_finite(value)||value!=(i==expectedID?1.0f:0.0f))return;
  }
  if(missing){out.missing=true;return;}
  out.qualified=out.id[0].p!=out.id[1].p;
 };
 Controls first;readControls(first);
 if(!current()||!expectedModel()){refuse("channel_configuration_expected_or_identity_changed");return;}
 if(first.missing){
  // A failed QI, conflicting button value or changed identity is not a missing
  // capability. Only a stable absence permits the caller's UI fallback.
  Controls again;readControls(again);
  if(!again.missing||first.id[0].p!=again.id[0].p||first.id[1].p!=again.id[1].p||
     !current()||!expectedModel()){refuse("channel_configuration_controls_or_context_changed");return;}
  refuse("channel_configuration_control_unavailable");return;
 }
 if(!first.qualified){refuse("channel_configuration_controls_or_context_changed");return;}
 // Use the regular Mixer journal. The journal records an attempted gesture,
 // never an assumption that Cubase accepted the change.
 wchar_t configJournalPath[1024]{};swprintf_s(configJournalPath,L"%lscontrol-journal.jsonl",bridgeDir);
 FILE*journal=nullptr;
 if(_wfopen_s(&journal,configJournalPath,L"ab")||!journal){refuse("channel_configuration_journal_unavailable");return;}
 fprintf(journal,"{\"request\":%llu,\"kind\":\"set_project_track_channel_settings\",\"phase\":\"before\",\"root\":\"%llx\",\"track_ref\":\"%llx\",\"expected\":\"%s\",\"target\":\"%s\"}\n",
         requestId,root,ref,expected,target);
 const bool durable=!ferror(journal)&&fflush(journal)==0&&_commit(_fileno(journal))==0;
 fclose(journal);
 if(!durable){refuse("channel_configuration_journal_unavailable");return;}
 if(!current()||!expectedModel()){refuse("channel_configuration_expected_or_identity_changed");return;}
 Controls finalControls;readControls(finalControls);
 if(!finalControls.qualified||finalControls.id[0].p!=first.id[0].p||finalControls.id[1].p!=first.id[1].p||
    !current()||!expectedModel()){
  refuse("channel_configuration_controls_or_context_changed");return;
 }
 const int chosen=1-expectedID;
 auto*button=finalControls.parameterRef[chosen].p;
 using Edit=void(*)(void*,bool);using Set=void(*)(void*,float,bool);
 slot<Edit>(button,15)(button,true);
 slot<Set>(button,29)(button,1.0f,true);
 slot<Edit>(button,15)(button,false);
 // Returning from SetValue means submitted, never confirmed. The host can
 // defer the change, show its own modal or decline it. Read back independently.
 fprintf(f,"\"ok\":true,\"submitted\":true,\"mutation_submitted\":true,\"confirmed\":false,\"status\":\"submitted\",\"setter_calls\":1,\"track_ref\":\"%llx\",\"kind\":\"%s\",\"expected\":\"%s\",\"target\":\"%s\",\"control\":\"%s\"}",
         ref,scope.kind.c_str(),expected,target,keys[chosen]);
}
