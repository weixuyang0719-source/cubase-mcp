#include "bridge-collection-ceiling.hpp"
#include "bridge-edit-ambient.hpp"
// Candidate only. Include after own production multi_bridge.cpp. No dispatcher registration.
#include "insert_transaction_core.hpp"
#include "insert_request_wire.hpp"
#include "midi-dynamic-frame-capture.inc"
#include "insert_delta_policy.hpp"
#include "insert_native_binary.hpp"
#include "insert_history_policy.hpp"
#include "insert_receipt_lifetime.hpp"
#include <vector>

struct EpiTopologyRow{uintptr_t id=0,parent=0,vtable=0;int index=0;};
struct MusicalTargetProtection;
struct EpiFrame{std::shared_ptr<const MusicalTargetProtection>musical;MidiDynamicFrame content;double partRaw[3]={};std::vector<double>childNativeStart,childNativeLength;std::vector<EpiTopologyRow>topology;};
static_assert(std::is_nothrow_move_assignable<EpiFrame>::value,"Receipt frame transfer must not allocate after Submit");
static EpiFrame epiBefore,epiQueued,epiAfter,epiProjectionFrame;
// Reporting only: consume the already completed post-submit frame. No capture,
// allocation, receipt transition or new condition on the edit outcome.
static void emitEpiKnownFamilyCensus(FILE*f,const MidiDynamicFrame&frame,bool verified){
 int counts[8]={};const auto&read=frame.read;
 bool complete=verified&&frame.complete&&!read.truncated&&!read.timeUnreadable&&read.count>=0&&
  frame.extraCount==read.count&&read.rows.size()==(size_t)read.count&&
  frame.extra.size()==(size_t)read.count&&read.index.size()==(size_t)read.count;
 for(int i=0;complete&&i<read.count;++i){const auto&row=read.rows[i];const auto&extra=frame.extra[i];
  if(!row.eventId||extra.eventId!=row.eventId||midiDynamicIndex(read,row.eventId)!=i||extra.kind<1||extra.kind>7){complete=false;break;}
  ++counts[extra.kind];
 }
 complete=complete&&counts[1]==read.notes&&read.otherChildren==read.count-read.notes;
 fputs(",\"known_family_census\":",f);
 if(!complete){fputs("null",f);return;}
 fprintf(f,"{\"complete\":true,\"total_known_events\":%d,\"counts_by_family\":{\"note\":%d,\"cc\":%d,\"program_change\":%d,\"channel_pressure\":%d,\"pitch_bend14\":%d,\"poly_pressure\":%d,\"sysex\":%d},\"source_contract\":\"complete_existing_part_insert_after_frame_v1\",\"observation_phase\":\"original_post_submit_readback\",\"part_id\":\"%llx\",\"scope\":\"complete known-family rows from the existing independent post-submit Part frame; not a new read, current-state promise, nested NoteExpression census or receipt settlement\"}",read.count,counts[1],counts[2],counts[3],counts[4],counts[5],counts[6],counts[7],(unsigned long long)frame.partId);
}
static bool epiCaptureMusical(BridgeUnknown*,uintptr_t,const unsigned char*,EpiFrame&,const char**);
static bool epiMusicalSame(const EpiFrame&,const EpiFrame&);
static bool epiMusicalDelta(const EpiFrame&,const EpiFrame&,const uintptr_t*,int);
static bool epiExpectedMusicalObservation(const EpiFrame&,const char*);
static void emitEpiMusicalProof(FILE*,const EpiFrame&,const EpiFrame&,const uintptr_t*,int,bool);
static void emitEpiMusicalDiagnostics(FILE*,const EpiFrame&);
// Diagnostic projection only: remove exactly one terminal flag, before existing parsing.
static bool epiDiagnosticArgument(const char*argument,std::string&plain,bool insertion){
 plain=argument?argument:"";const std::string flag=":diagnostics=1";
 size_t at=insertion?plain.find(":events="):plain.size();
 if(at==std::string::npos||at<flag.size()||plain.compare(at-flag.size(),flag.size(),flag))return false;
 plain.erase(at-flag.size(),flag.size());return true;
}
static void emitEpiDiagnosticPair(FILE*f,const char*name,const EpiFrame&a,const EpiFrame&b){
 fputs(",\"musical_diagnostics\":{\"version\":1,\"stage\":",f);jsonString(f,name);
 fputs(",\"first\":",f);emitEpiMusicalDiagnostics(f,a);fputs(",\"second\":",f);emitEpiMusicalDiagnostics(f,b);fputc('}',f);
}


static std::vector<EpiExpectedEvent> epiExpected;static std::vector<uintptr_t> epiNewIds;
static bool epiCCDerivedDurationApplied=false;
#include "insert-effect-diagnostic.hpp"
struct EpiReceipt:EpiReceiptReferences<BridgeUnknown>{uint64_t serial=0,smfRequest=0;uintptr_t project=0,history=0,entry=0,previous=0,part=0;wchar_t label[256]={};bool valid=false,effectVerified=false,afterComplete=false,unowned=false,musicalDiagnostics=false;EpiFrame before,after;};
static EpiReceipt epiReceipt;static uint64_t epiSerial=0;static bool epiUnownedSubmission=false;
static void clearExistingPartInsertReceipt(){epiReceipt.smfRequest=0;epiReceipt.musicalDiagnostics=false;epiClearRetainedReceipt(epiReceipt);epiReceipt.entry=epiReceipt.previous=epiReceipt.project=epiReceipt.history=0;epiReceipt.before.content.complete=epiReceipt.after.content.complete=false;epiUnownedSubmission=false;}
static void existingPartInsertReceiptOnProjectIdentityChanged(uintptr_t freshProject){if(epiReceipt.valid&&epiReceipt.project!=freshProject)clearExistingPartInsertReceipt();}
static void existingPartInsertReceiptOnBridgeShutdown(){clearExistingPartInsertReceipt();}
// Project history profile independently checked against installed PE.
static bool epiHistoryProfile(void*h){void*vt=nullptr;auto base=(uintptr_t)GetModuleHandleW(nullptr);if(!nativePointerAt(h,0,&vt)||(uintptr_t)vt!=base+0x6649e50)return false;void*add=nullptr,*release=nullptr;if(!nativePointerAt(vt,8,&add)||!nativePointerAt(vt,16,&release)||(uintptr_t)add!=base+0x4a7a558||(uintptr_t)release!=base+0x4a7b1f8)return false;const uintptr_t rv[]={0x4a77820,0x4a77940,0x4a77a50,0x4a77a70};for(int i=0;i<4;++i){void*fn=nullptr;if(!nativePointerAt(vt,(i+5)*8,&fn)||(uintptr_t)fn!=base+rv[i])return false;}return true;}
static BridgeUnknown*epiRetainHistoryEntry(void*entry){if(!supportedHistoryEntry(entry))return nullptr;auto base=(uintptr_t)GetModuleHandleW(nullptr);void*vt=nullptr,*add=nullptr,*release=nullptr;if(!nativePointerAt(entry,0,&vt)||!nativePointerAt(vt,8,&add)||!nativePointerAt(vt,16,&release)||(uintptr_t)add!=base+0x39c19a0||(uintptr_t)release!=base+0x39c19c0)return nullptr;auto ref=(BridgeUnknown*)entry;ref->addRef();return ref;}
struct EpiHistoryReader{void*history;bool profile(){return epiHistoryProfile(history);}void*redo(){using Top=void*(*)(void*);return bridge_edit::redo<Top>(history);}bool supported(void*p){return supportedHistoryEntry(p);}bool label(void*p,const wchar_t*s,int state){return ownedHistoryLabel(p,s,state);}};
static bool epiOwnedRedo(void*h,uintptr_t own,const wchar_t*label){if(!h)return false;EpiHistoryReader reader{h};return epiOwnedRedoPolicy(reader,own,label);}

static bool epiTopologyWalk(BridgeUnknown*event,uintptr_t parent,int index,int depth,uintptr_t*ancestors,const unsigned char*host,std::vector<EpiTopologyRow>&rows){
 if(!event||depth>(int)bridge_ceiling::kNestingDepth||rows.size()>=bridge_ceiling::kProjectNodes)return false;   // build 44 (R25): was depth 8 / 4096 rows
 for(int i=0;i<depth;++i)if(ancestors[i]==(uintptr_t)event)return false;
 ancestors[depth]=(uintptr_t)event;void*vt=nullptr;if(!nativePointerAt(event,0,&vt))return false;
 rows.push_back({(uintptr_t)event,parent,(uintptr_t)vt,index});
 // Same project tree boundary as the formal Part resolver. Part payload is compared separately.
 if(midiPartConcreteRole(event,host))return true;
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
 auto it=slot<Iterator>(event,28)(event);if(!it)return true;MidiDynamicRef itLease(it);bool ok=true,ended=false;
 for(int i=0;(size_t)i<bridge_ceiling::kChildrenPerNode;++i){if(slot<End>(it,4)(it)){ended=true;break;}auto raw=slot<Next>(it,3)(it);BridgeUnknown*g=nullptr;
  if(!raw||raw->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();ok=false;break;}
  MidiDynamicRef childLease(g);bool child=epiTopologyWalk(g,(uintptr_t)event,i,depth+1,ancestors,host,rows);if(!child){ok=false;break;}
 }
 return ok&&ended;
}
static bool epiTopologyEqual(const std::vector<EpiTopologyRow>&a,const std::vector<EpiTopologyRow>&b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(a[i].id!=b[i].id||a[i].parent!=b[i].parent||a[i].vtable!=b[i].vtable||a[i].index!=b[i].index)return false;return true;}
static bool epiCapture(BridgeUnknown*project,uintptr_t part,const unsigned char*host,EpiFrame&frame,const char**error,bool musical=false)try{
 frame.musical.reset();
 if(!midiDynamicPartSnapshot(project,part,host,frame.content,error))return false;
 frame.childNativeStart.resize(frame.content.read.count);frame.childNativeLength.resize(frame.content.read.count);
 for(int i=0;i<frame.content.read.count;++i){const auto&r=frame.content.read.rows[i];if(r.eventId<0x20){*error="insert_child_native_identity_invalid";return false;}auto primary=(unsigned char*)(r.eventId-0x20);void*vt=nullptr,*getter=nullptr;
  if(!nativePointerAt(primary,0,&vt)||!nativePointerAt(vt,27*8,&getter)||getter!=host+0x1baea10||!readableNative(primary+0x58,8)){*error="insert_child_native_start_profile_mismatch";return false;}memcpy(&frame.childNativeStart[i],primary+0x58,8);frame.childNativeLength[i]=0;
  if(r.vtableMatchesNoteClass){if(!nativePointerAt(vt,29*8,&getter)||getter!=host+0x1bb29d0||!readableNative(primary+0xb8,8)){*error="insert_note_native_length_profile_mismatch";return false;}memcpy(&frame.childNativeLength[i],primary+0xb8,8);}
  if(!std::isfinite(frame.childNativeStart[i])||!std::isfinite(frame.childNativeLength[i])){*error="insert_child_native_time_nonfinite";return false;}
 }
 MidiNoteReadArgument select;select.hasPartId=true;select.partId=part;MidiCensusFind find;
 if(!midiNoteTimeResolve(project,select,find)){releaseMidiCensusFind(find);*error="insert_fresh_metadata_resolution_failed";return false;}
 unsigned char iid[16]={};BridgeUnknown*main=nullptr;bool ok=readableNative(host+0x7794438,16);if(ok)memcpy(iid,host+0x7794438,16);
 if(ok)ok=find.event->query(iid,(void**)&main)==OK&&main;
 void*vt=nullptr;ok=ok&&nativePointerAt(main,0,&vt)&&vt==host+0x5f3f960&&readableNative((unsigned char*)main+0x40,24);
 if(ok){memcpy(frame.partRaw,(unsigned char*)main+0x40,24);for(double value:frame.partRaw)if(!std::isfinite(value))ok=false;}if(main)main->release();releaseMidiCensusFind(find);
 if(!ok){*error="insert_part_native_metadata_unreadable";return false;}
 BridgeUnknown*root=nullptr;frame.topology.clear();uintptr_t ancestors[bridge_ceiling::kNestingDepth+2]={};
 ok=project->query(genericEventID,(void**)&root)==OK&&root;
 MidiDynamicRef rootLease(root);if(ok)ok=epiTopologyWalk(root,0,0,0,ancestors,host,frame.topology);
 if(!ok){*error="insert_project_track_part_topology_incomplete";return false;}return !musical||epiCaptureMusical(project,part,host,frame,error);
}catch(const std::bad_alloc&){frame.content.complete=false;*error="insert_frame_allocation_failed";return false;}catch(const std::length_error&){frame.content.complete=false;*error="insert_frame_size_unrepresentable";return false;}
static bool epiOldNativePayloadEqual(const EpiFrame&a,const EpiFrame&b){for(int i=0;i<a.content.read.count;++i){int j=midiDynamicIndex(b.content.read,a.content.read.rows[i].eventId);if(j<0|| compat_pins::compare(&a.childNativeStart[i],&b.childNativeStart[j],8)|| compat_pins::compare(&a.childNativeLength[i],&b.childNativeLength[j],8))return false;}return true;}
static bool epiFrameEqual(const EpiFrame&a,const EpiFrame&b){if(epiMusicalSame(a,b)&&! compat_pins::compare(a.partRaw,b.partRaw,sizeof(a.partRaw))&&epiTopologyEqual(a.topology,b.topology)&&ccEnvelopeEqual(a.content,b.content)&&epiOldNativePayloadEqual(a,b)){for(int i=0;i<a.content.read.count;++i)if(a.content.read.rows[i].eventId!=b.content.read.rows[i].eventId)return false;return true;}return false;}
static bool epiCaptureCurve(uintptr_t event,const unsigned char*host,CcEnvelopeContent&out){
 auto store=ccReadOpaqueStore(nullptr,ccEnvelopeRead,event-0x20,(uintptr_t)host);if(store.available&&!store.payload){out=CcEnvelopeContent{};out.eventId=event;out.kind=-1;return true;}auto shape=ccReadCurveShape(nullptr,ccEnvelopeRead,store.payload,(uintptr_t)host);if(!store.available||!shape.available)return false;
 out=CcEnvelopeContent{};out.eventId=event;if(shape.parameterNamesVerified){out.kind=1;out.xyw[0]=shape.x;out.xyw[1]=shape.y;out.xyw[2]=shape.w;}
 else if(shape.interpolatorVtable==(uintptr_t)host+0x6668380)out.kind=0;
 else if(shape.interpolatorVtable==(uintptr_t)host+0x66683c0)out.kind=2;
 return out.kind>=0;
}
static bool epiDetachedExpected(BridgeUnknown*generic,const ExistingPartInsertSpec&spec,BridgeUnknown*context,const unsigned char*host,EpiExpectedEvent&e){
 e=EpiExpectedEvent{};auto&r=e.row;r.eventId=(uintptr_t)generic;void*vt=nullptr;if(!nativePointerAt(generic,0,&vt))return false;r.vtableRaw=vt;r.vtableInHostImage=true;r.vtableRva=(uintptr_t)vt-(uintptr_t)host;
 using GetTime=double(*)(void*,void*);r.start=slot<GetTime>(generic,20)(generic,context);r.duration=slot<GetTime>(generic,22)(generic,context);r.timeRead=std::isfinite(r.start)&&std::isfinite(r.duration);if(!r.timeRead)return false;
 const char*why=nullptr;
 if(spec.kind==1){r.vtableMatchesNoteClass=vt==host+0x5f3bcc8;if(!r.vtableMatchesNoteClass||r.duration<=0)return false;r.valuesRead=midiNoteRawFields(generic,host,true,&r.pitch,&r.velocity,&r.velocityNormalized,&why);if(!r.valuesRead||r.pitch!=spec.number||r.velocity!=spec.value)return false;}
 else{r.isController=vt==host+0x5f3d448;if(!r.isController)return false;r.controllerValuesRead=midiControllerRawFields(generic,host,true,&r.controller,&r.controllerValue,&r.controllerNormalized,&why);if(!r.controllerValuesRead||r.controller!=spec.number||r.controllerValue!=spec.value)return false;e.hasCurve=true;if(!epiCaptureCurve(r.eventId,host,e.curve))return false;}
 return midiUnifiedEventExtraRead(r,host,e.extra) && (spec.key<0 || e.extra.channel==spec.key);
}

static bool midiNoteReleaseCommandBinary(const unsigned char*);
struct EpiHostBackend{
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);
 const unsigned char*host=(const unsigned char*)GetModuleHandleW(nullptr);BridgeUnknown*project=nullptr,*edit=nullptr,*previousRef=nullptr,*ownedEntryRef=nullptr,*partPrimary=nullptr;
 std::vector<BridgeUnknown*> factory,views;MidiCensusFind find;void*history=nullptr,*previous=nullptr,*top=nullptr;uintptr_t part=0;uint64_t request=0;wchar_t label[256]={};const char*readError=nullptr;
 bool qualifiedMusical=false;
 explicit EpiHostBackend(uint64_t id):request(id){}
 ~EpiHostBackend(){releaseDetachedViews();for(auto*p:factory)if(p)p->release();if(partPrimary)partPrimary->release();if(edit)edit->release();if(previousRef)previousRef->release();if(ownedEntryRef)ownedEntryRef->release();releaseMidiCensusFind(find);if(project)project->release();}
 bool same(){auto p=currentProjectOwned();const char*why=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&why)==history;if(p)p->release();return ok;}
 const char*open(const ExistingPartInsertRequest&r){
  qualifiedMusical=r.expectedObservation[0]!=0;
  // A PREVIOUS INSERT RECEIPT DOES NOT BLOCK A NEW INSERTION (removed 2026-10-25). Undo only succeeds while that insert owns the history top, so blocking the NEXT insertion never preserved anything; and once the after-frame is gone (any later edit to the Part) undo/retain/reconcile all refuse, which turned a stale flag into a wall that refused every further insertion until the host restarted. The per-call verification in undo()/retain()/reconcile() remains the real guard; the pending inventory keeps reporting the receipt as ADVICE.
  if(epiReceipt.smfRequest && !epiReceipt.effectVerified)
   return "unverified_midi_file_import_requires_scoped_resolution";
  if(epiSerial==~uint64_t(0))return "insert_receipt_serial_exhausted";
  if(!existingPartInsertNativeBinary(host)||!midiNoteTimeBinary(host)||!midiEventValueBinary(host)||!midiPartConcreteLayout(host)||!midiNoteRawLayout(host)||!midiControllerRawLayout(host))return "unsupported_existing_part_insert_binary";
  project=currentProjectOwned();if(!project)return "no_current_project";
  history=checkedProjectHistory(project,&readError);if(!history)return readError;if(!epiHistoryProfile(history))return "unsupported_insert_history_transition_profile";if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))))return "history_inhibited_or_grouped";takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
  previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous))return "unsupported_previous_history";void*vt=nullptr,*add=nullptr,*release=nullptr;if(!nativePointerAt(previous,0,&vt)||!nativePointerAt(vt,8,&add)||!nativePointerAt(vt,16,&release)||add!=host+0x39c19a0||release!=host+0x39c19c0)return "unsupported_previous_history_lifetime_profile";previousRef=(BridgeUnknown*)previous;previousRef->addRef();}
  MidiNoteReadArgument target;target.hasPartId=r.partId!=0;target.partId=r.partId;target.hasPartPath=true;target.partPathLength=r.pathCount;for(int i=0;i<r.pathCount;++i)target.partPath[i]=r.path[i];
  if(!midiNoteTimeResolve(project,target,find))return find.targetError?find.targetError:"explicit_part_not_resolved";part=(uintptr_t)find.event;
  auto cp=probeMidiTimeContext(find.partContext,host);if(cp.error)return cp.error;
  unsigned char iid[16]={};if(!readableNative(host+0x7794438,16))return "primary_iid_unreadable";memcpy(iid,host+0x7794438,16);
  if(find.event->query(iid,(void**)&partPrimary)!=OK||!partPrimary)return "part_primary_qi_failed";
  uintptr_t held=0;if(!cp.primary_id||!readableNative((void*)(cp.primary_id+0x28),8))return "child_context_held_role_unreadable";memcpy(&held,(void*)(cp.primary_id+0x28),8);
  if(held!=(uintptr_t)partPrimary||!cp.owner_id)return "fresh_child_context_not_for_selected_part";
  if(!epiCapture(project,part,host,epiBefore,&readError,qualifiedMusical))return readError;beforeComplete=true;
  if(qualifiedMusical&&!epiExpectedMusicalObservation(epiBefore,r.expectedObservation))return "musical_target_observation_changed_before_stage";
  if(epiBefore.content.read.count>INT_MAX-r.count)return "insert_event_count_unrepresentable";
  try{
   factory.resize(r.count);
   views.resize(r.count);
   epiExpected.assign(r.count,EpiExpectedEvent{});
   epiNewIds.assign(r.count,0);
  }catch(const std::bad_alloc&){return "native_insert_stage_allocation_failed";}
   catch(const std::length_error&){return "native_insert_stage_size_unrepresentable";}
  if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit)return "edit_aggregate_unavailable";
  void*vt=nullptr;using Mode=Result(*)(void*,int);if(!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host))return "owned_mode_zero_aggregate_required";
  swprintf_s(label,L"Codex existing Part insert %lu %llu %llu",GetCurrentProcessId(),request,(unsigned long long)++epiSerial);return nullptr;
 }
 const char*stage(int index,const ExistingPartInsertSpec&spec){
  static const unsigned char ccUID[16]={0x28,0xd5,0xfd,0xfd,0xac,0x39,0x21,0x47,0x8a,0xe5,0x61,0xe2,0xfc,0xf7,0xff,0x81};
  if(slot<Lookup>(liveBroker,3)(liveBroker,spec.kind==1?midiProbeNoteID:ccUID,(void**)&factory[index])!=OK||!factory[index])return "detached_event_factory_unavailable";
  auto typed=factory[index];void*vt=nullptr;if(!nativePointerAt(typed,0,&vt)||vt!=host+(spec.kind==1?0x5f3bdd0:0x5f3d550))return "detached_typed_event_profile_mismatch";
  if(typed->query(genericEventID,(void**)&views[index])!=OK||!views[index])return "detached_event_generic_qi_failed";
  if(midiNoteTimeRow(epiBefore.content.read,(uintptr_t)views[index]))return "factory_aliases_existing_target_event";
  for(int j=0;j<index;++j)if(views[j]==views[index])return "factory_reused_an_already_queued_event";
  using Set=Result(*)(void*,void*,int,void*);using Time=Result(*)(void*,void*,double,void*);using Add=Result(*)(void*,void*,void*);
  // Existing Note/CC typed slot5 has the same guarded setter. Null edit/context
  // initializes the detached object before Add; no second history transaction.
  if(spec.key>=0){
   void*channelFn=nullptr;
   if(spec.key>15||!midiEventChannelBinary(host)||!nativePointerAt(vt,5*8,&channelFn)||channelFn!=host+0x1bb19f0)return "detached_channel_setter_profile_mismatch";
   if(((Set)channelFn)(typed,nullptr,spec.key,nullptr)!=OK)return "detached_event_channel_init_rejected";
  }
  if(slot<Set>(typed,7)(typed,nullptr,spec.number,nullptr)!=OK||slot<Set>(typed,9)(typed,nullptr,spec.value,nullptr)!=OK)return "detached_event_value_init_rejected";
  if(slot<Time>(views[index],21)(views[index],find.partContext,spec.start,nullptr)!=OK)return "detached_event_start_init_rejected";
  if(spec.kind==1&&slot<Time>(views[index],23)(views[index],find.partContext,spec.duration,nullptr)!=OK)return "detached_note_length_init_rejected";
  // Initialize both canonical fields only on the new, detached Note.
  if(spec.kind==1 && spec.release>=0){
   void*genericTable=nullptr;
   auto*note=(unsigned char*)views[index]-0x20;
   if(spec.release>127 || !midiNoteReleaseCommandBinary(host) ||
      !nativePointerAt(views[index],0,&genericTable) || genericTable!=host+0x5f3bcc8 ||
      !readableNative(note,0xf0))return "detached_note_release_profile_mismatch";
   const double value=midiExpectedEncodedValue(spec.release);
   const auto byte=static_cast<unsigned char>(spec.release);
   memcpy(note+0xe8,&value,sizeof(value));
   memcpy(note+0x70,&byte,sizeof(byte));
  }
  // CC is a point: its length setter is NEVER invoked.
  if(!epiDetachedExpected(views[index],spec,find.partContext,host,epiExpected[index]))return "detached_native_canonical_or_payload_readback_incomplete";
  if(spec.kind==1 && spec.release>=0){
   const auto&extra=epiExpected[index].extra;
   if(extra.releaseVelocity!=spec.release || extra.releaseByte!=spec.release ||
      extra.releaseNorm!=midiExpectedEncodedValue(spec.release))return "detached_note_release_readback_failed";
  }
  if(!midiNoteTimeEditModeZero(edit,host))return "aggregate_mode_changed_before_add";
  if(slot<Add>(edit,5)(edit,find.partContext,typed)!=OK)return "existing_part_add_rejected";
  factory[index]=nullptr; // host insertion command owns the original factory reference
  return nullptr;
 }
 void releaseDetachedViews(){for(auto*&p:views)if(p){p->release();p=nullptr;}}
 bool precommit(){return epiCapture(project,part,host,epiQueued,&readError,qualifiedMusical)&&epiFrameEqual(epiBefore,epiQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous&&midiNoteTimeEditModeZero(edit,host);}
 bool takeRec=false;   // build 43: written during a recording take (content read-back, no own entry)
 bool takeOpen(){return takeRec;}
 bool unchangedAfter(){return epiFrameEqual(epiBefore,epiAfter);}
 void submit(){using Submit=void(*)(void*,void*,const wchar_t*);bridge_edit::submit(edit,project,label);}
 bool owned(){top=bridge_edit::top<Entry>(history);bool valid=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));if(!valid)return false;if(ownedEntryRef&&(void*)ownedEntryRef!=top)return false;if(!ownedEntryRef)ownedEntryRef=epiRetainHistoryEntry(top);return ownedEntryRef!=nullptr;}

 bool readAfter(){return same()&&epiCapture(project,part,host,epiAfter,&readError,qualifiedMusical);}
 bool effect()try{
  epiEffectDiagnostic={};epiCCDerivedDurationApplied=ccDerivedDurationProfile(host);
  if( compat_pins::compare(epiBefore.partRaw,epiAfter.partRaw,sizeof(epiBefore.partRaw))){epiEffectDiagnostic.domain="Part_raw_metadata";return false;}
  if(!epiTopologyEqual(epiBefore.topology,epiAfter.topology)){epiEffectDiagnostic.domain="project_track_Part_topology";return false;}
  if(!epiOldNativePayloadEqual(epiBefore,epiAfter)){epiEffectDiagnostic.domain="old_event_native_time_bits";return false;}
  bool ok=epiInsertionDelta(epiBefore.content,epiAfter.content,epiExpected.data(),currentCount,epiProjectionFrame.content,epiNewIds.data(),epiCCDerivedDurationApplied);
  if(ok&&!epiMusicalDelta(epiBefore,epiAfter,epiNewIds.data(),currentCount)){epiEffectDiagnostic.domain="Note_expression_or_musical_context";return false;}
  if(ok)epiEffectDiagnostic.domain="verified";else epiEffectDiagnostic=epiExplainDelta(epiBefore.content,epiAfter.content,epiExpected.data(),currentCount,epiCCDerivedDurationApplied);return ok;
 }catch(const std::bad_alloc&){readError="insert_delta_allocation_failed";return false;}catch(const std::length_error&){readError="insert_delta_size_unrepresentable";return false;}
 int currentCount=0;bool recoveryUndoCalled=false,beforeComplete=false;uintptr_t restoredUndoBoundary=0;
 bool recoverImmediately(){
  if(!owned())return false;recoveryUndoCalled=true;bool invoked=bridge_edit::step<Flag>(history,5);bool restored=invoked&&same()&&epiOwnedRedo(history,(uintptr_t)top,label)&&epiCapture(project,part,host,epiQueued,&readError,qualifiedMusical)&&epiFrameEqual(epiBefore,epiQueued);if(restored)restoredUndoBoundary=(uintptr_t)bridge_edit::top<Entry>(history);return restored;
 }
 uint64_t storeReceipt(bool verified,bool afterRead){
  clearExistingPartInsertReceipt();auto&r=epiReceipt;r.serial=epiSerial;r.project=(uintptr_t)project;r.history=(uintptr_t)history;r.entry=(uintptr_t)top;r.previous=(uintptr_t)previous;r.part=part;wcscpy_s(r.label,label);r.before=std::move(epiBefore);r.afterComplete=afterRead;if(afterRead)r.after=std::move(epiAfter);r.effectVerified=verified;
  // Keep identities alive across requests, including history-limit pruning.
  project->addRef();r.projectReference=project;auto manager=(BridgeUnknown*)history;manager->addRef();r.historyReference=manager;
  if(previousRef){r.previousReference=previousRef;previousRef=nullptr;}
  if(ownedEntryRef){r.entryReference=ownedEntryRef;ownedEntryRef=nullptr;}
  r.valid=true;return r.serial;
 }
 uint64_t rememberUnowned(){auto token=storeReceipt(false,false);epiUnownedSubmission=true;epiReceipt.unowned=true;return token;}
};
static void insertIntoExistingMidiPart(FILE*f,uint64_t requestId,const char*argument){
 std::string diagnosticPlain;bool diagnostics=epiDiagnosticArgument(argument,diagnosticPlain,true);if(diagnostics)argument=diagnosticPlain.c_str();

 epiEffectDiagnostic={};epiCCDerivedDurationApplied=false;
 ExistingPartInsertRequest r;const char*why=parseExistingPartInsertWire(argument,r);if(why){controlError(f,why);return;}
 if(diagnostics&&!r.expectedObservation[0]){controlError(f,"diagnostics_require_qualified_Note_observation");return;}
 EpiHostBackend b(requestId);b.currentCount=r.count;auto result=runExistingPartInsertCore(b,r);
 if(result.receipt)epiReceipt.musicalDiagnostics=diagnostics;
 bool undoAvailable=result.receipt&&result.owned&&epiReceipt.entryReference&&epiReceipt.afterComplete&&b.owned()&&(uintptr_t)b.top==epiReceipt.entry;
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"submit_count\":%d,\"queued_commands\":%d,\"precommit_unchanged\":%s,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"failed_effect_undo_restored_before\":%s,\"receipt_id\":%llu,\"undo_available\":%s,\"error\":",!result.error?"true":"false",result.submitted?"true":"false",result.submitted?1:0,result.queued,result.precommit?"true":"false",result.owned?"true":"false",result.effect?"true":"false",result.readback?"true":"false",result.restored?"true":"false",(unsigned long long)result.receipt,undoAvailable?"true":"false");jsonString(f,result.error);if(result.take)bridge_edit::takeReplyFields(f,result.effect,result.takeUnchanged,false);
 fprintf(f,",\"receipt_process_id\":%lu,\"recovery_receipt_preserved\":%s,\"failed_effect_recovery_attempted\":%s,\"failed_effect_native_undo_called\":%s",(unsigned long)GetCurrentProcessId(),result.receipt&&!result.effect?"true":"false",result.recoveryAttempted?"true":"false",b.recoveryUndoCalled?"true":"false");
 fputs(",\"project_root_token\":",f);if(b.project)fprintf(f,"\"%llx\"",(unsigned long long)(uintptr_t)b.project);else fputs("null,\"project_root_token_null_reason\":\"project_not_acquired\"",f);
 fputs(",\"part_id\":",f);if(b.part)fprintf(f,"\"%llx\"",(unsigned long long)b.part);else fputs("null,\"part_id_null_reason\":\"part_not_resolved\"",f);
 fputs(",\"before_event_count\":",f);if(b.beforeComplete)fprintf(f,"%d",result.receipt?epiReceipt.before.content.read.count:epiBefore.content.read.count);else fputs("null,\"before_event_count_null_reason\":\"complete_before_frame_unavailable\"",f);
 fputs(",\"after_submit_event_count\":",f);if(result.readback)fprintf(f,"%d",result.receipt&&epiReceipt.afterComplete?epiReceipt.after.content.read.count:epiAfter.content.read.count);else fputs("null,\"after_submit_event_count_null_reason\":\"complete_after_frame_unavailable\"",f);
 emitEpiKnownFamilyCensus(f,result.receipt&&epiReceipt.afterComplete?epiReceipt.after.content:epiAfter.content,!result.error&&result.submitted&&result.effect&&result.readback&&!result.restored);
 if(result.submitted)emitEpiEffectDiagnostic(f,result.queued,result.readback,result.receipt?epiReceipt.before.content:epiBefore.content,result.receipt&&epiReceipt.afterComplete?epiReceipt.after.content:epiAfter.content);
 emitEpiMusicalProof(f,result.receipt?epiReceipt.before:epiBefore,result.receipt&&epiReceipt.afterComplete?epiReceipt.after:epiAfter,epiNewIds.data(),r.count,result.effect);
 if(diagnostics)emitEpiDiagnosticPair(f,"write_before_after",result.receipt?epiReceipt.before:epiBefore,result.receipt&&epiReceipt.afterComplete?epiReceipt.after:epiAfter);
 fputs(",\"events\":[",f);for(int i=0;i<r.count&&i<result.queued;++i){if(i)fputc(',',f);const auto&s=r.events[i];const auto&e=epiExpected[i];fprintf(f,"{\"kind\":\"%s\",\"requested_start_seconds\":%.17g,\"native_canonical_start_seconds\":%.17g,\"start_delta\":%.17g,\"canonical_duration_seconds\":",s.kind==1?"note":"cc",s.start,e.row.start,e.row.start-s.start);if(s.kind==1)fprintf(f,"%.17g",e.row.duration);else fputs("null,\"duration_null_reason\":\"cc_point_has_no_length\"",f);if(result.effect)fprintf(f,",\"fresh_event_id\":\"%llx\"",(unsigned long long)epiNewIds[i]);else fputs(",\"fresh_event_id\":null,\"fresh_event_id_null_reason\":\"effect_not_verified\"",f);fputc('}',f);}fputs("],\"scope\":\"explicit_existing_part; no_track_or_part_creation; full_known_mixed_payload_and_CC_shape; no_selection_or_shared_copy_claim\",\"persistence_verified\":false}",f);
}
static void undoExistingMidiPartInsert(FILE*f,uint64_t receiptId,DWORD expectedPid){
 if(expectedPid!=GetCurrentProcessId()){controlError(f,"insert_receipt_process_id_mismatch");return;}
 auto&r=epiReceipt;if(!r.valid||r.serial!=receiptId){controlError(f,"current_insert_receipt_id_required");return;}
 if(r.unowned){controlError(f,"unowned_insert_cannot_be_undone_by_this_tool");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto p=currentProjectOwned();const char*why=nullptr;void*h=p?checkedProjectHistory(p,&why):nullptr;
 bool owns=p&&epiHistoryProfile(h)&&(uintptr_t)p==r.project&&(uintptr_t)h==r.history&&h&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&r.entryReference&&(uintptr_t)r.entryReference==r.entry&&supportedHistoryEntry((void*)r.entry)&&ownedHistoryLabel((void*)r.entry,r.label);
 if(!owns){if(p)p->release();controlError(f,"insert_receipt_not_current_owned_history_top");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);bool read=epiCapture(p,r.part,host,epiQueued,&why,static_cast<bool>(r.before.musical));
 if(!read||!r.afterComplete||!epiFrameEqual(r.after,epiQueued)){p->release();controlError(f,!read?"insert_undo_readback_temporarily_unavailable":!r.afterComplete?"insert_recovery_after_snapshot_unavailable_manual_reconcile_required":"insert_payload_changed_since_receipt");return;}
 bool invoked=bridge_edit::step<Flag>(h,5);auto current=currentProjectOwned();bool same=current==p;if(current)current->release();
 bool restored=invoked&&same&&epiOwnedRedo(h,r.entry,r.label)&&epiCapture(p,r.part,host,epiQueued,&why,static_cast<bool>(r.before.musical))&&epiFrameEqual(r.before,epiQueued);
 uintptr_t observedUndoBoundary=restored?(uintptr_t)bridge_edit::top<Entry>(h):0;
 fprintf(f,"\"ok\":%s,\"undo_called\":%s,\"restored_before_snapshot\":%s,\"native_undo_verified\":%s,\"observed_undo_boundary\":\"%llx\"}",restored?"true":"false",invoked?"true":"false",restored?"true":"false",restored?"true":"false",(unsigned long long)observedUndoBoundary);p->release();if(restored)clearExistingPartInsertReceipt();
}
static void retainExistingMidiPartInsert(FILE*f,uint64_t receiptId,DWORD expectedPid){
 if(expectedPid!=GetCurrentProcessId()){controlError(f,"insert_receipt_process_id_mismatch");return;}
 auto&r=epiReceipt;if(!r.valid||r.serial!=receiptId||!r.effectVerified||!r.afterComplete){controlError(f,"verified_insert_receipt_required_for_retain");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto p=currentProjectOwned();const char*why=nullptr;void*h=p?checkedProjectHistory(p,&why):nullptr;
 bool owned=p&&(uintptr_t)p==r.project&&(uintptr_t)h==r.history&&h&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(uintptr_t)bridge_edit::top<Entry>(h)==r.entry&&r.entryReference&&(uintptr_t)r.entryReference==r.entry&&supportedHistoryEntry((void*)r.entry)&&ownedHistoryLabel((void*)r.entry,r.label);
 bool verified=owned&&epiCapture(p,r.part,(const unsigned char*)GetModuleHandleW(nullptr),epiQueued,&why,static_cast<bool>(r.before.musical))&&epiFrameEqual(r.after,epiQueued);
 if(p)p->release();if(!verified){if(r.musicalDiagnostics){fputs("\"ok\":false,\"error\":\"insert_retain_context_or_payload_changed\"",f);emitEpiDiagnosticPair(f,"retain_receipt_after_current",r.after,epiQueued);fputc('}',f);}else controlError(f,"insert_retain_context_or_payload_changed");return;}
 fputs("\"ok\":true,\"retained_effect_verified\":true,\"owned_receipt_released\":true,\"history_undo_executed\":false,\"next_insert_allowed\":true,\"note\":\"native history remains; this tool relinquishes its receipt\"",f);
 fprintf(f,",\"undo_owner\":{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
  (unsigned long long)r.project,(unsigned long long)r.history,(unsigned long long)r.entry);
 emitRenameWideJson(f,r.label);fputc('}',f);
 if(r.musicalDiagnostics)emitEpiDiagnosticPair(f,"retain_receipt_after_current",r.after,epiQueued);
 clearExistingPartInsertReceipt();fputc('}',f);
}
// Read-only reconciliation: clears a failed receipt ONLY if a fresh complete
// frame is exactly restored and a fresh history boundary proves restoration. Never pops.
static void reconcileExistingMidiPartInsert(FILE*f,uint64_t receiptId,DWORD expectedPid){
 if(expectedPid!=GetCurrentProcessId()){controlError(f,"insert_receipt_process_id_mismatch");return;}
 auto&r=epiReceipt;if(!r.valid||r.serial!=receiptId){controlError(f,"current_insert_receipt_id_required");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto p=currentProjectOwned();const char*why=nullptr;void*h=p?checkedProjectHistory(p,&why):nullptr;
 bool baseline=p&&(uintptr_t)p==r.project&&h&&(uintptr_t)h==r.history&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&(((uintptr_t)bridge_edit::top<Entry>(h)==r.previous&&(!r.previous||(r.previousReference&&(uintptr_t)r.previousReference==r.previous&&supportedHistoryEntry(r.previousReference))))||(!r.unowned&&r.entryReference&&(uintptr_t)r.entryReference==r.entry&&epiOwnedRedo(h,r.entry,r.label)))&&epiCapture(p,r.part,(const unsigned char*)GetModuleHandleW(nullptr),epiQueued,&why,static_cast<bool>(r.before.musical))&&epiFrameEqual(r.before,epiQueued);
 if(p)p->release();if(!baseline){controlError(f,"insert_reconcile_requires_exact_before_and_verified_history_boundary");return;}
 clearExistingPartInsertReceipt();fputs("\"ok\":true,\"read_only\":true,\"native_undo_called\":false,\"before_snapshot_and_history_verified\":true,\"receipt_reconciled\":true,\"next_insert_allowed\":true}",f);
}
static void undoExistingMidiPartInsertWire(FILE*f,const char*argument){
 if(epiReceipt.smfRequest){controlError(f,"use_scoped_midi_file_import_receipt_control");return;}
 uint64_t receipt=0;uint32_t pid=0;if(!parseExistingPartReceiptWire(argument,receipt,pid)){controlError(f,"invalid_insert_receipt_wire");return;}undoExistingMidiPartInsert(f,receipt,pid);}
static void retainExistingMidiPartInsertWire(FILE*f,const char*argument){
 if(epiReceipt.smfRequest){controlError(f,"use_scoped_midi_file_import_receipt_control");return;}
 uint64_t receipt=0;uint32_t pid=0;if(!parseExistingPartReceiptWire(argument,receipt,pid)){controlError(f,"invalid_insert_receipt_wire");return;}retainExistingMidiPartInsert(f,receipt,pid);}
static void reconcileExistingMidiPartInsertWire(FILE*f,const char*argument){
 if(epiReceipt.smfRequest){controlError(f,"use_scoped_midi_file_import_receipt_control");return;}
 uint64_t receipt=0;uint32_t pid=0;if(!parseExistingPartReceiptWire(argument,receipt,pid)){controlError(f,"invalid_insert_receipt_wire");return;}reconcileExistingMidiPartInsert(f,receipt,pid);}
