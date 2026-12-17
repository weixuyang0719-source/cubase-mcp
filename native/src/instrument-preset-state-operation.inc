#pragma once
#include "bridge-edit-ambient.hpp"
#include "instrument-preset-formal-bridge.inc"
#include "instrument-preset-container.hpp"
#include "instrument-preset-state-archive.hpp"
#include "plugin-interface-code-lease.hpp"
#include "instrument-preset-host-dirty.hpp"
#include <memory>
namespace instrument_preset_state_native {
using namespace instrument_preset_state;
struct Owned {
 Receipt core;bool dirtyRequired=false;unsigned dirtySequence=0;instrument_preset_dirty::Observation dirty,refresh;uint64_t composedLoadReceipt=0;StripReceiptOwnerLease project;
 BridgeUnknown*component=nullptr,*controller=nullptr;
 bridge_lifetime::InterfaceCodeLease componentCode,controllerCode;
 std::unique_ptr<DurableArchive>archive;
 ~Owned(){if(controller)controller->release();if(component)component->release();controller=component=nullptr;controllerCode.reset();componentCode.reset();project.reset();}
};
// Explicit bridge-stop cleanup, never CRT/DllMain interface or loader calls.
static std::unique_ptr<Owned>&owned(){static auto*p=new std::unique_ptr<Owned>;return *p;}
static void reject(FILE*f,const char*e){fputs("\"ok\":false,\"read_only\":true,\"mutation_submitted\":false,\"state_setter_called\":false,\"error\":",f);jsonString(f,e);fputc('}',f);}
static uint64_t nextSerial=1;
static bool pending(){return owned()!=nullptr;}
static uint64_t pendingSerial(){return owned()?owned()->core.number:0;}
static BridgeUnknown*ownerCanonical(){return owned()?owned()->project.get():nullptr;}
static void clear(){owned().reset();}
static std::string hash(const Bytes&b){auto h=stripBinaryIdentity(b);if(!h.valid)return {};char out[65]{};for(unsigned i=0;i<32;++i)sprintf_s(out+2*i,3,"%02x",h.digest[i]);return out;}
static std::string witness(const Frame&v){
 if(!v.state.complete)return {};
 const std::string comp=hash(v.state.comp),cont=v.state.cont.empty()?std::string("-"):hash(v.state.cont);
 if(!validHash(comp)||(cont!="-"&&!validHash(cont)))return {};
 const std::string pair=comp+":"+cont;
 return hash(Bytes(pair.begin(),pair.end()));
}
static bool decodePath(const std::string&text,std::wstring&out){out.clear();if(text=="-")return true;if(text.empty()||text.size()>4096||text.size()%4)return false;for(size_t i=0;i<text.size();i+=4){unsigned v=0;for(unsigned k=0;k<4;++k){char c=text[i+k];unsigned n=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:99;if(n>15)return false;v=v*16+n;}if(!v)return false;out.push_back((wchar_t)v);}return out.size()>3&&out[1]==L':'&&(out[2]==L'\\'||out[2]==L'/');}
static bool readPreset(const std::wstring&path,const std::string&expected,Preset&out,std::string&error){
 HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE){error="immutable_local_preset_open_failed";return false;}
 struct Close{HANDLE h;~Close(){CloseHandle(h);}}close{h};LARGE_INTEGER n{};
 if(!GetFileSizeEx(h,&n)||n.QuadPart<48||n.QuadPart>64*1024*1024){error="bounded_preset_file_required";return false;}
 Bytes bytes((size_t)n.QuadPart);DWORD done=0;if(!ReadFile(h,bytes.data(),(DWORD)bytes.size(),&done,nullptr)||done!=bytes.size()){error="complete_preset_read_required";return false;}
 auto actual=hash(bytes);if(expected.size()!=64||actual!=expected){error="exact_original_preset_file_SHA256_required";return false;}
 if(!parseContainer(bytes,out,error))return false;out.fileSha256=actual;return true;
}
// allowRunningTransport (deploy 18) is honoured only together with interfaceLookupOnly: a read-only interface
// lookup for SDK metadata/value pages may observe a playing project (never a recording one); the transport is
// then no longer required to stand still between the guard's checks. Every other caller is unchanged.
template<class Action>static void withSession(FILE*f,const char*text,Action&&action,std::string*failure=nullptr,bool interfaceLookupOnly=false,bool allowRunningTransport=false,const project_track_tree::TrackRoute* joined=nullptr){
 const auto sessionBegin=SynthWindowTiming::Clock::now();
 const bool runningOkay=interfaceLookupOnly&&allowRunningTransport;
 using namespace instrument_state_return_operation;Request req;if(!parse(text,req)||req.pid!=GetCurrentProcessId()){if(failure)*failure="canonical_current_PID_root_Instrument_track_required";if(f)reject(f,"canonical_current_PID_root_Instrument_track_required");return;}
 auto refuse=[&](const char*e){if(failure)*failure=e;if(!f)return;fputs("\"ok\":false,\"read_only\":true,\"Interpret_called\":false,\"state_setter_called\":false,\"mutation_submitted\":false,\"error\":",f);jsonString(f,e);fputc('}',f);};
 HWND ui=hostMenuOwner();if(!ui||GetWindowThreadProcessId(ui,nullptr)!=GetCurrentThreadId()){refuse("existing_host_UI_thread_required_for_official_state_reads");return;}
 BridgeUnknown*p=currentProjectOwned(),*mixer=nullptr;struct Cleanup {BridgeUnknown*&p;BridgeUnknown*&m;~Cleanup(){if(m)m->release();if(p)p->release();}}cleanup{p,mixer};
 if(!p||(uintptr_t)p!=req.root){refuse("expected_active_project_root_mismatch");return;}
 NativeProjectActivationRuntime runtime;auto active=runtime.snapshot();if(!active.available||active.activeRoot!=req.root||active.busy||active.blocked||!brokerMatches(runtime,req.root)){refuse("stable_active_registry_and_broker_required");return;}
 const char*error=nullptr;void*history=checkedProjectHistory(p,&error);using Entry=void*(*)(void*);using Busy=bool(*)(void*);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Busy>(history,14)(history))){refuse("clean_supported_native_history_required");return;}auto undo=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);
 NativeTransportState transport;if(!readNativeTransport(transport,&error)){refuse("transport_unreadable_for_Instrument_state_diagnostic");return;}
 project_track_tree::TrackRoute localRoute;
 const auto& route=joined?*joined:localRoute;
 uintptr_t primary=0;
 // The parameter reader already joined this channel to one and only one track.
 // Validate that binding from the live root before using a numeric identity.
 if((joined ? (!interfaceLookupOnly||!route.current(p))
            : !localRoute.bind(project_track_tree::captureOwners(p),req.track))
     ||!route.instrument(req.track,primary)){refuse("fresh_unique_formal_Project_InstrumentTrack_required");return;}
 using Lookup=Result(*)(void*,const unsigned char*,void**);if(!liveBroker||slot<Lookup>(liveBroker,3)(liveBroker,mixerID,(void**)&mixer)!=OK||!mixer){refuse("existing_formal_Mixer_service_required");return;}
 using Find=void*(*)(void*,const char*,int32_t);using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);void*root=slot<Find>(mixer,6)(mixer,"VST Mixer",0),*channels=nullptr;int rootCount=root?slot<Count>(root,10)(root):-1;unsigned groups=0;if(rootCount<0||rootCount>512){refuse("bounded_existing_Mixer_root_required");return;}for(int k=0;k<rootCount;++k){void*node=slot<Child>(root,11)(root,k);const char*name=node?slot<Name>(node,3)(node):nullptr;if(name&&!strcmp(name,"Channels")){channels=node;++groups;}}
 std::vector<uintptr_t>mixerIDs;if(groups!=1||!instrument_audio_return::mixerDirectory(channels,mixerIDs)){refuse("complete_unique_Mixer_Channels_directory_required");return;}
 auto image=(uintptr_t)GetModuleHandleW(nullptr);auto read=[](uintptr_t a,void*d,size_t n){return nativeWindowContextRead(a,d,n);};vst_instrument_routing::Instrument target;std::string why;if(![&]{ NativeRegionCacheScope regions; return vst_instrument_routing::receiver(read,image,req.track,primary,target,why); }()||target.empty){refuse(why.empty()?"loaded_source_proven_Instrument_required":why.c_str());return;}
 CanonicalProjectIdentity projectIdentity(p);if(!projectIdentity.value){refuse("current_standard_project_identity_required");return;}
 BridgeUnknown*channelIdentity=pluginStandardIdentity((BridgeUnknown*)target.channel);struct ChannelRelease{BridgeUnknown*p;~ChannelRelease(){if(p)p->release();}}channelRelease{channelIdentity};NativePluginUID loadedCID{};void*resolved=channelIdentity?pluginResolveChannel(channels,0,channelIdentity):nullptr;
 if(!resolvedChannelCanonicalMatches(resolved,channelIdentity)||!readTargetCID((uintptr_t)resolved,loadedCID)){refuse("fresh_formal_same_Instrument_selection_CID_required");return;}
 auto readPending=[&](uint64_t&load){load=0;auto q=collectNativeActivationPending();if(q.overflow)return false;unsigned presets=0,loads=0;
  for(unsigned k=0;k<q.count;++k){
   if(!strcmp(q.names[k],"Instrument_preset_state_owned_or_unknown")){if(!pending()||q.receiptIds[k]!=pendingSerial()||++presets!=1)return false;}
   else if(!strcmp(q.names[k],"instrument_load_retained_receipt")){if(++loads!=1)return false;bool exact=false;for(auto&r:instrumentLoadReceipts)if(r.live&&r.number==q.receiptIds[k]&&r.epoch==controlEpoch&&r.project==projectIdentity.value&&r.channel==channelIdentity&&pluginUIDEqual(r.cid,loadedCID)){exact=true;load=r.number;}if(!exact)return false;}
   else return false;
  }
  return (pending()?presets==1:presets==0)&&(!pending()||load==owned()->composedLoadReceipt);
 };
 // Interface acquisition is read-only and grants no mutation authority. Its callers
 // apply their existing ensure pending0 or exact APX ownership policy separately.
 uint64_t initialLoadReceipt=0;if(!interfaceLookupOnly&&!readPending(initialLoadReceipt)){refuse("only_exact_same_target_original_Instrument_load_and_preset_receipts_allowed");return;}
 FormalSessionOps ops;auto& meter=ops.meter;meter.start=sessionBegin;
 auto pendingCurrent=[&](){uint64_t load=0;if(!interfaceLookupOnly&&(!readPending(load)||load!=initialLoadReceipt))return false;
  NativePluginUID cid{};vst_instrument_routing::Instrument live;std::string changed;void*resolvedNow=pluginResolveChannel(channels,0,channelIdentity);
  if(!resolvedChannelCanonicalMatches(resolvedNow,channelIdentity))return false;
  if(!meter.timed(meter.selectionUs,[&]{return readTargetCID((uintptr_t)resolvedNow,cid);})||!pluginUIDEqual(cid,loadedCID))return false;
  return meter.timed(meter.receiverUs,[&]{
   // Only bounded nativeWindowContextRead calls occur here. Scope ends
   // before the next registry check. Do not hold any selection or value.
   NativeRegionCacheScope regions;
   return vst_instrument_routing::receiver(read,image,req.track,primary,live,changed)&&live==target;
  });
 };
 auto current=[&](){
  ++meter.checks;
  return meter.timed(meter.ownerUs,[&](){
   auto q=currentProjectOwned();bool okay=q==p;if(q)q->release();
   NativeTransportState t;const char*e=nullptr;std::vector<uintptr_t>ids;
   return okay
    &&meter.timed(meter.routeUs,[&]{return route.current(p);})
    &&meter.timed(meter.deviceUs,pendingCurrent)
    &&meter.timed(meter.registryUs,[&]{return nativeActivationSameRegistry(active,runtime.snapshot())&&brokerMatches(runtime,req.root);})
    &&meter.timed(meter.historyUs,[&]{return checkedProjectHistory(p,&e)==history&&!bridge_edit::historyBusy(slot<Busy>(history,14)(history))&&bridge_edit::top<Entry>(history)==undo&&bridge_edit::redo<Entry>(history)==redo;})
    &&meter.timed(meter.mixerUs,[&]{return slot<Find>(mixer,6)(mixer,"VST Mixer",0)==root&&instrument_audio_return::mixerDirectory(channels,ids)&&ids==mixerIDs;})
    &&meter.timed(meter.transportUs,[&]{return readNativeTransport(t,&e)&&(runningOkay||transportHeld(t,transport));});
  });
 };
 if(!current()){refuse("before_read_owner_tree_Mixer_history_transport_changed");return;}

 std::string processorFuid;if(!formalProcessorFuid(loadedCID,processorFuid)){refuse("formal_processor_FUID_mapping_required");return;}
 ops.identity={req.pid,req.root,req.track,target.channel,target.device,0,0,processorFuid,true};ops.guard=current;
 ops.read=[&](instrument_state_reader::Snapshot&out){
  const auto skip=meter.ownerUs;auto at=SynthWindowTiming::Clock::now();
  { instrument_state_reader::NativeOps reads(current);out=instrument_state_reader::capture(read,reads,image,target); }
  ++meter.reads;meter.readUs+=meter.elapsed(at)-(meter.ownerUs-skip);return out.complete;
 };
 meter.initUs=meter.elapsed(sessionBegin)-meter.ownerUs;
 action(ops,target,projectIdentity.value,current,read,image,initialLoadReceipt);
}

static void refreshFields(FILE*f,const instrument_preset_dirty::Observation&v){
 fprintf(f,",\"parameter_cache_refresh\":{\"called\":%s,\"accepted\":%s,\"unknown\":%s,\"result\":%d,\"flags\":%d,\"error\":",v.called?"true":"false",v.accepted?"true":"false",v.unknown?"true":"false",v.result,instrument_preset_dirty::presetChangeFlags);
 jsonString(f,v.error.empty()?nullptr:v.error.c_str());fputc('}',f);
}
static bool dirtyJournal(Owned&r,const char*stage){
 if(!r.archive)return false;
 auto path=r.archive->directory+L"/notification-"+std::to_wstring(r.core.number)+L"-"+std::to_wstring(r.dirtySequence++)+L".json";
 FILE*f=nullptr;if(_wfopen_s(&f,path.c_str(),L"wbx")||!f)return false;
 fprintf(f,"{\"receipt_id\":%llu,\"phase\":%u,\"stage\":",(unsigned long long)r.core.number,(unsigned)r.core.phase);jsonString(f,stage);
 fprintf(f,",\"required\":%s,\"called\":%s,\"accepted\":%s,\"unknown\":%s,\"result\":%d,\"error\":",r.dirtyRequired?"true":"false",r.dirty.called?"true":"false",r.dirty.accepted?"true":"false",r.dirty.unknown?"true":"false",r.dirty.result);jsonString(f,r.dirty.error.empty()?nullptr:r.dirty.error.c_str());refreshFields(f,r.refresh);fputc('}',f);
 bool good=!ferror(f)&&fflush(f)==0&&_commit(_fileno(f))==0;bool closed=fclose(f)==0;return good&&closed;
}
static void emit(FILE*f,const Outcome&z,const char*action,uint64_t settled=0){
 auto*p=owned().get();fprintf(f,"\"ok\":%s,\"read_only\":%s,\"mutation_submitted\":%s,\"state_setter_called\":%s,\"result_unknown\":%s,\"action\":",z.ok?"true":"false",z.submitted?"false":"true",z.submitted?"true":"false",z.submitted?"true":"false",z.resultUnknown?"true":"false");jsonString(f,action);
 fprintf(f,",\"receipt_id\":%llu,\"receipt_pending\":%s,\"phase\":%u,\"component_setState_calls\":%u,\"controller_setComponentState_calls\":%u,\"controller_setState_calls\":%u,\"component_result\":%d,\"controller_component_result\":%d,\"controller_result\":%d,\"full_original_state_bytes_restored\":%s",(unsigned long long)(p&&!settled?p->core.number:0),p&&!settled?"true":"false",p?(unsigned)p->core.phase:0,z.componentCalls,z.controllerComponentCalls,z.controllerCalls,z.componentOutcome,z.controllerComponentOutcome,z.controllerOutcome,z.originalRestored&&z.byteVerified?"true":"false");
 fprintf(f,",\"composed_Instrument_load_receipt_id\":%llu,\"original_load_receipt_consumed\":false",(unsigned long long)(p?p->composedLoadReceipt:0));
 fprintf(f,",\"receipt_created\":%s,\"receipt_settled\":%s,\"settled_receipt_id\":%llu,\"expected_state_known\":%s,\"archive_transition_count\":%zu,\"original_component_bytes\":%zu,\"original_controller_bytes\":%zu",z.ok&&!strcmp(action,"capture")?"true":"false",settled?"true":"false",(unsigned long long)settled,p&&p->core.expectedKnown?"true":"false",p&&p->archive?p->archive->paths.size():0,p?p->core.original.state.comp.size():0,p?p->core.original.state.cont.size():0);
 fputs(",\"processor_FUID_ASCII\":",f);jsonString(f,p?p->core.original.identity.processorFuid.c_str():nullptr);
 fputs(",\"original_component_sha256\":",f);jsonString(f,p?hash(p->core.original.state.comp).c_str():nullptr);fputs(",\"original_controller_sha256\":",f);jsonString(f,p?hash(p->core.original.state.cont).c_str():nullptr);
 fputs(",\"last_owned_component_sha256\":",f);jsonString(f,p&&p->core.expectedKnown?hash(p->core.expected.state.comp).c_str():nullptr);fputs(",\"last_owned_controller_sha256\":",f);jsonString(f,p&&p->core.expectedKnown?hash(p->core.expected.state.cont).c_str():nullptr);
 fputs(",\"host_dirty_notification_scope\":\"last_owned_state_transition\",\"inspect_does_not_replay_notification\":true",f);
 fprintf(f,",\"dirty_notification_required\":%s,\"host_dirty_notification_called\":%s,\"host_dirty_notification_accepted\":%s,\"host_dirty_notification_unknown\":%s,\"host_dirty_notification_result\":%d",p&&p->dirtyRequired?"true":"false",p&&p->dirty.called?"true":"false",p&&p->dirty.accepted?"true":"false",p&&p->dirty.unknown?"true":"false",p?p->dirty.result:-1);
 if(p)refreshFields(f,p->refresh);
 if(p){const auto&n=p->core.captureNoise;fprintf(f,",\"controller_state\":\"%s\",\"state_unstable\":%s,\"capture_read_noise\":{\"differing_bytes\":%zu,\"length_stable\":%s,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu]}",p->core.componentOnly?"absent":"present",p->core.unstable?"true":"false",n.differingBytes,n.lengthStable()?"true":"false",n.compA,n.compB,n.contA,n.contB);}
 fprintf(f,",\"restore_byte_verified\":%s,\"preset_controller_chunk_ignored\":%s,\"controller_setComponentState_not_supported\":%s,\"released_untouched\":%s,\"rebaselined\":%s",z.originalRestored&&z.byteVerified?"true":"false",z.controllerChunkIgnored?"true":"false",z.controllerComponentNotSupported?"true":"false",z.releasedUntouched?"true":"false",z.rebaselined?"true":"false");
 // Deploy 30: restore verdict (null when this action did not restore).
 {const bool restoreAction=!strcmp(action,"restore");const char*verdict=!restoreAction||!z.submitted?nullptr:z.originalRestored&&z.byteVerified?"byte_identical":z.reencoded?"restored_reencoded_same_length":z.originalRestored?"restored_identity_only_unstable_state":z.ok?"restored":"not_restored";
  fputs(",\"restore_verdict\":",f);jsonString(f,verdict);
  if(restoreAction&&z.restoreDiff.measured)fprintf(f,",\"restore_difference\":{\"differing_bytes\":%zu,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu],\"lengths_equal\":%s}",z.restoreDiff.differingBytes,z.restoreDiff.compA,z.restoreDiff.compB,z.restoreDiff.contA,z.restoreDiff.contB,z.restoreDiff.lengthStable()?"true":"false");
  if(z.reencoded)fputs(",\"restore_reencoded_note\":\"all restore setters returned kResultOk with the captured original bytes; the plug-in now serializes the same-length state differently (re-encoding). Byte equality is NOT claimed: compare parameters (inspect_plugin_parameter_values) or the program name to accept\"",f);}
 fputs(",\"acceptance_basis\":\"SDK_call_results_and_stable_complete_state_readback_not_preset_byte_or_sound_equivalence\",\"host_project_dirty_observed\":false,\"project_save_or_persistence_verified\":false,\"native_Undo_called\":false,\"automatic_retry\":false,\"plugin_load_or_remove_called\":false,\"DSP_verified\":false,\"error\":",f);jsonString(f,z.error.empty()?nullptr:z.error.c_str());fputc('}',f);
}
static void operation(FILE*f,const char*text){
 // Closed field order. Paths are UTF16 code-unit hex; no shell, URI or mailbox spaces.
 char action[16]{},root[17]{},track[17]{},path[4097]{},sha[65]{},archive[4097]{};unsigned pid=0,keep=0;unsigned long long receipt=0;int used=0;
 if(!text||sscanf(text,"action=%15[^:]:expected_pid=%u:expected_root=%16[^:]:track_ref=%16[^:]:receipt=%llu:path_hex=%4096[^:]:file_sha256=%64[^:]:archive_hex=%4096[^:]:keep=%u%n",action,&pid,root,track,&receipt,path,sha,archive,&keep,&used)!=9||text[used]||keep>1){reject(f,"closed_Instrument_state_action_required");return;}
 std::string act=action;if(act!="capture"&&act!="apply"&&act!="apply_dirty"&&act!="probe_dirty"&&act!="inspect"&&act!="restore"&&act!="settle"&&act!="rebaseline"&&act!="settle_seen"){reject(f,"unknown_Instrument_state_action");return;}
 if((act=="probe_dirty"&&receipt)||(act=="capture"&&(pending()||receipt))||(act!="capture"&&act!="probe_dirty"&&(!pending()||receipt!=pendingSerial()))){reject(f,"exact_original_pending_Instrument_state_receipt_required");return;}
 std::wstring presetPath,archivePath;if(!decodePath(path,presetPath)||!decodePath(archive,archivePath)){reject(f,"canonical_absolute_path_hex_required");return;}
 if((act=="capture"&&(archivePath.empty()||!presetPath.empty()))||((act=="apply"||act=="apply_dirty")&&(presetPath.empty()||!archivePath.empty()))||((act=="restore"||act=="inspect"||act=="settle"||act=="probe_dirty"||act=="rebaseline"||act=="settle_seen")&&(!presetPath.empty()||!archivePath.empty()))){reject(f,"mode_specific_Instrument_state_paths_required");return;}
 // Deploy 29: an untouched capture (no setter ever called) is released with keep=1 without any plug-in call or
 // project session, so a plug-in that changed itself (or a removed instance) can never pin the receipt.
 if(act=="settle"&&keep==1){auto&r=*owned();const auto&c=r.core;if(c.phase==Receipt::Captured&&!c.everSetter&&!c.applyAttempts&&!c.restoreAttempts){
  Outcome z=instrument_preset_state::releaseUntouched(r.core,*r.archive);if(z.ok){emit(f,z,action,receipt);owned().reset();return;}emit(f,z,action);return;}}
 char scope[180]{};sprintf_s(scope,"expected_pid=%u:expected_root=%s:track_ref=%s",pid,root,track);
 withSession(f,scope,[&](FormalSessionOps&ops,const vst_instrument_routing::Instrument&target,BridgeUnknown*project,auto&current,auto&read,uintptr_t image,uint64_t originalLoadReceipt){
  Outcome z;
  if(act=="probe_dirty"){
   instrument_preset_dirty::Lease lease;auto d=instrument_preset_dirty::acquire((BridgeUnknown*)target.device,current,lease);
   fprintf(f,"\"ok\":%s,\"read_only\":true,\"mutation_submitted\":false,\"state_setter_called\":false,\"host_dirty_notification_called\":false,\"qualified_host_handler2\":%s,\"canonical_host_owner_matched\":%s,\"setDirty_false_permitted\":false,\"project_save_or_persistence_verified\":false,\"error\":",d.qualified?"true":"false",d.qualified?"true":"false",d.qualified?"true":"false");jsonString(f,d.error.empty()?nullptr:d.error.c_str());fputc('}',f);return;
  }
  if(act=="capture"){
   auto next=std::make_unique<Owned>();next->composedLoadReceipt=originalLoadReceipt;if(!next->project.acquire(project)){reject(f,"owned_canonical_project_lease_required");return;}
   instrument_state_reader::NativeOps acquire(current);auto roles=instrument_state_reader::borrowed(read,image,target);uintptr_t c=0,e=0;
   if(!roles.complete||!acquire.acquireOfficial(roles,c,e)||!next->componentCode.acquire((void*)c)||!next->controllerCode.acquire((void*)e)){reject(f,"official_Instrument_interfaces_and_code_leases_required");return;}
   next->component=acquire.component;next->controller=acquire.controller;acquire.component=acquire.controller=nullptr;
   ops.component=next->component;ops.controller=next->controller;next->archive=std::make_unique<DurableArchive>(archivePath);
   // Deploy 28: an unstable instance (two reads differ) and a component-only one (no controller state) are captured
   // too and say so; their later steps are matched by identity / restored without a controller chunk.
   z=instrument_preset_state::capture(ops,next->core,nextSerial++,*next->archive,true);if(z.ok){next->core.componentOnly=ops.componentOnlyMode==1;owned()=std::move(next);}ops.meter.emitTiming(f);emit(f,z,action);return;
  }
  auto&r=*owned();ops.component=r.component;ops.controller=r.controller;ops.componentOnlyMode=r.core.componentOnly?1:0;
  if(!(ops.identity.processorFuid==r.core.original.identity.processorFuid)||ops.identity.project!=r.core.original.identity.project||ops.identity.track!=r.core.original.identity.track||ops.identity.device!=r.core.original.identity.device){reject(f,"original_same_project_Instrument_instance_required");return;}
  if(act=="apply"&&r.core.phase==Receipt::Captured&&!r.core.everSetter){r.dirtyRequired=false;r.dirty={};r.refresh={};}
  bool notifyRequired=act=="apply_dirty"||(act=="restore"&&r.dirtyRequired);
  instrument_preset_dirty::Lease dirtyLease;
  if(notifyRequired){
   auto d=instrument_preset_dirty::acquire((BridgeUnknown*)target.device,current,dirtyLease);
   if(!d.qualified){z.error=d.error;ops.meter.emitTiming(f);emit(f,z,action);return;}
   r.dirtyRequired=true;r.dirty=d;r.refresh={};
   if(!dirtyJournal(r,"qualified_before_state_setters")){z.error="durable_dirty_policy_journal_required_no_state_submit";ops.meter.emitTiming(f);emit(f,z,action);return;}
  }
  if(act=="apply"||act=="apply_dirty"){Preset preset;std::string error;if(!readPreset(presetPath,sha,preset,error)){z.error=error;ops.meter.emitTiming(f);emit(f,z,action);return;}z=instrument_preset_state::apply(ops,r.core,preset,*r.archive);
   fputs("\"preset_component_serialized_bytes_match\":",f);if(r.core.expectedKnown&&z.submitted)fputs(r.core.expected.state.comp==preset.comp?"true":"false",f);else fputs("null",f);
   fputs(",\"preset_controller_serialized_bytes_match\":",f);if(preset.hasCont&&!r.core.componentOnly&&r.core.expectedKnown&&z.submitted)fputs(r.core.expected.state.cont==preset.cont?"true":"false",f);else fputs("null",f);fputc(',',f);
  }
  else if(act=="restore")z=instrument_preset_state::restore(ops,r.core,*r.archive);
  else if(act=="rebaseline")z=instrument_preset_state::rebaseline(ops,r.core,*r.archive,true);
  else if(act=="settle_seen"){
   if(keep!=1||!validHash(sha)){reject(f,"explicit_keep_and_observed_pair_token_required");return;}
   z=instrument_preset_state::releaseObserved(ops,r.core,sha,*r.archive,witness);
   if(z.ok){
    fputs("\"released_observed_state\":true,\"preset_matches_observation\":false,",f);
    ops.meter.emitTiming(f);emit(f,z,action,receipt);owned().reset();return;
   }
  }
  else if(act=="settle"){z=instrument_preset_state::settle(ops,r.core,keep!=0,*r.archive);if(z.ok){ops.meter.emitTiming(f);emit(f,z,action,receipt);owned().reset();return;}}
  else{Frame now;ReadDiff noise;z.ok=observeFrame(ops,r.core,now,&noise);if(!z.ok)z.error="current_state_incomplete_inspect_no_mutation";
   if(z.ok&&!r.core.unstable&&r.core.phase==Receipt::Applied&&r.core.expectedKnown&&r.core.everSetter&&
      r.core.applyAttempts==1&&!r.core.restoreAttempts&&now.identity==r.core.original.identity&&!same(now,r.core.expected)){
    const std::string seen=witness(now);
    if(validHash(seen)){fputs("\"observed_pair_sha256\":",f);jsonString(f,seen.c_str());fputc(',',f);}
   }
   const bool clockMatch=z.ok&&r.core.expectedKnown&&!r.core.unstable&&phaseClockMatch(now,r.core.expected);
   const bool matchesNow=clockMatch||(z.ok&&r.core.expectedKnown&&matches(r.core,now,r.core.expected));
   fprintf(f,"\"current_state_matches_owned_expected\":%s,\"match_basis\":\"%s\",\"fresh_read_pair_differing_bytes\":%zu,\"fresh_component_bytes\":%zu,\"fresh_component_sha256\":",matchesNow?"true":"false",r.core.unstable?"identity_only_state_unstable":clockMatch?"phase_plant_zip_clock_only":"exact_bytes",noise.differingBytes,z.ok?now.state.comp.size():0);jsonString(f,z.ok?hash(now.state.comp).c_str():nullptr);fputs(",\"fresh_controller_sha256\":",f);jsonString(f,z.ok?hash(now.state.cont).c_str():nullptr);fputc(',',f);
  }
  if(notifyRequired&&z.submitted&&r.core.expectedKnown){
   if(!dirtyJournal(r,"before_setDirty_true")){z.ok=false;z.error="dirty_intent_journal_failed_state_owned_no_state_retry";}
   else{
    r.dirty=ops.meter.timed(ops.meter.dirtyUs,[&]{return instrument_preset_dirty::notify(dirtyLease,current);});
    // An SDK program change has no individual knob gestures. Cubase may
    // still hold the previous parameter values after setComponentState.
    // Record the independent notification without reloading the program.
    if(z.ok && r.dirty.accepted && !r.dirty.unknown)
        r.refresh=ops.meter.timed(ops.meter.refreshUs,[&]{return instrument_preset_dirty::invalidateValues(dirtyLease,current);});
    Frame after;const auto pair=readPair(ops,after);
    const bool stable=(pair==Pair::Stable||(pair==Pair::Unstable&&r.core.unstable))&&matches(r.core,after,r.core.expected);
    if(!stable&&deferPostNotify(r.core,z,pair,after,act=="apply_dirty"&&r.dirty.accepted&&!r.dirty.unknown&&r.refresh.accepted&&!r.refresh.unknown)){
      // No adoption, no settle and no byte-equality claim. A late change
      // is compared by independent inspect then settle or settle_seen.
      fputs("\"post_notify_reinspect_required\":true,\"post_notify_pair_stable\":",f);
      fputs(pair==Pair::Stable?"true,":"false,",f);
      fputs("\"post_notify_component_sha256\":",f);jsonString(f,hash(after.state.comp).c_str());fputc(',',f);
      fputs("\"post_notify_controller_sha256\":",f);jsonString(f,hash(after.state.cont).c_str());fputc(',',f);
    }else if(!stable){r.core.phase=Receipt::Unknown;r.core.expectedKnown=false;z.resultUnknown=true;z.ok=false;z.error="state_changed_after_dirty_notification_no_retry";}
    if(!r.dirty.accepted){z.ok=false;if(z.error.empty())z.error=r.dirty.error;}
    if(r.dirty.unknown)z.resultUnknown=true;
    if(r.refresh.unknown){z.ok=false;z.resultUnknown=true;if(z.error.empty())z.error=r.refresh.error;}
    if(!dirtyJournal(r,"after_setDirty_true")||!(*r.archive)(r.core)){z.ok=false;z.resultUnknown=true;r.core.phase=Receipt::Unknown;r.core.expectedKnown=false;z.error="dirty_result_journal_failed_no_replay";}
   }
  }
  ops.meter.emitTiming(f);emit(f,z,action);
 });
}
}
