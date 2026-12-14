#include "bridge-edit-ambient.hpp"
#include <functional>
#include "automation_point_row_collector.hpp"
#include "automation_point_transaction_core.hpp"
#include "automation_point_native_binary.hpp"
static bool automationSecondsContextQualified(BridgeUnknown*,BridgeUnknown*,uintptr_t);
static std::string automationSecondsContextKey(BridgeUnknown*,uintptr_t);
static bool automationSecondsPendingClear();
// Depends on frozen V3 owner/collection resolver, V5 converter, existing native history helpers.
static void apxReleaseRefs(std::vector<BridgeUnknown*>&v){for(auto*p:v)if(p)p->release();v.clear();}
struct ApxContext{
 BridgeUnknown*canonical=nullptr,*collection=nullptr,*lane=nullptr,*rootContext=nullptr,*context=nullptr;int key=-1;uintptr_t image=0;std::string secondsKey;
 std::string secondsKeyNow(){auto time=context?automationSecondsContextKey(context,image):std::string{};if(time.empty())return {};char ownerLane[33];snprintf(ownerLane,sizeof(ownerLane),"%016llx%016llx",(unsigned long long)(uintptr_t)canonical,(unsigned long long)(uintptr_t)lane);return time+ownerLane;}
 bool secondsSame(){return context&&secondsKey==secondsKeyNow();}
 void clear(){if(context)context->release();if(rootContext)rootContext->release();if(lane)lane->release();if(collection)collection->release();if(canonical)canonical->release();context=rootContext=lane=collection=canonical=nullptr;}
 ~ApxContext(){clear();}
 const char*resolve(BridgeUnknown*project,BridgeUnknown*owner,uintptr_t base){
  if(!project||!owner||!automationLaneProfileVerified()||!apxPointNativeBinary((const unsigned char*)base))return "automation_owner_context_invalid";
  if(owner->query(unknownID,(void**)&canonical)!=OK||!canonical)return "automation_owner_canonical_unavailable";
  BridgeUnknown*g=nullptr;if(project->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();return "automation_project_generic_unavailable";}
  AutomationNativeOwnerSearchV2 scan;scan.targetCanonical=canonical;automationWalkNativeOwnersV2(g,0,base,scan);g->release();
  if(scan.failed||scan.truncated||!scan.collection||scan.matches!=1)return "automation_native_owner_collection_not_resolved";
  collection=scan.collection;scan.collection=nullptr;auto selected=automationFindOwnerKeyV2(owner,"Volume",base);if(!selected.matched||selected.duplicate)return "automation_unique_formal_volume_key_required";key=selected.key;
  if(!automationMethodRvaV2(owner,12,base,automation1530::ownerIdentifier))return "automation_owner_identifier_profile_mismatch";
  using Identifier=const char*(*)(void*);auto borrowed=slot<Identifier>(owner,12)(owner);char id[1024]={};bool valid=false;
  if(borrowed)for(unsigned i=0;i<sizeof(id);++i){if(!readableNative(borrowed+i,1))break;id[i]=borrowed[i];if(!id[i]){valid=i>0;break;}}
  if(!valid)return "automation_owner_identifier_invalid";
  AutomationNativePairV2 pair;pair.profile=true;pair.collection=collection;collection->addRef();lane=automationLookupExistingLaneV2(pair,"",key,base);if(!lane)return "automation_existing_volume_lane_required";
  BridgeUnknown*laneView=nullptr;bool role=lane->query(automationLaneIID,(void**)&laneView)==OK&&laneView&&automationLaneExactRole(lane,laneView);if(laneView)laneView->release();if(!role)return "automation_lane_role_mismatch";
  using Get=BridgeUnknown*(*)(void*,void*);rootContext=slot<Get>(project,16)(project,nullptr);if(rootContext)context=slot<Get>(rootContext,3)(rootContext,lane);if(context){image=base;secondsKey=secondsKeyNow();}return context?nullptr:"automation_lane_time_context_unavailable";
 }
};
static bool apxMemoryRead(void*,uintptr_t at,void*out,size_t n){if(!at||!out||!readableNative((void*)at,n))return false;memcpy(out,(void*)at,n);return true;}
static bool apxPointRole(BridgeUnknown*g,BridgeUnknown*t,uintptr_t base){void*gv=nullptr,*tv=nullptr,*pv=nullptr;return g&&t&&(uintptr_t)t==(uintptr_t)g+0x30&&nativePointerAt(g,0,&gv)&&(uintptr_t)gv==base+0x6002bd8&&nativePointerAt(t,0,&tv)&&(uintptr_t)tv==base+0x6002d38&&nativePointerAt((char*)g-0x20,0,&pv)&&(uintptr_t)pv==base+0x6002838&&automationMethodRvaV2(t,3,base,automation1530::pointGet)&&automationMethodRvaV2(t,4,base,automation1530::pointSet)&&automationMethodRvaV2(g,21,base,automation1530::pointTime);}
static bool apxReadPoint(BridgeUnknown*g,BridgeUnknown*context,uintptr_t base,ApxRow&row){
 BridgeUnknown*t=nullptr;if(g->query(automationPointFloatIID,(void**)&t)!=OK||!t){if(t)t->release();return false;}bool ok=apxPointRole(g,t,base);if(ok){row.id=(uintptr_t)g;row.value=slot<float(*)(void*)>(t,3)(t);row.time=slot<double(*)(void*,void*)>(g,20)(g,context);ok=std::isfinite(row.value)&&std::isfinite(row.time);}
 uintptr_t primary=(uintptr_t)g-0x20,vt=0,payload=0;
 if(ok)ok=apxMemoryRead(nullptr,primary+0x30,&row.flags,4)&&apxMemoryRead(nullptr,primary+0x28,&row.propertyStore,8)&&apxMemoryRead(nullptr,primary+0x40,&vt,8)&&vt==base+0x6002ce0&&apxMemoryRead(nullptr,primary+0x48,&payload,8);
 if(ok&&payload){auto shape=ccReadCurveShape(nullptr,apxMemoryRead,payload,base);ok=shape.available;if(ok){row.shape=shape.parameterNamesVerified?2:1;memcpy(&row.shapeVT,shape.ownerBytes,8);row.interpolatorVT=shape.interpolatorVtable;if(shape.parameterNamesVerified){row.xyw[0]=shape.x;row.xyw[1]=shape.y;row.xyw[2]=shape.w;}}}
 t->release();return ok;
}
// Own the iterator for this one synchronous capture; never retain it across callbacks.
template<class Validate>static bool apxCollectPointRows(BridgeUnknown*iterator,BridgeUnknown*context,uintptr_t base,std::vector<ApxRow>&rows,std::vector<BridgeUnknown*>*held,Validate validate,const char**why){
 std::unique_ptr<BridgeUnknown,void(*)(BridgeUnknown*)>owned(iterator,[](BridgeUnknown*p){if(p)p->release();});
 auto next=[&](BridgeUnknown*&point){if(slot<bool(*)(void*)>(iterator,4)(iterator))return 0;auto raw=slot<BridgeUnknown*(*)(void*)>(iterator,3)(iterator);if(!raw||raw->query(genericEventID,(void**)&point)!=OK||!point)return -1;return 1;};
 return apxCollectRows<BridgeUnknown>(rows,held,next,[&](BridgeUnknown*p,ApxRow&r){return apxReadPoint(p,context,base,r);},validate,[](BridgeUnknown*p){if(p)p->release();},why);
}
static bool apxCapture(BridgeUnknown*project,BridgeUnknown*owner,uintptr_t base,ApxFrame&out,std::vector<BridgeUnknown*>*held=nullptr,const char**why=nullptr){
 out=ApxFrame{};if(why)*why="automation_point_capture_incomplete_or_unsupported_payload";ApxContext c;if(auto error=c.resolve(project,owner,base)){if(why)*why=error;return false;}out.project=(uintptr_t)project;out.owner=(uintptr_t)c.canonical;out.collection=(uintptr_t)c.collection;out.lane=(uintptr_t)c.lane;out.nativeKey=c.key;out.secondsKey=c.secondsKey;
 using It=BridgeUnknown*(*)(void*);using End=bool(*)(void*);auto it=slot<It>(c.lane,28)(c.lane);if(!it){out.complete=c.secondsSame();if(why)*why=nullptr;return true;}
 bool ok=apxCollectPointRows(it,c.context,base,out.rows,held,[](const ApxRow&){return true;},why);out.complete=ok&&c.secondsSame();if(ok&&!out.complete&&why)*why="automation_point_seconds_context_changed_during_capture";if(out.complete&&why)*why=nullptr;return out.complete;
}
struct ApxReceipt{
 std::function<bool(BridgeUnknown*,BridgeUnknown*,uintptr_t,ApxFrame&)> capturePolicy;
 bool valid=false,verified=false,afterComplete=false,unowned=false,undone=false;uint64_t serial=0;
 BridgeUnknown*project=nullptr,*history=nullptr,*owner=nullptr,*entry=nullptr,*prior=nullptr,*collection=nullptr,*lane=nullptr;wchar_t label[256]={};ApxFrame before,after;std::vector<BridgeUnknown*>points,afterPoints;
};
static ApxReceipt apxReceipt;static uint64_t apxSerial=0;
static void clearAutomationPointReceipt(){auto&r=apxReceipt;r.capturePolicy={};r.valid=false;r.verified=false;r.afterComplete=false;r.unowned=false;r.undone=false;apxReleaseRefs(r.points);apxReleaseRefs(r.afterPoints);if(r.entry)r.entry->release();if(r.prior)r.prior->release();if(r.lane)r.lane->release();if(r.collection)r.collection->release();if(r.owner)r.owner->release();if(r.history)r.history->release();if(r.project)r.project->release();r.entry=r.prior=r.owner=r.history=r.project=r.collection=r.lane=nullptr;r.before=ApxFrame{};r.after=ApxFrame{};}
static void automationPointReceiptOnProjectIdentityChanged(uintptr_t fresh){if(apxReceipt.valid&&(uintptr_t)apxReceipt.project!=fresh)clearAutomationPointReceipt();}
static void automationPointReceiptOnBridgeShutdown(){clearAutomationPointReceipt();}
struct ApxBackend{
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Lookup=Result(*)(void*,const unsigned char*,void**);
 uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);uint64_t request=0;BridgeUnknown*owner=nullptr,*project=nullptr,*edit=nullptr,*prior=nullptr,*top=nullptr,*ownedTop=nullptr;void*history=nullptr;
 ApxContext context;AutomationGainConverterV5 converter;ApxFrame before,queued,after,expected;std::vector<ApxRow>canonical;std::vector<BridgeUnknown*>beforeHeld,afterHeld;std::vector<BridgeUnknown*>detached,detachedViews;std::unordered_set<uintptr_t>detachedSeen;   /* R91 (build 52.1): were detached[32]/detachedViews[32] -- the 33rd add/move overran the stack-local writer; now sized from the request in open() (sizeFor) */ApxRequest requestSpec;wchar_t label[256]={};bool receiptFramesMoved=false,recoveryUndoCalled=false;const char*readError=nullptr;
 ApxBackend(uint64_t id,BridgeUnknown*explicitOwner):request(id),owner(explicitOwner){if(owner)owner->addRef();}
 ~ApxBackend(){releaseDetached();apxReleaseRefs(beforeHeld);apxReleaseRefs(afterHeld);if(ownedTop)ownedTop->release();if(prior)prior->release();if(edit)edit->release();context.clear();if(project)project->release();if(owner)owner->release();}
 void releaseDetached(){for(auto*p:detachedViews)if(p)p->release();for(auto*p:detached)if(p)p->release();detached.clear();detachedViews.clear();detachedSeen.clear();}
 // R91: every per-edit slot (canonical row, detached point, its generic view) is sized from the request, never fixed.
 void sizeFor(size_t n){releaseDetached();canonical.resize(n);detached.assign(n,nullptr);detachedViews.assign(n,nullptr);detachedSeen.reserve(n*2);}
 bool slotOk(int index)const{return index>=0&&(size_t)index<canonical.size()&&(size_t)index<detached.size()&&(size_t)index<detachedViews.size();}
 bool same(){auto p=currentProjectOwned();const char*why=nullptr;bool good=p&&p==project&&checkedProjectHistory(p,&why)==history;if(p)p->release();return good;}
 const char*open(const ApxRequest&r){
  if(!r.expectedSecondsKey.empty()&&!automationSecondsPendingClear())return "automation_seconds_foreign_pending_no_open";
  if(apxReceipt.valid)return "pending_automation_point_receipt_requires_undo_retain_or_reconcile";if(r.expectedPid!=GetCurrentProcessId())return "automation_point_process_id_mismatch";if(apxSerial==UINT64_MAX)return "automation_receipt_serial_exhausted";
  requestSpec=r;if(!owner)return "explicit_fresh_volume_owner_required";project=currentProjectOwned();if(!project)return "no_current_project";if((uintptr_t)project!=r.expectedProject)return "automation_expected_project_root_mismatch";
  history=checkedProjectHistory(project,&readError);if(!history||!epiHistoryProfile(history))return "automation_history_profile_unavailable";if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))))return "automation_history_inhibited_or_grouped";takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
  auto old=bridge_edit::top<Entry>(history);if(old){prior=epiRetainHistoryEntry(old);if(!prior)return "automation_prior_history_reference_unavailable";}
  if((readError=context.resolve(project,owner,base)))return readError;
  if(!apxCapture(project,owner,base,before,&beforeHeld,&readError))return readError?readError:"automation_complete_before_capture_failed";
  for(auto&point:before.rows)if(point.propertyStore)return "automation_nonempty_point_properties_need_typed_reader";
  if(!r.expectedSecondsKey.empty()&&(before.secondsKey.empty()||before.secondsKey!=r.expectedSecondsKey||context.secondsKey!=r.expectedSecondsKey))return "automation_project_seconds_context_changed_no_queue";
  if(before.owner!=r.expectedOwner)return "automation_expected_owner_identity_mismatch";
  if(before.lane!=(uintptr_t)context.lane||before.collection!=(uintptr_t)context.collection)return "automation_fresh_lane_identity_changed";
  for(auto&e:r.edits)if(e.action!=1&&beforeIndex.find(before,e.id)<0)return "automation_explicit_point_not_in_lane";
  // Resolve converter for every transaction so independent/readback row schemas agree even for time/remove.
  if((readError=automationResolveGainConverterV5(liveBroker,base,converter)))return readError;
  if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit)return "automation_edit_aggregate_unavailable";
  using Mode=Result(*)(void*,int);if(!automationMethodRvaV2(edit,5,base,automation1530::aggregateAdd)||!automationMethodRvaV2(edit,6,base,automation1530::aggregateRemove)||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,(const unsigned char*)base))return "automation_mode_zero_aggregate_profile_required";
  if(!r.expectedSecondsKey.empty()&&!automationSecondsPendingClear())return "automation_seconds_foreign_pending_before_queue";
  sizeFor(r.edits.size());swprintf_s(label,L"Codex automation point edit %lu %llu %llu",GetCurrentProcessId(),request,(unsigned long long)++apxSerial);return nullptr;
 }
 // Build 53 (B6, live d52: track gain ~0.1 s per point, 200 points = 19 s; plug-in 200 points 0.94 s): makeDetached and
 // queueCanonical re-derived the seconds-context key (two time-context probes + qualification) and scanned every
 // pending receipt FOR EVERY POINT, twice. Staging runs synchronously on the bridge thread without pumping messages, so
 // nothing can change the context between two points of one staging pass. The gate now runs ONCE at the first staged
 // point; precommit re-checks the same key and the pending scan (unchanged) before submit, and the before/queued frame
 // comparison carries the seconds key as well.
 bool secondsStageChecked=false;
 const char*secondsStageGate(const char*code){
  if(requestSpec.expectedSecondsKey.empty()||secondsStageChecked)return nullptr;
  if(!context.secondsSame()||context.secondsKey!=requestSpec.expectedSecondsKey||!automationSecondsPendingClear())return code;
  secondsStageChecked=true;return nullptr;
 }
 bool secondsPrecommit(){return requestSpec.expectedSecondsKey.empty()||(context.secondsSame()&&context.secondsKey==requestSpec.expectedSecondsKey);}
 // Build 53 (B7): id -> row of the before frame (hashed; was a linear scan per edit)
 ApxRowIndexMap beforeIndex;
 const char*makeDetached(int index,double time){
  if(!slotOk(index))return "automation_point_slot_out_of_request_range";
  if(auto gate=secondsStageGate("automation_seconds_context_changed_before_stage"))return gate;
  if(slot<Lookup>(liveBroker,3)(liveBroker,automationPointFloatIID,(void**)&detached[index])!=OK||!detached[index])return "automation_float_point_factory_unavailable";
  if(detached[index]->query(genericEventID,(void**)&detachedViews[index])!=OK||!detachedViews[index]||!apxPointRole(detachedViews[index],detached[index],base))return "automation_detached_float_point_profile_mismatch";
  if(beforeIndex.find(before,(uintptr_t)detachedViews[index])>=0)return "automation_factory_aliases_existing_point";if(!detachedSeen.insert((uintptr_t)detachedViews[index]).second)return "automation_factory_reused_detached_point";   /* 52.1: hashed (was a scan of every earlier slot) */
  using Time=Result(*)(void*,void*,double,void*);if(slot<Time>(detachedViews[index],21)(detachedViews[index],context.context,time,nullptr)!=OK||!apxReadPoint(detachedViews[index],context.context,base,canonical[index]))return "automation_detached_canonical_time_unavailable";if(canonical[index].propertyStore)return "automation_detached_point_properties_need_typed_reader";return nullptr;
 }
 const char*stage(int index,const ApxSpec&s){
  if(!slotOk(index))return "automation_point_slot_out_of_request_range";auto&out=canonical[index];if(s.action!=1){const int at=beforeIndex.find(before,s.id);if(at<0)return "automation_explicit_point_not_in_lane";out=before.rows[at];}
  const char*why=nullptr;if(s.action==1||s.action==3||s.action==4){if((why=makeDetached(index,s.time)))return why;}
  if(s.action==1||s.action==2||s.action==4){if(!automationLinearGainToNativeV5(converter,base,s.linearGain,out.value))return "automation_formal_volume_conversion_failed";}
  return queueCanonical(index,s.action,s.id,s.time);
 }
 const char*queueCanonical(int index,int action,uintptr_t id,double requestedTime){
  if(!slotOk(index))return "automation_point_slot_out_of_request_range";auto&out=canonical[index];
  if(auto gate=secondsStageGate("automation_seconds_context_changed_before_queue"))return gate;
  if(!midiNoteTimeEditModeZero(edit,(const unsigned char*)base))return "automation_aggregate_mode_changed";
  using Set=Result(*)(void*,void*,float,void*);using Time=Result(*)(void*,void*,double,void*);using Aggregate=Result(*)(void*,void*,void*);
  if(action==1){if(slot<Set>(detached[index],4)(detached[index],context.context,out.value,edit)!=OK)return "automation_detached_value_queue_rejected";if(slot<Aggregate>(edit,5)(edit,context.context,detached[index])!=OK)return "automation_point_add_queue_rejected";detached[index]=nullptr;return nullptr;}
  auto generic=(BridgeUnknown*)id;BridgeUnknown*typed=nullptr;Result typedResult=generic->query(automationPointFloatIID,(void**)&typed);if(typedResult!=OK||!typed){if(typed)typed->release();return "automation_target_typed_qi_failed";}
  bool ok=apxPointRole(generic,typed,base);if(ok&&(action==2||action==4))ok=slot<Set>(typed,4)(typed,context.context,out.value,edit)==OK;if(ok&&(action==3||action==4))ok=slot<Time>(generic,21)(generic,context.context,requestedTime,edit)==OK;typed->release();
  if(ok&&action==5)ok=slot<Aggregate>(edit,6)(edit,context.context,generic)==OK;return ok?nullptr:"automation_point_native_queue_rejected";
 }
 bool precommit(){return (requestSpec.expectedSecondsKey.empty()||automationSecondsPendingClear())&&secondsPrecommit()&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==prior&&midiNoteTimeEditModeZero(edit,(const unsigned char*)base)&&apxCapture(project,owner,base,queued)&&apxFrameEqual(before,queued)&&apxBuildExpected(before,requestSpec,canonical,expected)&&(requestSpec.expectedSecondsKey.empty()||automationSecondsPendingClear());}
 void submit(){bridge_edit::submit(edit,project,label);}
 bool owned(){top=(BridgeUnknown*)bridge_edit::top<Entry>(history);if(!same()||!top||top==prior||!supportedHistoryEntry(top)||!ownedHistoryLabel(top,label)||bridge_edit::historyBusy(slot<Flag>(history,14)(history)))return false;if(ownedTop&&ownedTop!=top)return false;if(!ownedTop)ownedTop=epiRetainHistoryEntry(top);return ownedTop!=nullptr;}
 bool readAfter(){return same()&&apxCapture(project,owner,base,after,&afterHeld);}
 bool takeRec=false;   // build 43: written during a recording take (content read-back, no own entry)
 bool takeOpen(){return takeRec;}
 bool unchangedAfter(){return apxFrameEqual(before,after);}
 bool effect(){return apxExpectedEffect(before,expected,after);}
 bool recoverImmediately(){if(!owned())return false;recoveryUndoCalled=true;bool invoked=bridge_edit::step<Flag>(history,5);return invoked&&same()&&epiOwnedRedo(history,(uintptr_t)top,label)&&apxCapture(project,owner,base,queued)&&apxFrameEqual(before,queued);}
 const ApxFrame&beforeOutput()const{return receiptFramesMoved?apxReceipt.before:before;}
 const ApxFrame&afterOutput()const{return receiptFramesMoved?apxReceipt.after:after;}
 uint64_t storeReceipt(bool verified,bool read){clearAutomationPointReceipt();auto&r=apxReceipt;r.serial=apxSerial;r.verified=verified;r.afterComplete=read;r.before=std::move(before);r.after=std::move(after);receiptFramesMoved=true;wcscpy_s(r.label,label);r.project=project;project->addRef();r.history=(BridgeUnknown*)history;r.history->addRef();r.owner=owner;owner->addRef();r.collection=context.collection;r.collection->addRef();r.lane=context.lane;r.lane->addRef();r.prior=prior;prior=nullptr;r.entry=ownedTop;ownedTop=nullptr;r.points.swap(beforeHeld);r.afterPoints.swap(afterHeld);r.valid=true;return r.serial;}
 uint64_t rememberUnowned(){auto serial=storeReceipt(false,false);apxReceipt.unowned=true;return serial;}
};
#include "automation_point_wire.hpp"
// Build 53 (B8): a frame whose lane time is qualified project seconds (secondsKey) also reads back each point as an
// absolute project tick (one tempo-map read per frame; sub-tick values print as a fraction).
static bool positionSecondsToTicks(const std::vector<double>&,std::vector<double>&);
static void apxEmitRows(FILE*f,const ApxFrame&frame,AutomationGainConverterV5*converter=nullptr){std::vector<double>ticks;if(!frame.secondsKey.empty()&&!frame.rows.empty()){std::vector<double>secs;try{secs.reserve(frame.rows.size());for(auto&r:frame.rows)secs.push_back(r.time);}catch(...){secs.clear();}if(secs.size()!=frame.rows.size()||!positionSecondsToTicks(secs,ticks))ticks.clear();}fputc('[',f);for(size_t i=0;i<frame.rows.size();++i){auto&r=frame.rows[i];if(i)fputc(',',f);fprintf(f,"{\"index_observation\":%u,\"point_id\":\"%llx\",\"context_scalar_time\":%.17g,\"native_float_value\":%.9g,\"native_flags_field30\":%u,\"generic_property_store_token\":\"%llx\",\"generic_property_contents_verified\":%s,\"shape_kind\":%d,\"shape_vtable\":\"%llx\",\"interpolator_vtable\":\"%llx\",\"shape_xyw\":[%.9g,%.9g,%.9g]",(unsigned)i,(unsigned long long)r.id,r.time,(double)r.value,r.flags,(unsigned long long)r.propertyStore,r.propertyStore?"false":"true",r.shape,(unsigned long long)r.shapeVT,(unsigned long long)r.interpolatorVT,(double)r.xyw[0],(double)r.xyw[1],(double)r.xyw[2]);double linear=0;if(converter&&automationNativeToLinearGainV5(*converter,(uintptr_t)GetModuleHandleW(nullptr),r.value,linear))fprintf(f,",\"linear_gain\":%.17g",linear);if(i<ticks.size()&&std::isfinite(ticks[i]))fprintf(f,",\"project_tick\":%.17g",ticks[i]);fputc('}',f);}fputc(']',f);}
static void inspectExistingAutomationPointIdentities(FILE*f,BridgeUnknown*explicitOwner){auto project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}ApxFrame frame;const char*readError=nullptr;bool read=apxCapture(project,explicitOwner,(uintptr_t)GetModuleHandleW(nullptr),frame,nullptr,&readError);AutomationGainConverterV5 converter;auto conversionError=automationResolveGainConverterV5(liveBroker,(uintptr_t)GetModuleHandleW(nullptr),converter);auto after=currentProjectOwned();bool same=after==project;if(after)after->release();fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"active_project_unchanged\":%s,\"complete\":%s,\"native_parameter_key\":%d,\"lane_generic_token\":\"%llx\",\"points\":",read&&same?"true":"false",same?"true":"false",frame.complete?"true":"false",frame.nativeKey,(unsigned long long)frame.lane);apxEmitRows(f,frame,conversionError?nullptr:&converter);fprintf(f,",\"process_id\":%lu,\"project_root_token\":\"%llx\",\"owner_identity_token\":\"%llx\",\"error\":",(unsigned long)GetCurrentProcessId(),(unsigned long long)frame.project,(unsigned long long)frame.owner);jsonString(f,readError);fputs(",\"conversion_error\":",f);jsonString(f,conversionError);fputs(",\"time_unit\":",f);jsonString(f,frame.secondsKey.empty()?"context_scalar_unqualified":"project_canonical_seconds");fputs(",\"project_seconds_context_key\":",f);if(frame.secondsKey.empty())fputs("null",f);else jsonString(f,frame.secondsKey.c_str());fputs(",\"selection_claimed\":false}",f);project->release();}
static void editExistingAutomationPoints(FILE*f,uint64_t requestId,BridgeUnknown*explicitOwner,const char*argument){ApxRequest r;auto error=apxParseWire(argument,r);if(error){controlError(f,error);return;}ApxBackend b(requestId,explicitOwner);auto result=apxRun(b,r);fprintf(f,"\"ok\":%s,\"submitted\":%s,\"submit_count\":%d,\"queued_edits\":%d,\"precommit_unchanged\":%s,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"failed_effect_recovery_attempted\":%s,\"failed_effect_native_undo_called\":%s,\"failed_effect_undo_restored_before\":%s,\"receipt_id\":%llu,\"receipt_process_id\":%lu,\"error\":",result.error?"false":"true",result.submitted?"true":"false",result.submitted?1:0,result.queued,result.precommit?"true":"false",result.owned?"true":"false",result.effect?"true":"false",result.readback?"true":"false",result.recoveryAttempted?"true":"false",b.recoveryUndoCalled?"true":"false",result.restored?"true":"false",(unsigned long long)result.receipt,(unsigned long)GetCurrentProcessId());jsonString(f,result.error);if(result.take)bridge_edit::takeReplyFields(f,result.effect,result.takeUnchanged,false);fputs(",\"before_points\":",f);apxEmitRows(f,b.beforeOutput(),b.converter.service?&b.converter:nullptr);fputs(",\"after_points\":",f);apxEmitRows(f,b.afterOutput(),b.converter.service?&b.converter:nullptr);fputs(",\"single_existing_lane_only\":true,\"point_order_compared\":true,\"persistence_verified\":false,\"time_unit\":",f);jsonString(f,!r.expectedSecondsKey.empty()&&b.beforeOutput().secondsKey==r.expectedSecondsKey?"project_canonical_seconds":"context_scalar_unqualified");fputs(",\"project_seconds_context_key\":",f);if(r.expectedSecondsKey.empty())fputs("null",f);else jsonString(f,r.expectedSecondsKey.c_str());automation_lane_display::emit(f, result, b.project, b.context.lane);fputc('}',f);}
#ifndef APX_RECEIPT_CURRENT_PROJECT
#define APX_RECEIPT_CURRENT_PROJECT currentProjectOwned
#define APX_RECEIPT_HISTORY checkedProjectHistory
#define APX_RECEIPT_HISTORY_PROFILE epiHistoryProfile
#define APX_RECEIPT_CAPTURE apxCapture
#define APX_RECEIPT_REDO_TOP epiOwnedRedo
#define APX_RECEIPT_ENTRY_SUPPORTED supportedHistoryEntry
#define APX_RECEIPT_LABEL ownedHistoryLabel
#endif
static bool apxReceiptCapture(BridgeUnknown*p,BridgeUnknown*owner,uintptr_t base,ApxFrame&frame){if(apxReceipt.capturePolicy)return apxReceipt.capturePolicy(p,owner,base,frame);return APX_RECEIPT_CAPTURE(p,owner,base,frame);}
static bool apxReceiptCurrent(BridgeUnknown*p,void*h){auto&r=apxReceipt;return p&&p==r.project&&h==r.history&&APX_RECEIPT_HISTORY_PROFILE(h)&&!slot<bool(*)(void*)>(h,14)(h)&&r.entry&&(BridgeUnknown*)bridge_edit::top<void*(*)(void*)>(h)==r.entry&&APX_RECEIPT_ENTRY_SUPPORTED(r.entry)&&APX_RECEIPT_LABEL(r.entry,r.label);}
static void undoExistingAutomationPointEdit(FILE*f,uint32_t expectedPid,uint64_t serial){auto&r=apxReceipt;if(expectedPid!=GetCurrentProcessId()||!r.valid||r.serial!=serial){controlError(f,"automation_current_pid_and_receipt_required");return;}if(r.unowned){controlError(f,"automation_unowned_receipt_cannot_undo");return;}auto p=APX_RECEIPT_CURRENT_PROJECT();const char*why=nullptr;auto h=p?APX_RECEIPT_HISTORY(p,&why):nullptr;ApxFrame current;bool owns=apxReceiptCurrent(p,h);if(r.undone||!owns||!r.afterComplete||!apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),current)||!apxFrameEqual(r.after,current)){if(p)p->release();controlError(f,"automation_undo_requires_owned_top_and_complete_after");return;}bool invoked=bridge_edit::step<bool(*)(void*)>(h,5);auto active=APX_RECEIPT_CURRENT_PROJECT();bool same=active==p;if(active)active->release();bool restored=invoked&&same&&APX_RECEIPT_REDO_TOP(h,(uintptr_t)r.entry,r.label)&&apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),current)&&apxFrameEqual(r.before,current);auto boundary=restored?bridge_edit::top<void*(*)(void*)>(h):nullptr;fprintf(f,"\"ok\":%s,\"native_undo_called\":%s,\"full_ordered_known_before_restored\":%s,\"observed_undo_boundary\":\"%llx\"",restored?"true":"false",invoked?"true":"false",restored?"true":"false",(unsigned long long)(uintptr_t)boundary);fputs(",\"error\":",f);jsonString(f,restored?nullptr:"automation_native_undo_did_not_restore_full_ordered_known_before");fputc('}',f);p->release();if(restored)r.undone=true;}
static void retainExistingAutomationPointEdit(FILE*f,uint32_t expectedPid,uint64_t serial){auto&r=apxReceipt;if(expectedPid!=GetCurrentProcessId()||!r.valid||r.serial!=serial||!r.verified||!r.afterComplete){controlError(f,"automation_verified_current_receipt_required");return;}auto p=APX_RECEIPT_CURRENT_PROJECT();const char*why=nullptr;auto h=p?APX_RECEIPT_HISTORY(p,&why):nullptr;ApxFrame frame;bool good=p==r.project&&h==r.history&&APX_RECEIPT_HISTORY_PROFILE(h)&&!slot<bool(*)(void*)>(h,14)(h)&&(r.undone?APX_RECEIPT_REDO_TOP(h,(uintptr_t)r.entry,r.label):apxReceiptCurrent(p,h))&&apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),frame)&&apxFrameEqual(r.undone?r.before:r.after,frame);if(p)p->release();if(!good){controlError(f,"automation_retain_context_or_payload_changed");return;}clearAutomationPointReceipt();fputs("\"ok\":true,\"retained_effect_verified\":true,\"receipt_released\":true,\"native_undo_called\":false,\"next_edit_allowed\":true}",f);}
static void reconcileExistingAutomationPointEdit(FILE*f,uint32_t expectedPid,uint64_t serial){auto&r=apxReceipt;if(expectedPid!=GetCurrentProcessId()||!r.valid||r.serial!=serial){controlError(f,"automation_current_receipt_required");return;}auto p=APX_RECEIPT_CURRENT_PROJECT();const char*why=nullptr;auto h=p?APX_RECEIPT_HISTORY(p,&why):nullptr;ApxFrame frame;bool baseline=p==r.project&&h==r.history&&APX_RECEIPT_HISTORY_PROFILE(h)&&!slot<bool(*)(void*)>(h,14)(h);if(baseline){auto top=bridge_edit::top<void*(*)(void*)>(h);bool prior=top==r.prior&&(!r.prior||APX_RECEIPT_ENTRY_SUPPORTED(r.prior));bool ownRedo=!r.unowned&&r.entry&&APX_RECEIPT_REDO_TOP(h,(uintptr_t)r.entry,r.label);baseline=(prior||ownRedo)&&apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),frame)&&apxFrameEqual(r.before,frame);}if(p)p->release();if(!baseline){controlError(f,"automation_reconcile_requires_full_before_and_verified_boundary");return;}clearAutomationPointReceipt();fputs("\"ok\":true,\"read_only_project\":true,\"full_ordered_known_before_restored\":true,\"receipt_reconciled\":true,\"native_undo_called\":false,\"next_edit_allowed\":true}",f);}
static void redoExistingAutomationPointEdit(FILE*f,uint32_t expectedPid,uint64_t serial){
 auto&r=apxReceipt;if(expectedPid!=GetCurrentProcessId()||!r.valid||r.serial!=serial||r.unowned||!r.verified||!r.undone||!r.afterComplete){controlError(f,"automation_verified_owned_undone_receipt_required");return;}
 auto p=APX_RECEIPT_CURRENT_PROJECT();const char*why=nullptr;auto h=p?APX_RECEIPT_HISTORY(p,&why):nullptr;ApxFrame before;
 bool eligible=p==r.project&&h==r.history&&APX_RECEIPT_HISTORY_PROFILE(h)&&!slot<bool(*)(void*)>(h,14)(h)&&r.entry&&APX_RECEIPT_REDO_TOP(h,(uintptr_t)r.entry,r.label)&&apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),before)&&apxFrameEqual(r.before,before);
 if(!eligible){if(p)p->release();controlError(f,"automation_redo_requires_owned_redo_top_and_full_before");return;}
 bool invoked=bridge_edit::step<bool(*)(void*)>(h,6);auto active=APX_RECEIPT_CURRENT_PROJECT();bool same=active==p;if(active)active->release();ApxFrame after;
 bool owns=same&&apxReceiptCurrent(p,h);bool read=owns&&apxReceiptCapture(p,r.owner,(uintptr_t)GetModuleHandleW(nullptr),after);bool effect=invoked&&read&&apxFrameEqual(r.after,after);
 if(owns){r.undone=false;if(!effect){r.verified=false;r.afterComplete=read;if(read)r.after=after;}} // Preserve recovery receipt on every failure.
 fprintf(f,"\"ok\":%s,\"native_redo_called\":true,\"native_redo_result\":%s,\"history_ownership\":%s,\"full_ordered_known_after_restored\":%s,\"receipt_preserved\":true}",effect?"true":"false",invoked?"true":"false",owns?"true":"false",effect?"true":"false");p->release();
}
namespace p0_channel_automation {static bool ownsPointReceipt(uint64_t receipt);}
static void automationPointReceiptWire(FILE*f,int action,const char*argument){uint32_t pid=0;uint64_t serial=0;if(!apxParseReceiptWire(argument,pid,serial)){controlError(f,"automation_receipt_wire_invalid");return;}if(p0_channel_automation::ownsPointReceipt(serial)){controlError(f,"channel_automation_exact_Pid_root_track_and_parameter_receipt_wire_required");return;}if(action==1)undoExistingAutomationPointEdit(f,pid,serial);else if(action==2)retainExistingAutomationPointEdit(f,pid,serial);else if(action==3)reconcileExistingAutomationPointEdit(f,pid,serial);else if(action==4)redoExistingAutomationPointEdit(f,pid,serial);else controlError(f,"automation_receipt_action_invalid");}
