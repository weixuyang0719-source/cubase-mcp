#pragma once
#include "bridge-edit-ambient.hpp"
#include "family-detached-factory-pins.hpp"
// Thin family adapter over the existing insertion transaction and receipt lifetime.
namespace family_existing_insert {
struct Request{ExistingPartInsertRequest insert;midi_family_batch::Request scope;std::vector<NativeTimeRoundtrip> plans;bool exclusive=false;};
static bool parse(const char*arg,Request&r,const char**error){
 auto fail=[&](const char*e){*error=e;return false;};
 /*build 47 (item c): was >7000*/if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes)return fail("bounded_family_insert_wire_required");
 std::string text=arg;
 const std::string exclusive=":shared_content_policy=exclusive_part:time_policy=native_projected_exact:events=";
 const std::string linked=":shared_content_policy=allow_linked_parts:time_policy=native_projected_exact:events=";
 r.exclusive=text.find(exclusive)!=text.npos;
 const auto&marker=r.exclusive?exclusive:linked;
 const auto at=text.find(marker);
 if(at==text.npos||text.find(marker,at+1)!=text.npos)
  return fail("explicit_shared_and_native_projected_creation_policies_required");
 auto scope=text.substr(0,at);
 if(r.exclusive){
  const std::string key=":expected_observation_sha256=";
  const auto digestAt=scope.find(key);
  if(digestAt==scope.npos)return fail("exclusive_part_observation_sha256_required");
  const auto digest=scope.substr(digestAt+key.size());
  if(digest.size()!=64)return fail("invalid_exclusive_part_observation_sha256");
  for(char c:digest)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))
   return fail("invalid_exclusive_part_observation_sha256");
  memcpy(r.insert.expectedObservation,digest.data(),digest.size());
  scope.resize(digestAt);
 }
 if(!midi_family_batch::parse(scope.c_str(),r.scope,false,error))return false;auto&i=r.insert;i.partId=r.scope.part.partId;i.pathCount=r.scope.part.partPathLength;for(int j=0;j<i.pathCount;++j)i.path[j]=r.scope.part.partPath[j];auto rows=epiSplit(text.substr(at+marker.size()),';');if(rows.empty()||rows.size()>size_t(bridge_ceiling::kRequestItems))return fail("family_insert_count_1_to_memory_safety_ceiling_required");i.count=(int)rows.size();i.events.resize(rows.size());
 for(int j=0;j<i.count;++j){auto f=epiSplit(rows[j],',');auto&t=i.events[j];if(f[0]=="c"){if(f.size()!=5||!epiInt(f[1],t.key)||t.key>15||!epiInt(f[2],t.number)||t.number>127||!epiInt(f[3],t.value)||t.value>127||!epiDouble(f[4],t.start)||t.start< -1000000||t.start>1000000)return fail("CC_raw_channel_controller_value_and_project_seconds_required");t.kind=2;continue;}if(f[0]=="s"){if(f.size()!=3||!epiDouble(f[1],t.start)||t.start< -1000000||t.start>1000000||!sysexMessageHex(f[2],t.sysex))return fail("SysEx_positive_length_packet_and_project_seconds_required");t.kind=MidiUnifiedSysex;continue;}if(f.size()!=(f[0]=="y"?5:4))return fail("family_channel_value_projectSeconds_or_poly_key_required");t.kind=f[0]=="p"?MidiUnifiedProgram:f[0]=="a"?MidiUnifiedPressure:f[0]=="b"?MidiUnifiedPitchBend:f[0]=="y"?MidiUnifiedPolyPressure:0;if(t.kind==MidiUnifiedPolyPressure){if(!epiInt(f[2],t.key)||t.key>127)return fail("poly_key0_to127_required");f.erase(f.begin()+2);}if(!t.kind||!epiInt(f[1],t.number)||t.number>15||!epiInt(f[2],t.value)||t.value>(t.kind==MidiUnifiedPitchBend?16383:127)||!epiDouble(f[3],t.start)||t.start< -1000000||t.start>1000000)return fail("known_family_channel0to15_value_domain_and_bounded_finite_time_required");}
 return true;
}
struct Backend:EpiHostBackend{
 Request&r;DynamicPartProtectionFrame nativeAfter;explicit Backend(uint64_t id,Request&q):EpiHostBackend(id),r(q){}
  bool exclusiveFrame(const EpiFrame&frame)const{
   if(!frame.musical||!frame.musical->complete||frame.musical->aliases!=1)return false;
   // The original digest's traversal treats a missing iterator as a leaf.
   // Independently require the complete typed track/Part directory and agreement.
   std::vector<uintptr_t> formal;
   if(!captureConcreteMidiPartDirectory(project,host,formal)||
      std::find(formal.begin(),formal.end(),part)==formal.end())return false;
   const auto partVtable=(uintptr_t)host+0x5f3fd10;
   auto isPart=[&](const EpiTopologyRow&row){return row.vtable==partVtable;};
   if(static_cast<size_t>(std::count_if(frame.topology.begin(),frame.topology.end(),isPart))!=formal.size())
    return false;
   for(auto id:formal){
    auto matches=[&](const EpiTopologyRow&row){return isPart(row)&&row.id==id;};
    if(std::count_if(frame.topology.begin(),frame.topology.end(),matches)!=1)return false;
   }
   return true;
  }
 const char*open(const ExistingPartInsertRequest&q){
  if(r.scope.pid!=GetCurrentProcessId())return "fresh_family_insert_PID_required";auto*p=currentProjectOwned();bool root=p&&(uintptr_t)p==r.scope.root;if(p)p->release();if(!root)return "fresh_family_insert_root_required";if(!familyDetachedFactoryBinary(host))return "exact_original_family_factory_binary_required";
  auto*e=EpiHostBackend::open(q);if(e)return e;
  try{r.plans.resize(q.count);}
  catch(const std::bad_alloc&){return "native_insert_time_plan_allocation_failed";}
  catch(const std::length_error&){return "native_insert_time_plan_size_unrepresentable";}
  if(r.exclusive&&!exclusiveFrame(epiBefore))return "exclusive_part_alias_scope_unverified";
  // Reuse the dynamic full-Part geometry capture; helper grouping does not bound existing content.
  auto c=probeMidiTimeContext(find.partContext,host);if(c.error)return c.error;
  for(int j=0;j<q.count;++j){auto&v=r.plans[j];v=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,c.primary_id,(uintptr_t)host,timeSnapshotCandidateImageSize(host),q.event(j).start,nativeTimeVerifiedCalls((uintptr_t)host));if(!v.available||!std::isfinite(v.contextLocalNative)||native_time_endpoint::bits(v.native)!=native_time_endpoint::bits(v.secondNative))return v.error?v.error:"idempotent_family_creation_projection_required";}
  return nullptr;
 }
 const char*stage(int index,const ExistingPartInsertSpec&spec){
  if(spec.kind==MidiUnifiedNote || spec.kind==MidiUnifiedCC){
   auto prepared=spec;
   prepared.start=r.plans[index].seconds;
   if(auto error=EpiHostBackend::stage(index,prepared))return error;
   const auto&extra=epiExpected[index].extra;
   if(extra.kind!=spec.kind || extra.channel!=spec.key)return "detached_note_or_CC_channel_readback_failed";
   const auto*raw=(char*)views[index]-0x20+0x58;
   double native=0;
   if(!readableNative(raw,sizeof(native)))return "detached_note_or_CC_native_start_unreadable";
   memcpy(&native,raw,sizeof(native));
   if(native_time_endpoint::bits(native)!=native_time_endpoint::bits(r.plans[index].contextLocalNative))
    return "detached_note_or_CC_native_projection_mismatch";
   return nullptr;
  }
  using Factory=BridgeUnknown*(*)();using Set=Result(*)(void*,void*,int,void*);using Time=Result(*)(void*,void*,double,void*);using Add=Result(*)(void*,void*,void*);
  size_t fn=spec.kind==MidiUnifiedSysex?0x1bbcf50:spec.kind==MidiUnifiedPolyPressure?0x1bbcee0:spec.kind==MidiUnifiedProgram?0x1bbcf20:spec.kind==MidiUnifiedPressure?0x1bbcdd0:0x1bbcea0;size_t primaryVT=spec.kind==MidiUnifiedSysex?0x5f3dbf8:spec.kind==MidiUnifiedPolyPressure?0x5f3bf38:spec.kind==MidiUnifiedProgram?0x5f3cab8:spec.kind==MidiUnifiedPressure?0x5f3c4f8:0x5f3d638;
  BridgeUnknown*created=((Factory)(host+fn))();if(!created)return "family_detached_factory_failed";void*vt=nullptr;if(!nativePointerAt(created,0,&vt)||vt!=host+primaryVT){return "family_factory_returned_unrecognized_primary_preserved_unknown";} // Exact source factory makes this branch a binary contradiction; never call arbitrary release slots.
  unsigned char iid[16];memcpy(iid,host+0x75f8ba0,16);bool qi=created->query(genericEventID,(void**)&views[index])==OK&&views[index]&&created->query(iid,(void**)&factory[index])==OK&&factory[index];created->release();if(!qi)return "family_detached_QI_failed";auto*typed=factory[index];auto*g=views[index];
  MidiFamilyReadFields fields;if(spec.kind==MidiUnifiedSysex){auto s=sysexNativeCapture((uintptr_t)g,host);if(!s.available||(uintptr_t)typed!=(uintptr_t)g+0x20||!nativePointerAt(typed,0,&vt)||vt!=host+0x5f3e0d0)return "exact_detached_SysEx_interfaces_required";}else if(!midiFamilyReadCandidate(g,host,fields)||fields.statusBase!=(spec.kind==MidiUnifiedPolyPressure?0xa0:spec.kind==MidiUnifiedProgram?0xc0:spec.kind==MidiUnifiedPressure?0xd0:0xe0)||(uintptr_t)typed!=(uintptr_t)g+0x20||!nativePointerAt(typed,0,&vt)||vt!=host+midi_family_fields::typedVT(spec.kind))return "exact_detached_family_interfaces_required";
  if(midiNoteTimeRow(epiBefore.content.read,(uintptr_t)g))return "family_factory_aliases_existing_event";for(int j=0;j<index;++j)if(g==views[j])return "family_factory_aliases_queued_event";
  if(spec.kind!=MidiUnifiedSysex&&slot<Set>(typed,5)(typed,nullptr,spec.number,nullptr)!=OK)return "detached_family_channel_init_failed";
  if(spec.kind==MidiUnifiedSysex){using Payload=bool(*)(void*,const unsigned char*,int);auto*data=(unsigned char*)g+0x78;void*dv=nullptr,*sf=nullptr;if(!nativePointerAt(data,0,&dv)||dv!=host+0x5f3e160||!nativePointerAt(dv,4*8,&sf)||sf!=host+0x1bb5ea0||!((Payload)sf)(data,spec.sysex.data(),(int)spec.sysex.size()))return "detached_SysEx_positive_length_payload_init_failed";}else if(spec.kind==MidiUnifiedPolyPressure){if(slot<Set>(typed,7)(typed,nullptr,spec.key,nullptr)!=OK||slot<Set>(typed,9)(typed,nullptr,spec.value,nullptr)!=OK)return "detached_poly_key_pressure_init_failed";}
  else if(spec.kind==MidiUnifiedProgram){if(slot<Set>(typed,7)(typed,nullptr,spec.value,nullptr)!=OK)return "detached_program_init_failed";}
  else if(spec.kind==MidiUnifiedPressure){if(slot<Set>(typed,9)(typed,nullptr,spec.value,nullptr)!=OK)return "detached_pressure_init_failed";}
  else{ // Original property setter kind5 writes only the newly factory-owned detached payload.
   auto*main=(unsigned char*)((uintptr_t)g-0x20);void*pv=nullptr,*setter=nullptr;if(!nativePointerAt(main,0x48,&pv)||pv!=host+0x5f3db70||!nativePointerAt(pv,16,&setter)||setter!=host+0x1baf690)return "detached_PB_property_profile_required";double value=midiPitchBend14Normalized(spec.value);using Property=void(*)(void*,int,const double*);((Property)setter)(main+0x48,5,&value);
  }
  if(slot<Time>(g,21)(g,find.partContext,r.plans[index].seconds,nullptr)!=OK)return "detached_family_original_start_init_failed";
  auto&e=epiExpected[index];e=EpiExpectedEvent{};auto&row=e.row;row.eventId=(uintptr_t)g;nativePointerAt(g,0,&row.vtableRaw);row.vtableInHostImage=true;row.vtableRva=(uintptr_t)row.vtableRaw-(uintptr_t)host;using Get=double(*)(void*,void*);row.start=slot<Get>(g,20)(g,find.partContext);row.duration=slot<Get>(g,22)(g,find.partContext);row.timeRead=std::isfinite(row.start)&&std::isfinite(row.duration);
  if(!row.timeRead||row.start!=r.plans[index].seconds||!midiUnifiedEventExtraRead(row,host,e.extra)||(spec.kind==MidiUnifiedSysex?e.extra.sysex!=spec.sysex:(!midi_family_batch::valueMatches(e.extra,spec.kind,spec.value)||e.extra.channel!=spec.number))||(spec.kind==MidiUnifiedPolyPressure&&e.extra.typedWord!=spec.key))return "detached_family_exact_canonical_payload_readback_failed";
  if(spec.kind!=MidiUnifiedSysex){e.hasCurve=true;if(!epiCaptureCurve((uintptr_t)g,host,e.curve))return "detached_family_curve_snapshot_required";}
  double native=0;if(!readableNative((char*)g-0x20+0x58,8))return "detached_family_native_start_unreadable";memcpy(&native,(char*)g-0x20+0x58,8);if(native_time_endpoint::bits(native)!=native_time_endpoint::bits(r.plans[index].contextLocalNative))return "detached_family_native_start_projection_mismatch";
  if(!midiNoteTimeEditModeZero(edit,host)||slot<Add>(edit,5)(edit,find.partContext,typed)!=OK)return "family_existing_Part_Add_failed";factory[index]=nullptr;return nullptr;
 }
  bool precommit(){
   if(!EpiHostBackend::precommit())return false;
   if(!r.exclusive)return true;
   return exclusiveFrame(epiQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&
    bridge_edit::top<Entry>(history)==previous&&midiNoteTimeEditModeZero(edit,host);
  }
 bool effect()try{
  if( compat_pins::compare(epiBefore.partRaw,epiAfter.partRaw,sizeof(epiBefore.partRaw))||!epiTopologyEqual(epiBefore.topology,epiAfter.topology)||!epiOldNativePayloadEqual(epiBefore,epiAfter)||!captureDynamicPartProtection(project,part,host,nativeAfter)||!verifyFamilyDerivedDurations(nativeAfter,host)||!midiUnifiedEqual(nativeAfter.all,epiAfter.content))return false;
  int newCurveCount=0, newNoteCount=0;
  for(int k=0;k<currentCount;++k){
   newCurveCount+=epiExpected[k].hasCurve;
   newNoteCount+=epiExpected[k].row.vtableMatchesNoteClass;
  }
  auto&b=epiBefore.content;auto&a=epiAfter.content;if(!b.complete||!a.complete||a.read.count!=b.read.count+currentCount||a.extraCount!=a.read.count||a.curveCount!=b.curveCount+newCurveCount||a.read.notes!=b.read.notes+newNoteCount||a.read.otherChildren!=b.read.otherChildren+currentCount-newNoteCount||a.partId!=b.partId||a.partStart!=b.partStart||a.partDuration!=b.partDuration)return false;
  auto&projection=epiProjectionFrame.content;projection=b;int last=-1;for(int j=0;j<b.read.count;++j){auto*row=midiNoteTimeRow(a.read,b.read.rows[j].eventId);auto*x=midiUnifiedExtra(a,b.read.rows[j].eventId);if(!row||!x||(int)(row-&a.read.rows[0])<=last)return false;last=(int)(row-&a.read.rows[0]);projection.read.rows[j]=*row;projection.extra[j]=*x;}
  for(int j=0;j<b.curveCount;++j){auto*c=ccEnvelopeFind(a,b.curves[j].eventId);if(!c)return false;projection.curves[j]=*c;}
  if(!familyNormalizeDerivedProjection(b,projection,nativeAfter,host)||!ccNormalizeDerivedDurationProjection(b,projection,ccDerivedDurationProfile(host))||!ccEnvelopeEqual(b,projection))return false;
  /*build 48: id->index maps (last match, as the old scans) instead of two linear scans per added event (O(n*m))*/std::unordered_map<uintptr_t,int> expectedAt,nativeAt;expectedAt.reserve(size_t(currentCount));nativeAt.reserve(size_t(nativeAfter.all.read.count));for(int n=0;n<currentCount;++n)expectedAt[epiExpected[n].row.eventId]=n;for(int n=0;n<nativeAfter.all.read.count;++n)nativeAt[nativeAfter.all.read.rows[n].eventId]=n;int added=0;for(int j=0;j<a.read.count;++j){auto&row=a.read.rows[j];if(midiNoteTimeRow(b.read,row.eventId))continue;auto*x=midiUnifiedExtra(a,row.eventId);if(!x)return false;int k=-1;{auto e=expectedAt.find(row.eventId);if(e!=expectedAt.end())k=e->second;}if(k<0)return false;int nativeIndex=-1;{auto e=nativeAt.find(row.eventId);if(e!=nativeAt.end())nativeIndex=e->second;}if(nativeIndex<0||native_time_endpoint::bits(nativeAfter.childNativeStart[nativeIndex])!=native_time_endpoint::bits(r.plans[k].contextLocalNative))return false;auto copy=row;if(!row.vtableMatchesNoteClass)copy.duration=epiExpected[k].row.duration;if(!epiNewPayloadEqual(epiExpected[k],copy,*x,ccEnvelopeFind(a,row.eventId),false))return false;epiNewIds[k]=row.eventId;++added;}
  return added==currentCount&&(!r.exclusive||
   (epiMusicalDelta(epiBefore,epiAfter,epiNewIds.data(),currentCount)&&exclusiveFrame(epiAfter)&&same()&&
    !bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==top));
 }catch(const std::bad_alloc&){readError="family_delta_allocation_failed";return false;}catch(const std::length_error&){readError="family_delta_size_unrepresentable";return false;}
};
static void insert(FILE*f,uint64_t requestId,const char*arg){Request r;for(auto&id:epiNewIds)id=0;const char*error=nullptr;if(!parse(arg,r,&error)){controlError(f,error);return;}Backend b(requestId,r);b.currentCount=r.insert.count;auto result=runExistingPartInsertPreparedCore(b,r.insert);
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"submit_count\":%d,\"queued_commands\":%d,\"precommit_unchanged\":%s,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"failed_effect_undo_restored_before\":%s,\"receipt_id\":%llu,\"receipt_process_id\":%lu,\"undo_available\":%s,\"new_event_ids\":[",!result.error?"true":"false",result.submitted?"true":"false",result.submitted?1:0,result.queued,result.precommit?"true":"false",result.owned?"true":"false",result.effect?"true":"false",result.readback?"true":"false",result.restored?"true":"false",(unsigned long long)result.receipt,GetCurrentProcessId(),result.receipt&&result.owned&&epiReceipt.afterComplete?"true":"false");if(result.effect)for(int j=0;j<r.insert.count;++j)fprintf(f,"%s\"%llx\"",j?",":"",(unsigned long long)epiNewIds[j]);fputs("],\"accepted_positions\":[",f);for(int j=0;j<r.insert.count;++j){if(j)fputc(',',f);emitNativeTimeRoundtrip(f,r.plans[j]);}fputs("],\"existing_insert_receipt_controls_reused\":true,\"selection_setter_called\":false,\"creation_target_scope\":\"existing_Part_only\",\"new_Track_or_Part_created\":false,\"error\":",f);jsonString(f,result.error);if(result.take)bridge_edit::takeReplyFields(f,result.effect,result.takeUnchanged,false);
 fprintf(f,",\"shared_content_policy\":\"%s\",\"exclusive_part_verified\":%s,\"project_root_token\":",
  r.exclusive?"exclusive_part":"allow_linked_parts",r.exclusive&&result.effect&&result.owned?"true":"false");
 if(b.project)fprintf(f,"\"%llx\"",(unsigned long long)(uintptr_t)b.project);else fputs("null",f);
 fputs(",\"part_id\":",f);
 if(b.part)fprintf(f,"\"%llx\"",(unsigned long long)b.part);else fputs("null",f);
 fputs(",\"expected_observation_sha256\":",f);
 if(r.exclusive)jsonString(f,r.insert.expectedObservation);else fputs("null",f);
 emitEpiKnownFamilyCensus(f,result.receipt&&epiReceipt.afterComplete?epiReceipt.after.content:epiAfter.content,!result.error&&result.submitted&&result.effect&&result.readback&&!result.restored);fputc('}',f);
}
}
