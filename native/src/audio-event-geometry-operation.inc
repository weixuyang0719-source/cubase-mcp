#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
#include "bridge-edit-ambient.hpp"
#include "audio-event-geometry-frame.inc"
#include "audio-geometry-owned-retain.hpp"
#include "p0_audio_event_properties_core.hpp"
namespace audio_event_geometry {
using Entry=void*(*)(void*);using Flag=bool(*)(void*);
static unsigned long long serial=0,receiptRequest=0;
static void clear(){receipt=Receipt{};receiptRequest=0;}
static void cleanup(const char*reason){if((reason&&!strcmp(reason,"bridge_stop"))||(receipt.kind==ReceiptKind::Geometry&&!receipt.unowned))clear();}
static void changed(uintptr_t fresh){if(receipt.kind==ReceiptKind::Geometry&&!receipt.unowned&&receipt.root&&receipt.root!=fresh)clear();}
struct Request{audio_context_probe::Request scope;uintptr_t event=0;Action action=Action::Move;double position=0;std::string token;bool outward=false;};
static bool parse(const char*arg,Request&r,bool write){char path[520]{},kind[16]{},token[65]{};unsigned long long root=0,event=0;int n=0;   // build 45: event_path was 39 characters
 if(!arg||sscanf_s(arg,"expected_pid=%u:expected_root=%llx:event_path=%519[0-9.]:event_id=%llx%n",&r.scope.pid,&root,path,(unsigned)sizeof(path),&event,&n)!=4||!n||!event)return false;
 std::string base="expected_pid="+std::to_string(r.scope.pid)+":expected_root=";char buf[40];snprintf(buf,sizeof(buf),"%llx:event_path=",root);base+=buf;base+=path;
 audio_context_probe::Request q;if(!audio_context_probe::parse(base.c_str(),q))return false;r.scope=q;r.event=(uintptr_t)event;
 std::string canonical=base;{char id[32];snprintf(id,sizeof(id),":event_id=%llx",event);canonical+=id;}if(strncmp(arg,canonical.c_str(),n)||canonical.size()!=(size_t)n)return false;
 if(!write)return !arg[n];int used=0;if(sscanf(arg+n,":action=%15[^:]:position=%lf:token=%64[0-9a-f]%n",kind,&r.position,token,&used)!=3||arg[n+used]||!std::isfinite(r.position)||r.position<0||r.position>1000000||strlen(token)!=64)return false;
 // Deploy 25: extend_left / extend_right = outward Normal Sizing (reveal more of the clip), same Trim commands.
 if(!strcmp(kind,"move"))r.action=Action::Move;else if(!strcmp(kind,"trim_left"))r.action=Action::TrimLeft;else if(!strcmp(kind,"trim_right"))r.action=Action::TrimRight;
 else if(!strcmp(kind,"extend_left")){r.action=Action::TrimLeft;r.outward=true;}else if(!strcmp(kind,"extend_right")){r.action=Action::TrimRight;r.outward=true;}else if(!strcmp(kind,"to_front"))r.action=Action::ToFront;else if(!strcmp(kind,"to_back"))r.action=Action::ToBack;else return false;r.token=token;return true;
}
static std::string token(const Audio&a){std::string bytes="Audio-event-geometry-typed-v1";auto add=[&](const auto&x){bytes.append((const char*)&x,sizeof(x));};auto&p=a.payload;add(a.id);add(p.primary);add(p.vt);add(p.sourceClip);add(p.auxiliaryModel);add(p.flags);add(p.gainBits);add(p.startMode);add(p.endMode);add(p.audioFlags);add(p.rawByteA0);add(p.nativeStart);add(p.rawLength);add(p.rawOffset);add(p.snap);bytes.append((const char*)a.name,wcslen(a.name)*2);add(a.sampleRate);add(a.rateFn);add(a.sourceVtable);add(a.durationDescriptor.kind);add(a.durationDescriptor.payload8);add(a.durationDescriptor.payload16);add(a.context.parentOwner);add(a.context.ownOwner);add(a.formalEnd);for(auto*f:{&a.context.parent,&a.context.own}){add(f->legacy.descriptor58.kind);add(f->legacy.descriptor58.payload8);add(f->legacy.descriptor58.payload16);add(f->origin.descriptor88.kind);add(f->origin.descriptor88.payload8);add(f->origin.descriptor88.payload16);add(f->origin.coordinate);}
 if(a.independentRate.owner){
  bytes.append("independent_effective_duration_rate");
  add(a.independentRate.owner);add(a.independentRate.provider);add(a.independentRate.providerVtable);add(a.independentRate.providerRateFn);
 }
 for(auto&f:p.fades){add(f.id);add(f.vt);add(f.raw);for(int i=0;i<2;++i){add(f.curve[i]);auto&s=f.shape[i];add(s.interpolator);add(s.interpolatorVtable);add(s.x);add(s.y);add(s.w);auto&linear=f.linear[i];if(linear.available){add(linear.length);add(linear.mode);for(const auto& point:linear.points){add(point.x);add(point.y);}}}}
 add(p.ownText.vt);add(p.ownText.count);if(p.ownText.count){add(p.ownText.wide);bytes.append((const char*)p.ownText.bytes.data(),p.ownText.bytes.size());}
 // Typed attribute item bytes contain observed values, never header capacity/refcount.
 if(p.attributeFrame.count){auto&f=p.attributeFrame;add(f.owner);add(f.vt);add(f.storage);add(f.capacity);add(f.count);for(auto&i:f.items){add(i.id);add(i.vt);add(i.key);add(i.type);add(i.raw);add(i.kind);}}
 return piano_time::digest(bytes);
}
static bool privateAggregate(BridgeUnknown*edit,const unsigned char*h,bool empty){auto primary=normalLeftPrimary(edit,h);if(!primary)return false;uintptr_t vt=0,macro=0;int refs=0,mode=-1;bool ok=(uintptr_t)primary+0x10==(uintptr_t)edit&&nativeWindowContextRead((uintptr_t)primary,&vt,8)&&vt==(uintptr_t)h+0x61d3b68&&nativeWindowContextRead((uintptr_t)primary+8,&refs,4)&&refs==2&&nativeWindowContextRead((uintptr_t)primary+0x20,&mode,4)&&mode==0&&nativeWindowContextRead((uintptr_t)primary+0x28,&macro,8)&&(empty?!macro:macro!=0);primary->release();return ok;}
// R73 (build 50): the host priority allocator under the shared fault filter (taint on fault), in and outside a
// transaction. The container vtable is re-read and re-verified right before the call.
static int layerAllocateRaw(const unsigned char*h,bool front,uintptr_t owner){using Prio=int(*)(void*);return ((Prio)(h+(front?0x318d700:0x318d850)))((void*)owner);}
static bool layerAllocate(const unsigned char*h,bool front,uintptr_t owner,int*out){__try{*out=layerAllocateRaw(h,front,owner);return true;}__except(bridge_edit::sehFilter(GetExceptionInformation(),"event_priority_allocator")){return false;}}
static bool queue(BridgeUnknown*g,BridgeUnknown*parent,BridgeUnknown*edit,const unsigned char*h,const Plan&r){if(!r.available||!midiNoteTimeEditModeZero(edit,h))return false;auto pc=normalLeftPrimary(parent,h),aggregate=normalLeftPrimary(edit,h);auto done=[&]{if(pc)pc->release();if(aggregate)aggregate->release();};if(!pc||!aggregate||(uintptr_t)aggregate+0x10!=(uintptr_t)edit){done();return false;}
 using Allocate=void*(*)(size_t);using Move=void*(*)(void*,void*,void*,double,int,int);using Left=void*(*)(void*,void*,void*,double);using Right=void*(*)(void*,void*,void*,double,const double*);using Queue=void(*)(void*,void*);
 if(isLayer(r.action)){   // build 49: the host's own Move to Front/Back command, on the owner the Move command receives
  using PCtor=void*(*)(void*,void*,void*,int);const int cur=(int)r.payload.startMode;
  uintptr_t ownerVt=0;if(!nativeWindowContextRead(r.owner,&ownerVt,8)||ownerVt!=r.layerOwnerVt||!layer_native::knownContainer(h,ownerVt)){r.layerError="event_priority_container_unrecognized";done();return false;}
  if(bridge_edit::fault().any){r.layerError="event_priority_refused_bridge_tainted";done();return false;}
  int prio=0;   // MaxPrio+1 / MinPrio-1 (host bookkeeping, as its own handler)
  if(!layerAllocate(h,r.action==Action::ToFront,r.owner,&prio)){r.layerError="host_fault_in_event_priority_allocator_no_write_bridge_tainted";done();return false;}
  if(r.action==Action::ToFront?prio<=cur:prio>=cur){r.layerError="event_priority_allocator_returned_no_new_layer";done();return false;}
  auto memory=((Allocate)(h+0x4ccb324))(0x40);if(!memory){done();return false;}auto cmd=((PCtor)(h+0x3173460))(memory,(void*)r.target,(void*)r.owner,prio);
  uintptr_t vt=0,target=0,owner=0;uint16_t flags=0;int stored=0;memcpy(&vt,cmd,8);memcpy(&flags,(char*)cmd+0x20,2);memcpy(&target,(char*)cmd+0x28,8);memcpy(&owner,(char*)cmd+0x30,8);memcpy(&stored,(char*)cmd+0x38,4);
  bool ok=cmd==memory&&vt==(uintptr_t)h+0x61d2a40&&flags==1&&target==r.target&&owner==r.owner&&stored==prio&&audio_event_payload::same(r.payload,audio_event_payload::capture(read,nullptr,(uintptr_t)g,(uintptr_t)h));
  if(ok){r.layerPriority=prio;r.layerQueued=true;((Queue)(h+0x3183740))(aggregate,cmd);}else ((BridgeUnknown*)memory)->release();done();return ok;
 }
 auto memory=((Allocate)(h+0x4ccb324))(r.action==Action::Move?0x48:0x60);if(!memory){done();return false;}void*cmd=nullptr;
 if(r.action==Action::Move)cmd=((Move)(h+0x31719f0))(memory,(void*)r.target,(void*)r.owner,r.parentNativeTarget,(int)r.payload.startMode,(int)r.payload.endMode);else if(r.action==Action::TrimLeft)cmd=((Left)(h+audio_trim_command::leftCtor))(memory,(void*)r.target,pc,r.parentNativeTarget);else cmd=((Right)(h+audio_trim_command::rightCtor))(memory,(void*)r.target,pc,r.parentNativeTarget,nullptr);
 uintptr_t vt=0,target=0,owner=0;uint16_t flags=0;double start=r.beforeNativeStart,length=r.beforeLength,offset=r.beforeOffset;memcpy(&vt,cmd,8);memcpy(&flags,(char*)cmd+0x20,2);if(r.action==Action::Move){memcpy(&target,(char*)cmd+0x28,8);memcpy(&owner,(char*)cmd+0x30,8);memcpy(&start,(char*)cmd+0x38,8);}else{memcpy(&target,(char*)cmd+0x50,8);memcpy(&owner,(char*)cmd+0x58,8);memcpy(&length,(char*)cmd+0x30,8);if(r.action==Action::TrimLeft){memcpy(&start,(char*)cmd+0x28,8);memcpy(&offset,(char*)cmd+0x38,8);}}
 bool ok=cmd==memory&&vt==(uintptr_t)h+(r.action==Action::Move?0x61d1bd0:r.action==Action::TrimLeft?audio_trim_command::leftVT:audio_trim_command::rightVT)&&target==r.target&&owner==r.owner&&flags==r.flags&&audio_event_payload::bitsEqual(start,r.nativeStart)&&audio_event_payload::bitsEqual(length,r.rawLength)&&audio_event_payload::bitsEqual(offset,r.rawOffset)&&audio_event_payload::same(r.payload,audio_event_payload::capture(read,nullptr,(uintptr_t)g,(uintptr_t)h));
 if(ok)((Queue)(h+0x3183740))(aggregate,cmd);else ((BridgeUnknown*)memory)->release();done();return ok;
}
static bool owned(BridgeUnknown*p,void*h,bool applied){auto&r=receipt;const char*e=nullptr;auto fresh=currentProjectOwned();bool yes=p&&fresh==p&&(uintptr_t)p==r.root&&r.projectPin&&r.historyPin&&r.entryPin&&checkedProjectHistory(p,&e)==h&&(uintptr_t)h==r.history&&partLengthHistoryTransitionBinary(h)&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h));if(fresh)fresh->release();if(!yes)return false;return applied?(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&partLengthHistoryEntryState((void*)r.entry,1)&&ownedHistoryLabel((void*)r.entry,r.label):(uintptr_t)bridge_edit::top<Entry>(h)==r.previous&&(uintptr_t)bridge_edit::redo<Entry>(h)==r.entry&&partLengthHistoryEntryState((void*)r.entry,2)&&ownedHistoryLabel((void*)r.entry,r.label,2);}
static void emitDescriptor(FILE*f,const TimeRawDescriptor&d){fprintf(f,"{\"kind\":%u,\"payload8_bits\":\"%016llx\",\"payload16_token\":\"%llx\"}",d.kind,(unsigned long long)d.payload8,(unsigned long long)d.payload16);}
static void emitSourceUnitObservation(FILE*f,const Audio&a){
 fprintf(f,"{\"event_id\":\"%llx\",\"event_path\":[",(unsigned long long)a.id);
 for(size_t i=0;i<a.path.size();++i)fprintf(f,"%s%d",i?",":"",a.path[i]);
 fprintf(f,"],\"source_clip\":\"%llx\",\"source_sample_rate\":",(unsigned long long)a.payload.sourceClip);
 if(std::isfinite(a.sampleRate)&&a.sampleRate>0)fprintf(f,"%.9g",a.sampleRate);else fputs("null",f);
 double scale=0;memcpy(&scale,&a.durationDescriptor.payload8,8);
 const bool hasScale=a.durationDescriptorObserved&&a.durationDescriptor.kind==10&&std::isfinite(scale)&&scale>0;
 fputs(",\"effective_duration_seconds_per_native_unit\":",f);
 if(hasScale)fprintf(f,"%.17g",scale);else fputs("null",f);
 fputs(",\"effective_duration_scale_matches_clip_sample_rate\":",f);
 if(hasScale&&std::isfinite(a.sampleRate)&&a.sampleRate>0)fputs(scale==1.0/(double)a.sampleRate?"true":"false",f);else fputs("null",f);
 fprintf(f,",\"formal_independent_effective_rate_provider\":%s,\"effective_duration_own_context_join_verified\":%s",
  a.independentRate.owner?"true":"false",a.independentRate.owner&&independentEffectiveDurationQualified(a.durationDescriptor,a.context)?"true":"false");
 fprintf(f,",\"context_frame_known\":%s,\"source_duration_observed\":%s,\"source_own_unit_join_verified\":%s,\"source_duration\":",a.context.known?"true":"false",a.durationDescriptorObserved?"true":"false",a.complete&&sourceDomain(a)!=audio_source_unit_domain::Kind::Unknown?"true":"false");
 emitDescriptor(f,a.durationDescriptor);
 fputs(",\"parent_descriptor\":",f);emitDescriptor(f,a.context.parent.legacy.descriptor58);
 fputs(",\"parent_origin_descriptor\":",f);emitDescriptor(f,a.context.parent.origin.descriptor88);
 fputs(",\"own_descriptor\":",f);emitDescriptor(f,a.context.own.legacy.descriptor58);
 fputs(",\"own_origin_descriptor\":",f);emitDescriptor(f,a.context.own.origin.descriptor88);fputc('}',f);
}
static void emitAudio(FILE*f,const Audio&a){auto&p=a.payload;auto domain=sourceDomain(a);bool samples=domain==audio_source_unit_domain::Kind::Sample,joined=domain!=audio_source_unit_domain::Kind::Unknown;
 fprintf(f,"{\"event_id\":\"%llx\",\"name\":",(unsigned long long)a.id);char utf8[1024]{};WideCharToMultiByte(CP_UTF8,0,a.name,-1,utf8,sizeof(utf8),nullptr,nullptr);jsonString(f,utf8);fputs(",\"event_path\":[",f);for(size_t i=0;i<a.path.size();++i)fprintf(f,"%s%d",i?",":"",a.path[i]);fprintf(f,"],\"state_token\":\"%s\",\"source_clip\":\"%llx\",\"auxiliary_model\":\"%llx\",\"source_sample_rate\":%.9g,\"native_start_parent_domain\":%.17g,\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g,\"source_duration_descriptor_kind\":%u,\"native_length_sample_domain\":",token(a).c_str(),(unsigned long long)p.sourceClip,(unsigned long long)p.auxiliaryModel,a.sampleRate,p.nativeStart,p.rawLength,p.rawOffset,a.durationDescriptor.kind);
 if(samples)fprintf(f,"%.17g",p.rawLength);else fputs("null",f);fputs(",\"native_offset_sample_domain\":",f);if(samples)fprintf(f,"%.17g",p.rawOffset);else fputs("null",f);
 fprintf(f,",\"project_start_seconds\":%.17g,\"project_end_seconds\":%.17g,\"complete_known_payload\":true,\"geometry_read_eligible\":true,\"Move_source_units_eligible\":true,\"Trim_source_units_eligible\":%s,\"write_editability_and_history_require_fresh_checks\":true,\"PCM_or_source_file_hash_verified\":false,\"integer_sample_alignment_verified\":false,\"duration_unit_scope\":\"%s\",\"offset_unit_scope\":\"%s\",\"sample_unit_scope\":\"%s\",\"cross_object_payload16_identity_required\":%s,\"each_descriptor_owning_frame_stability_required\":true,\"dynamic_source_Move_supported\":%s,\"dynamic_source_Trim_supported\":%s,\"stretch_or_MusicalMode_unequal_duration_child_units_supported\":false,\"Move_preserves_raw_length_offset_without_unit_conversion\":true,\"source_unit_observation\":",a.context.parentStart,a.formalEnd,joined?"true":"false",
 samples?"source_rate_sample_domain":joined?"same_formal_parent_timeline_descriptor_native_scalar":"unjoined_source_own_raw_scalar_preserved",
 samples?"source_rate_sample_domain":joined?"same_formal_parent_timeline_source_offset_raw":"unjoined_source_own_raw_scalar_preserved",
 samples?"kind10_positive_finite_equal_scale_bits_at_formal_source_rate":"not_claimed_sample_domain",domain==audio_source_unit_domain::Kind::ParentTimeline?"true":"false",a.durationDescriptor.kind==0?"true":"false",domain==audio_source_unit_domain::Kind::ParentTimeline?"true":"false");
 emitSourceUnitObservation(f,a);
 fprintf(f,",\"muted\":%s,\"layer\":",p0_audio_event_properties::isMuted(p.flags)?"true":"false");
 emitLayer(f,a);fputc('}',f);
}
// Build 47 (ask 3): one name per failing preflight stage. "stable_*" names only a real change between two reads or a
// busy History; a missing event, an unresolvable identity or an unsupported binary say so.
static const char* inspectStageError(const char*stage){
 if(!stage)return "Audio_inspect_preflight_failed_unknown_stage";
 if(!strcmp(stage,"binary_profile"))return "unsupported_Cubase_binary_for_Audio_geometry";
 if(!strcmp(stage,"target_in_first_graph"))return "Audio_event_identity_not_in_project";
 if(!strcmp(stage,"target_identity_resolution"))return "Audio_event_identity_not_resolvable_by_path_or_identity";
 if(!strcmp(stage,"graph_stability"))return "stable_complete_typed_Audio_project_frame_required";   // the frame really changed between two reads
 if(!strcmp(stage,"active_project_stability"))return "stable_active_project_required";
 if(!strcmp(stage,"history_identity"))return "stable_project_history_identity_required";
 if(!strcmp(stage,"history_idle"))return "idle_project_history_required";
 if(!strcmp(stage,"history_top_stability")||!strcmp(stage,"history_redo_stability"))return "stable_project_history_top_required";
 return "Audio_inspect_preflight_failed";
}
static void emitBounds(FILE*f,const Audio&a,bool placement){
 fprintf(f,"{\"event_id\":\"%llx\",\"event_path\":[",(unsigned long long)a.id);
 for(size_t i=0;i<a.path.size();++i)fprintf(f,"%s%d",i?",":"",a.path[i]);
 fprintf(f,"],\"complete_known_payload\":true,\"geometry_read_eligible\":true,\"muted\":%s,\"project_start_seconds\":%.17g,\"project_end_seconds\":%.17g",
         p0_audio_event_properties::isMuted(a.payload.flags)?"true":"false",a.context.parentStart,a.formalEnd);
 if(placement)fprintf(f,",\"source_clip\":\"%llx\",\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g,\"state_token\":\"%s\"",
          (unsigned long long)a.payload.sourceClip,a.payload.rawLength,a.payload.rawOffset,token(a).c_str());
 fputc('}',f);
}
static void inspect(FILE*f,const char*arg){
 Request r;audio_bound_page::Page page;audio_bound_page::Span scope;
 if(arg&&(strstr(arg,":bounds=")||strstr(arg,":placement="))){
  if(!audio_bound_page::parse(arg,page)){controlError(f,"expected_current_project_and_unique_Audio_paths_track_ids_and_event_ids");return;}
  r.scope.pid=page.pid;r.scope.root=page.root;
  scope={page.keys.data(),page.keys.data()+page.keys.size()};
 }else if(!parse(arg,r,false)){controlError(f,"explicit_current_PID_root_path_Audio_event_identity_required");return;}
 if(r.scope.pid!=GetCurrentProcessId()){controlError(f,"explicit_current_PID_root_path_Audio_event_identity_required");return;}auto p=currentProjectOwned();if(!p||(uintptr_t)p!=r.scope.root){if(p)p->release();controlError(f,"expected_active_project_mismatch");return;}auto h=(const unsigned char*)GetModuleHandleW(nullptr);const char*he=nullptr;auto history=checkedProjectHistory(p,&he);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){p->release();controlError(f,"idle_history_required_for_Audio_snapshot");return;}auto top=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);audio_context_probe::Target t;auto first=std::make_shared<Graph>(),second=std::make_shared<Graph>();// Keep each original preflight guard fail-closed and identify its first failing stage.
 const char*stage=nullptr;const char*detail=nullptr;
 auto check=[&](const char*name,bool value){if(!value&&!stage)stage=name;return value;};bool relocated=false;
 bool ok=check("binary_profile",audioGeometryBinary(h))
 &&check("first_graph_capture",scope?captureGraph(p,h,*first,scope):captureGraphLite(p,h,*first,0))
 &&check("target_in_first_graph",scope?first->audio.size()==page.keys.size():find(*first,r.event)!=nullptr)
 &&check("target_identity_resolution",scope||resolveByIdentity(p,r.scope,r.event,*first,t,relocated))
 &&check("second_graph_capture",scope?captureGraph(p,h,*second,scope):captureGraphLite(p,h,*second,0))
 &&check("graph_stability",same(*first,*second));
 auto active=currentProjectOwned();
 ok=ok&&check("active_project_stability",active==p)
 &&check("history_identity",checkedProjectHistory(p,&he)==history)
 &&check("history_idle",!bridge_edit::historyBusy(slot<Flag>(history,14)(history)))
 &&check("history_top_stability",bridge_edit::top<Entry>(history)==top)
 &&check("history_redo_stability",bridge_edit::redo<Entry>(history)==redo);
 if(active)active->release();
 if(!ok){detail=first->error?first->error:second->error?second->error:inspectStageError(stage);p->release();fputs("\"ok\":false,\"error\":",f);jsonString(f,detail);fputs(",\"preflight_stage\":",f);jsonString(f,stage?stage:"unknown");const Graph&failed=first->error?*first:*second;if(!failed.audio.empty()&&!failed.audio.back().complete){fputs(",\"failed_Audio_unit_observation\":",f);emitSourceUnitObservation(f,failed.audio.back());}fputc('}',f);return;}
 if(scope){
  fprintf(f,"\"ok\":true,\"read_only\":true,\"projection\":\"%s\",\"active_root\":\"%llx\",\"history_unchanged\":true,\"two_scoped_snapshots_stable\":true,\"serialization_called\":false,",
          page.placement?"placement":"bounds",(unsigned long long)page.root);
  emitCaptureDiagnostics(f,*first,*second);
  fprintf(f,",\"observed_Audio_events\":%zu,\"requested_events\":[",second->audio.size());
  for(size_t i=0;i<second->audio.size();++i){
   if(i)fputc(',',f);
   emitBounds(f,second->audio[i],page.placement);
  }
  fputs("]}",f);p->release();return;
 }
 fprintf(f,"\"ok\":true,\"read_only\":true,\"target_path_relocated_by_identity\":%s,\"two_complete_snapshots_stable\":true,",relocated?"true":"false");fprintf(f,"\"diagnostics\":{\"graph_capture_ms\":[%.6f,%.6f]},",first->captureMilliseconds,second->captureMilliseconds);emitCaptureDiagnostics(f,*first,*second);fputs(",\"event\":",f);LayerGraphScope layerScope(&*second);emitAudio(f,*find(*second,r.event));fputs(",\"all_Audio_events\":[",f);for(size_t i=0;i<second->audio.size();++i){if(i)fputc(',',f);emitAudio(f,second->audio[i]);}fputc(']',f);fprintf(f,",\"observed_Audio_events\":%zu,\"observed_MIDI_Parts\":%zu,\"scope\":\"direct_track_typed_Audio_Move_and_inward_NormalTrim_only\",\"serialization_called\":false}",second->audio.size(),second->midi.size());p->release();}
// Build 46a (live d44 D8b fades during a take; blind d3 duplicate onto an equal start): a submitted Audio edit settles
// ITSELF by content read-back instead of leaving "effect or history unverified":
//   Verified        content as requested AND the History entry is shown as the bridge's   -> ok, receipt kept (retain/undo)
//   AppliedUnowned  content as requested, the entry is NOT shown as ours (merged, grouped,
//                   label/top not ours)                                                    -> ok, applied, receipt released;
//                                                                                             Cubase Edit > Undo is the undo route
//   ZeroEffect      complete stable read-back identical to the before graph               -> ok:false, clean zero-effect
//                                                                                             refusal, receipt released
//   Unknown         anything else (incomplete/unstable read, or a change that is not the request) -> receipt kept
enum class Settled { Verified, AppliedUnowned, ZeroEffect, Unknown };
static Settled settleByContent(bool effect, bool owned, bool complete, const Graph* before, const Graph* after) {
    if (effect && owned) return Settled::Verified;
    if (effect) return Settled::AppliedUnowned;
    if (complete && before && after && same(*before, *after)) return Settled::ZeroEffect;
    return Settled::Unknown;
}
static bool settledOk(Settled s) { return s == Settled::Verified || s == Settled::AppliedUnowned; }
static bool settledKeepsReceipt(Settled s) { return s == Settled::Verified || s == Settled::Unknown; }
static const char* settledError(Settled s, const char* unverified) {
    return settledOk(s) ? nullptr : s == Settled::ZeroEffect ? "cubase_did_not_apply_the_edit_no_change" : unverified;
}
// jsonString(nullptr) writes "" -- the error field of a settled-ok reply must be JSON null.
static void emitSettledError(FILE* f, Settled s, const char* unverified) { const char* e = settledError(s, unverified); if (e) jsonString(f, e); else fputs("null", f); }
// R51 (build 46): the History facts of a settled reply. The label of an entry is read at +0x80/+0x88 (CmString,
// wide when flag 0x40000000), guarded like ownedHistoryLabel; emitted as JSON (non-ASCII as \u escapes) or null.
static void emitSettleEntryLabel(FILE* f, uintptr_t entry) {
    void* e = (void*)entry;
    uint32_t flags = 0; void* text = nullptr;
    if (!entry || !supportedHistoryEntry(e) || !readableNative((unsigned char*)e + 0x88, 4)) { fputs("null", f); return; }
    memcpy(&flags, (unsigned char*)e + 0x88, 4);
    const size_t n = flags & 0x3fffffff;
    const bool wide = (flags & 0x40000000) != 0;
    if (n > 255 || !nativePointerAt(e, 0x80, &text) || (n && (!text || !readableNative(text, n * (wide ? 2 : 1))))) { fputs("null", f); return; }
    fputc('"', f);
    for (size_t i = 0; i < n; ++i) {
        unsigned ch = wide ? ((const uint16_t*)text)[i] : ((const unsigned char*)text)[i];
        if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') fputc((int)ch, f); else fprintf(f, "\\u%04x", ch);
    }
    fputc('"', f);
}
// R59 (build 47): the project History's undo-stack depth (current node at +0x88, older link at +0x10 -- the same walk the
// fold host uses), read only, on the project History class only. -1 = not readable (unknown class, unreadable node,
// cycle or more than kRequestItems nodes).
static long long historyDepth(uintptr_t history) {
    void* vt = nullptr;
    if (!history || !nativePointerAt((void*)history, 0, &vt) || (uintptr_t)vt != (uintptr_t)GetModuleHandleW(nullptr) + 0x6649e50) return -1;
    void* node = nullptr;
    if (!nativePointerAt((void*)history, 0x88, &node)) return -1;
    long long n = 0;
    std::unordered_set<uintptr_t> seen;
    while (node) {
        if (n >= (long long)bridge_ceiling::kRequestItems) return -1;
        try { if (!seen.insert((uintptr_t)node).second) return -1; } catch (const std::bad_alloc&) { return -1; }
        ++n;
        void* older = nullptr;
        if (!nativePointerAt(node, 0x10, &older)) return -1;
        node = older;
    }
    return n;
}
static void emitSettled(FILE* f, Settled s) {
    static const char* const names[] = {"verified_owned_history_entry", "applied_history_entry_not_shown_as_bridge_entry", "zero_effect", "unknown"};
    fprintf(f, ",\"settled_by\":\"content_read_back\",\"disposition\":\"%s\",\"receipt_released_by_settle\":%s", names[int(s)],
            settledKeepsReceipt(s) ? "false" : "true");
    // R51: what the History holds now. previous = the top entry before Submit, entry = the top entry after it (both
    // read on the UI thread around Submit, no pumping in between).
    const uintptr_t previous = receipt.previous, top = receipt.entry;
    // R59: identity AND depth. Same top with a deeper stack = a new entry at a reused address (added); same top with the
    // same depth = merged into that entry (or Cubase pushed no entry -- indistinguishable from outside, named below).
    const long long d0 = receipt.depthBefore, d1 = receipt.depthAfter;
    const bool depthKnown = d0 >= 0 && d1 >= 0;
    const bool sameTop = top && top == previous;
    const bool added = top && (!sameTop || (depthKnown && d1 > d0));
    const bool merged = sameTop && !added;
    const bool ours = receipt.entryPin != nullptr;
    fprintf(f, ",\"history_entry_added\":%s,\"top_entry_label_is_ours\":%s,\"top_entry\":", added ? "true" : "false", ours ? "true" : "false");
    if (top) fprintf(f, "\"%llx\"", (unsigned long long)top); else fputs("null", f);
    fputs(",\"top_entry_label\":", f);
    emitSettleEntryLabel(f, top);
    fputs(",\"history_depth_before\":", f); if (d0 >= 0) fprintf(f, "%lld", d0); else fputs("null", f);
    fputs(",\"history_depth_after\":", f); if (d1 >= 0) fprintf(f, "%lld", d1); else fputs("null", f);
    fprintf(f, ",\"merge_basis\":\"%s\"", depthKnown ? "top_identity_and_stack_depth" : "top_identity_only_depth_unreadable");
    if (merged) fputs(",\"merged_into_previous_entry\":true,\"merge_note\":\"same top entry and same stack depth: the edit was merged into that entry, or Cubase pushed no entry for it\"", f);
    // build 46: written during a recording take (the History is grouped by the take): the take keys of every family
    const bool takeNow = bridge_edit::recordingWrite() && receipt.history && bridge_edit::historyBusy(slot<bool(*)(void*)>((void*)receipt.history,14)((void*)receipt.history));
    if (takeNow) bridge_edit::takeReplyFields(f, settledOk(s), s == Settled::ZeroEffect, false, settledKeepsReceipt(s));
    if (s == Settled::AppliedUnowned && takeNow) {
        fputs(",\"undo_route\":\"Cubase Edit > Undo after the take: the edit is inside the take's History group, so that Undo also reverts the take\"", f);
    } else if (s == Settled::AppliedUnowned) {
        if (merged)
            fputs(",\"undo_route\":\"Cubase Edit > Undo\",\"undo_warning\":\"Cubase merged this edit into the entry that was already on top (top_entry, not the bridge's): one Edit > Undo also reverts that earlier edit\"", f);
        else if (added)
            fputs(",\"undo_route\":\"Cubase Edit > Undo (one step: the new top entry, named top_entry_label, holds this edit; it is not identified as the bridge's, so there is no bridge undo receipt)\"", f);
        else
            fputs(",\"undo_route\":\"Cubase Edit > Undo\",\"undo_warning\":\"no History top entry could be read after Submit: which entry holds this edit is unknown\"", f);
    }
    // R58 (build 47): also during a take (the take path releases the receipt too)
    if (s == Settled::AppliedUnowned && bridge_edit::txr().on)
        fputs(takeNow ? ",\"not_individually_rollbackable\":true,\"rollback_note\":\"inside a transaction during a recording take: this item has no receipt and lives inside the take's History group; it can only be undone together with the take (Edit > Undo after the take)\""
                      : ",\"not_individually_rollbackable\":true,\"rollback_note\":\"inside a transaction this item has no receipt and no own History entry: a rollback cannot undo it by itself\"", f);
    if (s == Settled::ZeroEffect) fputs(",\"zero_effect\":true", f);
}
// After the reply: a settled AppliedUnowned / ZeroEffect edit keeps no receipt (never an unknown pending receipt).
static void finishSettled(Settled s) { if (!settledKeepsReceipt(s)) clear(); }
// Build 49: what a to_front / to_back request did (the host's own MPriorityCommand, one undoable entry).
static void emitLayerAction(FILE*f,const Request&q,const Plan&p,const Audio*before){if(!isLayer(q.action))return;
 fprintf(f,",\"layer_action\":\"%s\",\"host_command\":\"MPriorityCommand (Edit > Move to %s)\",\"layer_priority_before\":",q.action==Action::ToFront?"to_front":"to_back",q.action==Action::ToFront?"Front":"Back");
 if(before)fprintf(f,"%d",layerPriority(*before));else fputs("null",f);fputs(",\"layer_priority_queued\":",f);if(p.layerQueued)fprintf(f,"%d",p.layerPriority);else fputs("null",f);
 fprintf(f,",\"layer_container_ref\":\"%llx\",\"layer_container_vtable_rva\":\"%llx\",\"layer_container_verified\":%s,\"host_allocator_seh_guarded\":true,\"layer_container_class\":",(unsigned long long)p.owner,(unsigned long long)(p.layerOwnerVt?p.layerOwnerVt-(uintptr_t)GetModuleHandleW(nullptr):0),p.available?"true":"false");
 if(p.layerOwnerClass[0])jsonString(f,p.layerOwnerClass);else fputs("null",f);}
static void edit(FILE*f,unsigned long long requestId,const char*arg){Request req;if(!parse(arg,req,true)||req.scope.pid!=GetCurrentProcessId()){controlError(f,"explicit_Audio_action_position_state_token_required");return;}if(receipt.applied||receipt.redo||receipt.unowned){controlError(f,"previous_Audio_geometry_receipt_pending");return;}NATIVE_ACTIVATION_RUNTIME runtime;auto active=runtime.snapshot();if(active.activeRoot!=req.scope.root||runtime.brokerRoot()!=req.scope.root||runtime.pending().any()){controlError(f,"stable_expected_project_no_pending_receipts_required");return;}
 CaptureCacheScope captureReuse(req.event); auto p=currentProjectOwned();BridgeUnknown*edit=nullptr;auto h=(const unsigned char*)GetModuleHandleW(nullptr);audio_context_probe::Target t;const char*error=nullptr;void*history=nullptr,*previous=nullptr,*redo=nullptr;bool submitted=false;auto before=std::make_shared<Graph>(),queued=std::make_shared<Graph>(),after=std::make_shared<Graph>();std::shared_ptr<BridgeUnknown>previousPin,historyPin,projectPin;auto done=[&]{if(edit)edit->release();if(p)p->release();};auto fail=[&](const char*e,const Audio*observation=nullptr){fputs("\"ok\":false,\"error\":",f);jsonString(f,e);fprintf(f,",\"submitted\":%s,\"undo_available\":false",submitted?"true":"false");if(observation){fputs(",\"failed_Audio_unit_observation\":",f);emitSourceUnitObservation(f,*observation);}fputc('}',f);done();};
 if(!p||(uintptr_t)p!=req.scope.root){fail("expected_active_root_mismatch");return;}history=checkedProjectHistory(p,&error);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("known_idle_project_history_required");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));/*build 45: take -> content read-back*/previous=bridge_edit::top<Entry>(history);redo=bridge_edit::redo<Entry>(history);if(previous){auto hold=partLengthRetainHistoryEntry(previous);if(!hold){fail("previous_history_pin_failed");return;}previousPin=std::shared_ptr<BridgeUnknown>(hold,[](BridgeUnknown*x){x->release();});}
 bool relocated=false;if(!captureGraph(p,h,*before)){fail(before->error?before->error:"complete_project_graph_required");return;}if(!find(*before,req.event)){fail("Audio_event_identity_not_in_project");return;}if(!resolveByIdentity(p,req.scope,req.event,*before,t,relocated)){fail("Audio_event_identity_not_resolvable_by_path_or_identity");return;}auto target=find(*before,req.event);if(!target||token(*target)!=req.token){fail("Audio_target_state_token_changed");return;}if(!actionDomainQualified(*target,req.action)){fail("Audio_Trim_source_duration_and_parent_or_sample_context_not_joined",target);return;}
 if(req.outward&&sourceDomain(*target)!=audio_source_unit_domain::Kind::Sample){fail("Audio_extend_requires_sample_domain_source",target);return;}
 if(isLayer(req.action)){auto L=layerOf(*before,*target);if(req.action==Action::ToFront?L.containerTop:L.containerBottom){fail(req.action==Action::ToFront?"already_front_layer_no_change":"already_back_layer_no_change");return;}}
 auto planned=plan(req.action,t.event,t.parent,h,req.position,req.outward);
 if(!planned.available){
  // build 53: an event already at the requested position / length -> one distinct, recognisable zero-effect answer
  if(planned.error&&!strcmp(planned.error,"no_change_requested")){fputs("\"ok\":false,\"error\":\"no_change_requested\",\"submitted\":false,\"undo_available\":false,\"zero_effect\":true,\"no_op\":true,\"zero_effect_reason\":\"event_already_at_requested_position_or_length\",\"project_touched\":false}",f);done();return;}
  if(isLayer(req.action)&&planned.layerOwnerVt){   // R73: say which container was refused; no host priority call was made
   fputs("\"ok\":false,\"error\":",f);jsonString(f,planned.error);fprintf(f,",\"submitted\":false,\"undo_available\":false,\"host_priority_call_made\":false,\"layer_container_vtable_rva\":\"%llx\",\"layer_container_class\":",(unsigned long long)(planned.layerOwnerVt-(uintptr_t)h));
   if(planned.layerOwnerClass[0])jsonString(f,planned.layerOwnerClass);else fputs("null",f);fputs(",\"layer_containers_known\":[\"MAudioPart\",\"MPartNode\"]}",f);done();return;}
  if(!req.outward){fail(planned.error);return;}
  // Pre-write refusal of an extend: also say how far the event CAN grow, so the caller can clamp and retry.
  fputs("\"ok\":false,\"error\":",f);jsonString(f,planned.error);fputs(",\"submitted\":false,\"undo_available\":false,\"extend\":{\"clip_frames\":",f);
  if(planned.clipFrames>0)fprintf(f,"%lld",(long long)planned.clipFrames);else fputs("null",f);
  if(planned.reach.known)fprintf(f,",\"max_end_seconds\":%.17g,\"min_start_seconds\":%.17g,\"current_start_seconds\":%.17g,\"current_end_seconds\":%.17g}}",planned.reach.maxEndSeconds,planned.reach.minStartSeconds,planned.beforeFormalStart,planned.beforeFormalEnd);
  else fputs(",\"max_end_seconds\":null,\"min_start_seconds\":null}}",f);
  done();return;
 }
 if(!isLayer(req.action)&&(!(planned.independentRate==target->independentRate)||
    (planned.independentRate.owner&&(!audio_context_probe::dsame(planned.durationDescriptor,target->durationDescriptor)||
      planned.sourceSampleRate!=target->sampleRate||planned.sourceRateFunction!=target->rateFn||planned.source!=target->payload.sourceClip)))){
  fail("Audio_independent_effective_duration_plan_frame_changed",target);return;
 }
 if(!audio_history_write_profile::submitBinary([](uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);},(uintptr_t)h)){fail("Audio_mode0_submit_binary_profile_mismatch");return;}
 projectPin=pin(p);auto hp=nlPinHistory(history,h);if(hp)historyPin=std::shared_ptr<BridgeUnknown>(hp,[](BridgeUnknown*x){x->release();});if(!projectPin||!historyPin){fail("Audio_project_history_reference_pin_failed");return;}
 auto stable=[&]{auto fresh=currentProjectOwned();const char*e=nullptr;bool ok=fresh&&fresh==p&&checkedProjectHistory(p,&e)==history&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous&&bridge_edit::redo<Entry>(history)==redo;if(fresh)fresh->release();return ok;};
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);
 if(!captureGraph(p,h,*queued)||!same(*before,*queued)||!stable()||slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit||slot<Mode>(edit,3)(edit,0)!=OK||!privateAggregate(edit,h,true)){fail("exclusive_empty_mode0_and_unchanged_full_graph_required");return;}
 planned.layerError=nullptr;if(!queue(t.event,t.parent,edit,h,planned)||!privateAggregate(edit,h,false)||!captureGraph(p,h,*queued)||!same(*before,*queued)||!stable()){fail(planned.layerError?planned.layerError:"Audio_native_queue_or_full_graph_precommit_guard_failed");return;}
 if(serial==~0ULL){fail("Audio_geometry_serial_exhausted");return;}wchar_t label[256]{};swprintf_s(label,L"Codex Audio geometry %lu %llu %llu",GetCurrentProcessId(),requestId,++serial);const long long depthBeforeSubmit=historyDepth((uintptr_t)history);{CaptureCacheSubmitPause submitPause;bridge_edit::submit(edit,p,label);}/*build 54.1: cache off during Submit*/submitted=true;
 auto top=bridge_edit::top<Entry>(history);auto fresh=currentProjectOwned();const char*e=nullptr;bool ownedEntry=fresh&&fresh==p&&checkedProjectHistory(p,&e)==history&&top&&top!=previous&&supportedHistoryEntry(top)&&partLengthHistoryEntryState(top,1)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));if(fresh)fresh->release();auto ep=ownedEntry?partLengthRetainHistoryEntry(top):nullptr;
 bool complete=captureGraph(p,h,*after),verified=complete&&effect(*before,*after,req.event,planned);LayerGraphScope layerScope(complete?after.get():nullptr);clear();receiptRequest=requestId;auto&r=receipt;r.root=(uintptr_t)p;r.target=req.event;r.history=(uintptr_t)history;r.entry=(uintptr_t)top;r.previous=(uintptr_t)previous;r.depthBefore=depthBeforeSubmit;r.depthAfter=historyDepth((uintptr_t)history);r.projectPin=projectPin;r.historyPin=historyPin;r.previousPin=previousPin;r.before=before;r.after=complete?after:nullptr;r.unowned=!ep;r.applied=ep!=nullptr;r.verified=ep&&verified;wcscpy_s(r.label,label);if(ep)r.entryPin=std::shared_ptr<BridgeUnknown>(ep,[](BridgeUnknown*x){x->release();});bool undo=r.applied&&complete&&owned(p,history,true);
 if(takeRec){   // build 46a: a take path whenever a take records (an entry carrying our label is still the take's group). build 45: verified content -> applied, no receipt; unchanged -> passed through, no receipt; unknown -> unowned receipt kept
  const bool unchanged=complete&&same(*before,*after);
  fprintf(f,"\"target_path_relocated_by_identity\":%s,\"identity_is_object_address\":true,\"start_mode_set_by_host\":",relocated?"true":"false");if(lastEffectNote.startModeSetByHost)fprintf(f,"{\"payload_offset\":\"0x80\",\"before\":%u,\"after\":%u,\"host_concept\":\"event_priority_layer\",\"expected\":\"moved_event_on_front_layer\",\"front_among_overlapping_after\":%s,\"rank_among_overlapping_after\":%u,\"overlapping_after\":%u,\"expectation_met\":%s,\"note\":\"the event landed on the start of another event on the same track; Cubase re-stacked it: payload +0x80 is the event priority (its layer, higher is in front); all other fields compared exactly\"},",lastEffectNote.before,lastEffectNote.after,lastEffectNote.frontAfter?"true":"false",lastEffectNote.rankAfter,lastEffectNote.overlappingAfter,lastEffectNote.layerKnown&&lastEffectNote.frontAfter?"true":"false");else fputs("false,",f);fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":1,\"effect_verified\":%s,\"complete_after_frame\":%s,\"history_ownership\":false,\"undo_available\":false,\"automatic_replay\":false,\"requested_seconds\":%.17g,\"after\":",verified?"true":"false",verified?"true":"false",complete?"true":"false",req.position);
  if(complete&&find(*after,req.event))emitAudio(f,*find(*after,req.event));else fputs("null",f);fprintf(f,",\"geometry_request_id\":%llu",receiptRequest);
  emitLayerAction(f,req,planned,target);bridge_edit::takeReplyFields(f,verified,unchanged,true);emitCaptureSteps(f);fputc('}',f);if(verified||unchanged)clear();done();return;
 }
 const auto settled=settleByContent(verified,r.verified,complete,before.get(),complete?after.get():nullptr);   // build 46a
 fprintf(f,"\"target_path_relocated_by_identity\":%s,\"identity_is_object_address\":true,\"start_mode_set_by_host\":",relocated?"true":"false");if(lastEffectNote.startModeSetByHost)fprintf(f,"{\"payload_offset\":\"0x80\",\"before\":%u,\"after\":%u,\"host_concept\":\"event_priority_layer\",\"expected\":\"moved_event_on_front_layer\",\"front_among_overlapping_after\":%s,\"rank_among_overlapping_after\":%u,\"overlapping_after\":%u,\"expectation_met\":%s,\"note\":\"the event landed on the start of another event on the same track; Cubase re-stacked it: payload +0x80 is the event priority (its layer, higher is in front); all other fields compared exactly\"},",lastEffectNote.before,lastEffectNote.after,lastEffectNote.frontAfter?"true":"false",lastEffectNote.rankAfter,lastEffectNote.overlappingAfter,lastEffectNote.layerKnown&&lastEffectNote.frontAfter?"true":"false");else fputs("false,",f);fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":1,\"effect_verified\":%s,\"complete_after_frame\":%s,\"history_ownership\":%s,\"unowned_submission\":%s,\"undo_available\":%s,\"automatic_replay\":false,\"requested_seconds\":%.17g,\"accepted_parent_boundary_seconds\":%.17g,\"accepted_minus_requested_seconds\":%.17g,\"snap_applied\":false,\"source_command\":\"original_native_Audio_time_factory\",\"planned_native_start\":%.17g,\"planned_native_length\":%.17g,\"planned_native_offset\":%.17g,\"after\":",settledOk(settled)?"true":"false",verified?"true":"false",complete?"true":"false",ep?"true":"false",r.unowned?"true":"false",undo?"true":"false",req.position,planned.canonical,planned.canonical-req.position,planned.nativeStart,planned.rawLength,planned.rawOffset);if(complete&&find(*after,req.event))emitAudio(f,*find(*after,req.event));else fputs("null",f);fputs(",\"error\":",f);emitSettledError(f,settled,"submitted_audio_geometry_effect_or_history_unverified");emitSettled(f,settled);fprintf(f,",\"owned_entry\":\"%llx\",\"geometry_request_id\":%llu",(unsigned long long)r.entry,receiptRequest);if(req.outward)fprintf(f,",\"outward_extend\":true,\"clip_frames\":%lld,\"within_clip_verified\":%s",(long long)planned.clipFrames,complete&&find(*after,req.event)&&find(*after,req.event)->payload.rawOffset>=0&&find(*after,req.event)->payload.rawOffset+find(*after,req.event)->payload.rawLength<=(double)planned.clipFrames?"true":"false");emitLayerAction(f,req,planned,target);emitCaptureSteps(f);fputc('}',f);finishSettled(settled);done();
}
static void control(FILE*f,const char*action,unsigned long long expectedRoot=0,unsigned long long expectedEntry=0,unsigned long long expectedRequest=0,ReceiptKind kind=ReceiptKind::Geometry){auto&r=receipt;if(r.kind!=kind){controlError(f,"matching_Audio_receipt_kind_required_no_control");return;}auto p=currentProjectOwned();const char*e=nullptr;auto history=p?checkedProjectHistory(p,&e):nullptr;auto done=[&]{if(p)p->release();};bool applied=r.applied;auto current=std::make_shared<Graph>();auto image=(const unsigned char*)GetModuleHandleW(nullptr);bool qualifies=(r.applied||r.redo)&&!r.unowned&&r.before&&r.after&&owned(p,history,applied)&&captureGraph(p,image,*current)&&(same(applied?*r.after:*r.before,*current)||sameContent(applied?*r.after:*r.before,*current))&&owned(p,history,applied);   /*build 51: content equality (Cubase re-creates fade/crossfade objects on Undo/Redo)*/
 if(!strcmp(action,"inspect")){fprintf(f,"\"ok\":true,\"applied\":%s,\"redo\":%s,\"unowned\":%s,\"whole_frame_matches\":%s,\"undo_available\":%s,\"redo_available\":%s,\"retain_available\":%s,\"owned_entry\":\"%llx\",\"automatic_replay\":false}",r.applied?"true":"false",r.redo?"true":"false",r.unowned?"true":"false",qualifies?"true":"false",qualifies&&applied?"true":"false",qualifies&&r.redo&&r.verified?"true":"false",qualifies&&r.verified?"true":"false",(unsigned long long)r.entry);done();return;}
 if(!qualifies||(!strcmp(action,"undo")&&!applied)||(!strcmp(action,"redo")&&(!r.redo||!r.verified))||(!strcmp(action,"retain")&&!r.verified)){done();controlError(f,"qualified_owned_Audio_history_and_complete_known_frame_required");return;}
 if(!strcmp(action,"retain")){if((expectedRoot||expectedEntry||expectedRequest)&&!audio_geometry_owned_retain::matches(r.root,r.entry,receiptRequest,expectedRoot,expectedEntry,expectedRequest)){done();controlError(f,"Audio_geometry_receipt_identity_changed_no_release");return;}clear();done();fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"saved\":false}",f);return;}
 bool undo=!strcmp(action,"undo"),called=slot<Flag>(history,undo?5:6)(history);bool readback=captureGraph(p,image,*current);auto fresh=currentProjectOwned();bool projectSame=fresh&&fresh==p&&checkedProjectHistory(p,&e)==history;if(fresh)fresh->release();const bool exactFrame=readback&&same(undo?*r.before:*r.after,*current),contentFrame=exactFrame||(readback&&sameContent(undo?*r.before:*r.after,*current));bool matched=called&&projectSame&&contentFrame&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));   /*build 51 (live build 49): the host Undo of OUR entry restores a crossfade with new objects; compare by content*/
 if(undo){auto boundary=bridge_edit::top<Entry>(history);matched=matched&&(uintptr_t)bridge_edit::redo<Entry>(history)==r.entry&&partLengthHistoryEntryState((void*)r.entry,2)&&ownedHistoryLabel((void*)r.entry,r.label,2);BridgeUnknown*bp=matched&&boundary?partLengthRetainHistoryEntry(boundary):nullptr;if(matched&&(!boundary||bp)){r.previous=(uintptr_t)boundary;r.previousPin=bp?std::shared_ptr<BridgeUnknown>(bp,[](BridgeUnknown*x){x->release();}):nullptr;r.applied=false;r.redo=r.verified&&kind==ReceiptKind::Geometry;}else{if(bp)bp->release();matched=false;}}else{matched=matched&&owned(p,history,true);if(matched){r.applied=true;r.redo=false;}}
 fprintf(f,"\"ok\":%s,\"history_command_called\":true,\"native_result\":%s,\"whole_frame_restored\":%s,\"restored_by\":\"%s\",\"fade_objects_recreated_by_host\":%s,\"undo_available\":%s,\"redo_available\":%s,\"automatic_replay\":false}",matched?"true":"false",called?"true":"false",matched?"true":"false",!matched?"none":exactFrame?"exact_frame":"content_frame_fade_and_crossfade_objects_recreated",matched&&!exactFrame?"true":"false",matched&&r.applied?"true":"false",matched&&r.redo?"true":"false");done();if(matched&&undo&&!receipt.redo)clear();
}

static void retainOwned(FILE*f,const char*arg){audio_geometry_owned_retain::Request req;
 if(!audio_geometry_owned_retain::parse(arg,req)||req.pid!=GetCurrentProcessId()){controlError(f,"explicit_geometry_receipt_CAS_identity_required");return;}
 if(!audio_geometry_owned_retain::matches(receipt.root,receipt.entry,receiptRequest,req.root,req.entry,req.request)){controlError(f,"Audio_geometry_receipt_identity_changed_no_release");return;}
 control(f,"retain",req.root,req.entry,req.request);
}
}

