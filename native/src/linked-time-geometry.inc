#include "linked-time-geometry-core.hpp"
#include "linked-time-duration-forward-pins.inc"
namespace linked_time_geometry {
static MidiControllerStage stageLinkedControllerStart(BridgeUnknown* controller,BridgeUnknown* context,BridgeUnknown* edit,const unsigned char* host,const MidiControllerChange& change){
    MidiControllerStage r;if(!controller||!context||!edit){r.error="non_null_controller_context_edit_required";return r;}
    if(!(change.start||change.number||change.value)||(change.start&&(!std::isfinite(change.startSeconds)||false))||(change.number&&(change.numberValue<0||change.numberValue>127))||(change.value&&(change.valueValue<0||change.valueValue>127))){r.error="invalid_controller_change";return r;}
    if(!midiControllerEditBinary(host)){r.error="unsupported_controller_edit_binary";return r;}
    void* vt=nullptr;void* startFn=nullptr;if(!nativePointerAt(controller,0,&vt)||vt!=host+0x5f3d448||!nativePointerAt(vt,21*8,&startFn)||startFn!=host+0x31a8e30){r.error="selected_event_is_not_a_stored_controller";return r;}
    int number=0,value=0;double normalized=0;const char* error=nullptr;if(!midiControllerRawFields(controller,host,midiControllerRawLayout(host),&number,&value,&normalized,&error)){r.error=error?error:"controller_payload_identity_failed";return r;}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_aggregate_not_mode_zero";return r;}
    auto ctx=probeMidiTimeContext(context,host);if(ctx.error){r.error=ctx.error;return r;}
    if(change.start){using Start=Result(*)(void*,void*,double,void*);r.start_accepted=((Start)startFn)(controller,context,change.startSeconds,edit)==OK;if(!r.start_accepted){r.error="controller_position_stage_rejected";return r;}}
    if(!midiNoteTimeEditModeZero(edit,host)){r.error="edit_mode_changed_during_controller_stage";return r;}
    if(change.number||change.value){
        r.typed_mcontext=midiEventValueContext(context,host);if(!r.typed_mcontext){r.error="typed_setter_requires_mcontext";return r;}
        unsigned char iid[16];memcpy(iid,host+0x75f8ba0,16);BridgeUnknown* typed=nullptr;
        Result qr=controller->query(iid,reinterpret_cast<void**>(&typed));if(qr!=OK||!typed){if(typed)typed->release();r.error="stored_controller_typed_qi_failed";return r;}
        void* tv=nullptr;void* numberFn=nullptr;void* valueFn=nullptr;bool ok=(uintptr_t)typed==(uintptr_t)controller+0x20&&nativePointerAt(typed,0,&tv)&&tv==host+0x5f3d550&&nativePointerAt(tv,7*8,&numberFn)&&numberFn==host+0x1bb1b80&&nativePointerAt(tv,9*8,&valueFn)&&valueFn==host+0x1bb1d10;
        if(!ok){typed->release();r.error="existing_controller_typed_identity_mismatch";return r;}r.typed_qi=true;using Set=Result(*)(void*,void*,int32_t,void*);
        if(change.number){r.number_accepted=((Set)numberFn)(typed,context,change.numberValue,edit)==OK;if(!r.number_accepted){typed->release();r.error="controller_number_stage_rejected";return r;}}
        if(!midiNoteTimeEditModeZero(edit,host)){typed->release();r.error="edit_mode_changed_during_controller_stage";return r;}
        if(change.value){r.value_accepted=((Set)valueFn)(typed,context,change.valueValue,edit)==OK;if(!r.value_accepted){typed->release();r.error="controller_value_stage_rejected";return r;}}
        typed->release();
    }
    r.error=nullptr;return r;
}

struct Request{
 linked_note_mute::Request context;
 std::vector<Item>items;
 bool unshared=false;
 uint64_t oldProjectTick=0,newProjectTick=0;   // first row (reply compatibility)
 std::vector<uint64_t>oldTicks,newTicks;        // build 50: one pair per row (any number of unshared CC rows)
};
// Build 50 (live build 46: moving 2,000 CC points took 2,000 requests, each stalling the UI ~20 s): the unshared CC
// mode accepts any number of rows, each with its own expected/target project ticks; one host edit, one History entry.
// The 7,800-byte wire bound is gone (the request is read through the dynamic wire, bridge_ceiling::kWireBytes).
static bool parse(const char*arg,Request&r){if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes)return false;std::string text=arg;auto at=text.find(":times=");if(at==std::string::npos)return false;r.unshared=text.find(":policy=refuse_shared_contents:")<at;auto rows=text.substr(at+7);std::string ids,expected;size_t p=0;while(p<rows.size()){auto e=rows.find(';',p);if(e==std::string::npos)e=rows.size();auto row=rows.substr(p,e-p);unsigned long long id=0,s=0,l=0;int k=0,n=0;double start=0,end=0;if(sscanf(row.c_str(),"%llx,%d,%16llx,%16llx,%lf,%lf%n",&id,&k,&s,&l,&start,&end,&n)!=6)return false;
 if(r.unshared){
  uint64_t oldTick=0,newTick=0;
  if(k!=MidiUnifiedCC||!parseCCProjectTicks(std::string_view(row).substr(n),oldTick,newTick))return false;
  if(r.oldTicks.empty()){r.oldProjectTick=oldTick;r.newProjectTick=newTick;}r.oldTicks.push_back(oldTick);r.newTicks.push_back(newTick);
 }else if(n!=(int)row.size())return false;
 r.items.push_back({(uintptr_t)id,k,s,l,start,end});char token[32];snprintf(token,sizeof(token),"%llx",id);if(!ids.empty()){ids+=',';expected+=';';}ids+=token;expected+=std::string(token)+",0";if(e==rows.size())break;p=e+1;if(p==rows.size())return false;}
 auto scope=text.substr(0,at)+":expected_note_mutes="+expected+":mute_mode=mute:event_ids="+ids;return valid(r.items)&&linked_note_mute::parse(scope.c_str(),r.context,r.unshared?linked_note_mute::MemberPolicy::RefuseSharedContents:
                          linked_note_mute::MemberPolicy::LinkedCohort);
}
static int index(const MidiNoteRead&r,uintptr_t id){for(int i=0;i<r.count;++i)if(r.rows[i].eventId==id)return i;return -1;}
// Build 50: id -> row index built once per read (the plan and verification looked every item up by a linear scan).
struct RowIndex{std::unordered_map<uintptr_t,int>at;explicit RowIndex(const MidiNoteRead&r){at.reserve(size_t(r.count)*2);for(int i=r.count-1;i>=0;--i)at[r.rows[i].eventId]=i;}int operator()(uintptr_t id)const{auto it=at.find(id);return it==at.end()?-1:it->second;}};
struct Protection:linked_note_mute::Protection{
 Request requested;std::vector<Item>items;std::vector<uintptr_t>changedIDs;std::unique_ptr<part_geometry::Frame>wanted{new part_geometry::Frame{}};
 // Bounded projection applies only to the explicitly authorized aliases.
 // Their identical child set was qualified against the bounded target above.
 bool member(const part_geometry::Frame&f,uintptr_t id,NormalLeftFrame&out)const{if(id==part){out=f;return true;}for(auto&p:f.peers)if(p.id==id&&p.container==backing)return part_geometry::boundedPeer(p.frame,out);return false;}
 bool storeMember(part_geometry::Frame&f,uintptr_t id,const NormalLeftFrame&value){if(id==part){static_cast<NormalLeftFrame&>(f)=value;return true;}for(auto&p:f.peers)if(p.id==id&&p.container==backing)return part_geometry::assignBoundedPeer(value,p.frame);return false;}
 // Build 50: the member's time snapshot is read once before and once after all its items (exactMapWith), instead of
 // twice per item; the per-item native endpoint query and the before/after snapshot equality are unchanged.
 template<class Snap>static bool exactMapWith(const Snap&snap,uintptr_t cc,const unsigned char*h,double local,double delta,double&scalar){auto q=readVerifiedContextNativeEndpoint(cc,h,local);if(!q.available||!q.endpoint.canonicalIdempotent||!q.endpoint.storedReconstructionExact)return false;
  if(!snap.legacy.available||!snap.origin.observed||native_time_endpoint::bits(snap.origin.coordinate)!=q.endpoint.originBits)return false;auto calls=nativeTimeVerifiedCalls((uintptr_t)h);auto*map=(void*)(uintptr_t)snap.legacy.descriptor58.payload8;double nativeEnd=q.endpoint.projected+delta;scalar=delta==0?q.endpoint.scalar:calls.toScalar(map,nativeEnd);double again=delta==0?q.endpoint.scalar:calls.toScalar(map,nativeEnd);return std::isfinite(nativeEnd)&&std::isfinite(scalar)&&native_time_endpoint::bits(scalar)==native_time_endpoint::bits(again);}
 template<class Snap>static bool snapSame(const Snap&a,const Snap&b){return a.legacy.available==b.legacy.available&&normalLeftDescriptorEqual(a.legacy.descriptor58,b.legacy.descriptor58)&&normalLeftDescriptorEqual(a.origin.descriptor88,b.origin.descriptor88)&&native_time_endpoint::bits(a.origin.coordinate)==native_time_endpoint::bits(b.origin.coordinate);}
 static bool exactMap(uintptr_t cc,const unsigned char*h,double local,double delta,double&scalar){auto q=readVerifiedContextNativeEndpoint(cc,h,local);if(!q.available||!q.endpoint.canonicalIdempotent||!q.endpoint.storedReconstructionExact)return false;auto snap=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));if(!snap.legacy.available||!snap.origin.observed||native_time_endpoint::bits(snap.origin.coordinate)!=q.endpoint.originBits)return false;auto calls=nativeTimeVerifiedCalls((uintptr_t)h);auto*map=(void*)(uintptr_t)snap.legacy.descriptor58.payload8;double nativeEnd=q.endpoint.projected+delta;scalar=delta==0?q.endpoint.scalar:calls.toScalar(map,nativeEnd);double again=delta==0?q.endpoint.scalar:calls.toScalar(map,nativeEnd);auto after=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));return std::isfinite(nativeEnd)&&std::isfinite(scalar)&&native_time_endpoint::bits(scalar)==native_time_endpoint::bits(again)&&normalLeftDescriptorEqual(snap.legacy.descriptor58,after.legacy.descriptor58)&&normalLeftDescriptorEqual(snap.origin.descriptor88,after.origin.descriptor88)&&native_time_endpoint::bits(snap.origin.coordinate)==native_time_endpoint::bits(after.origin.coordinate);}
 // build 54: cached read windows under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
 const char*planTimes(BridgeUnknown*p,const Request&r,MidiNoteBatchRequest&out){const char*e=nullptr;auto body=[&]{e=planTimesUnguarded(p,r,out);};if(!nativeGuardedWindow(body,"linked_plan_times"))return "host_fault_during_cached_read_window_nothing_submitted";return e;}
 const char*planTimesUnguarded(BridgeUnknown*p,const Request&r,MidiNoteBatchRequest&out){NativeRegionCacheScope regions;   // build 50: one read-only stretch for the whole plan
 requested=r;items=r.items;out={};changedIDs.clear();out.part=r.context.mute.scope.part;auto*h=(const unsigned char*)GetModuleHandleW(nullptr);if(!forwardDurationBinary(h))return "exact_original_forward_duration_formula_required";
 part_endpoint_batch::Target reference;for(int i=0;i<out.part.partPathLength;++i){if(i)reference.path+='.';reference.path+=std::to_string(out.part.partPath[i]);}if(!part_endpoint_batch::acquire(p,h,reference)||reference.part!=part)return "fresh_reference_formal_context_required";
 std::unordered_map<uintptr_t,std::pair<std::unique_ptr<NormalLeftFrame>,std::unique_ptr<RowIndex>>>frames;   // build 50: each member copied and indexed once (was once per item)
 for(auto id:cohort){auto storage=std::make_unique<NormalLeftFrame>();if(member(before,id,*storage)){auto ix=std::make_unique<RowIndex>(storage->part.all.read);frames.emplace(id,std::make_pair(std::move(storage),std::move(ix)));}}
 if(!expectedNativeMatches(items,cohort,[&](uintptr_t id,uintptr_t event){auto fr=frames.find(id);auto*f=fr==frames.end()?nullptr:fr->second.first.get();int i=f?(*fr->second.second)(event):-1;auto*x=i>=0?midiUnifiedExtra(f->part.all,event):nullptr;Stored s;if(f&&i>=0&&x)s={true,x->kind,native_time_endpoint::bits(f->part.childNativeStart[i]),native_time_endpoint::bits(f->part.childNativeLength[i])};return s;},r.unshared))return "every_member_expected_stored_native_endpoint_CAS_conflict";
 const RowIndex beforeAt(before.part.all.read);size_t row=0;
 for(auto&t:items){const size_t k=row++;
  int i=beforeAt(t.id);if(i<0)return "requested_event_not_in_reference_Part";auto q=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,(uintptr_t)reference.cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h),t.start,nativeTimeVerifiedCalls((uintptr_t)h));if(!q.available||native_time_endpoint::bits(q.seconds)!=native_time_endpoint::bits(t.start)||native_time_endpoint::bits(q.native)!=native_time_endpoint::bits(q.secondNative))return "reference_start_must_be_exact_canonical_project_seconds";
  if(r.unshared){
   auto old=readVerifiedContextNativeEndpoint((uintptr_t)reference.cc,h,before.part.childNativeStart[i]);
   if(!old.available||!old.endpoint.canonicalIdempotent||!old.endpoint.storedReconstructionExact||
      old.endpoint.scalarBits!=native_time_endpoint::bits(before.part.all.read.rows[i].start)||
      k>=r.oldTicks.size()||old.endpoint.absoluteBits!=r.oldTicks[k]||native_time_endpoint::bits(q.native)!=r.newTicks[k])
    return "unshared_CC_project_tick_conflict_before_staging";
  }
  t.nativeStart=q.contextLocalNative;t.nativeLength=0;
  if(t.kind==MidiUnifiedNote){auto old=readVerifiedContextNativeEndpoint((uintptr_t)reference.cc,h,before.part.childNativeStart[i]);if(!old.available||!old.endpoint.canonicalIdempotent||!old.endpoint.storedReconstructionExact||old.endpoint.scalarBits!=native_time_endpoint::bits(before.part.all.read.rows[i].start))return "reference_before_Note_anchor_must_reconstruct_exactly";auto plan=planVerifiedNativeDuration((uintptr_t)reference.cc,t.id-0x20,h,before.part.all.read.rows[i].start,t.start,t.end);if(!plan.available||!plan.endpointIdentityAccepted||plan.stagedNativeLength!=plan.desiredNativeLength||native_time_endpoint::bits(plan.beforeNative)!=old.endpoint.absoluteBits||native_time_endpoint::bits(plan.startNative-q.contextOriginNative)!=native_time_endpoint::bits(t.nativeStart))return plan.error?plan.error:"original_Note_duration_plan_required";t.nativeLength=plan.desiredNativeLength;t.stageDuration=plan.stagingSeconds;}
  t.changed=native_time_endpoint::bits(t.nativeStart)!=t.expectedStart||(t.kind==MidiUnifiedNote&&native_time_endpoint::bits(t.nativeLength)!=t.expectedLength);if(t.changed){changedIDs.push_back(t.id);out.items[out.count++].eventId=t.id;}
 }
 *wanted=before;
 for(auto id:cohort){auto storage=std::make_unique<NormalLeftFrame>();auto*f=member(*wanted,id,*storage)?storage.get():nullptr;part_endpoint_batch::Target own;for(auto&v:identities)if(v.part==id)for(auto a:v.path){if(!own.path.empty())own.path+='.';own.path+=std::to_string(a);}if(!f||!part_endpoint_batch::acquire(p,h,own)||own.part!=id||!part_endpoint_batch::formalContextGetterRoles(own.cc,h))return "every_member_formal_mapper_required";
  const RowIndex fAt(f->part.all.read),cAt(f->curves.read);auto snap=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)own.cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));
  for(auto&t:items){int i=fAt(t.id),c=cAt(t.id);if(i<0||c<0)return "same_child_identity_in_every_member_required";double scalar=0,duration=0;if(!memberSpan(t.nativeStart,t.nativeLength,t.kind==MidiUnifiedNote,[&](double local,double delta,double&s){return exactMapWith(snap,(uintptr_t)own.cc,h,local,delta,s);},scalar,duration))return "every_alias_planned_endpoint_must_reconstruct_exactly";
   if(t.kind==MidiUnifiedNote){auto d=readEffectiveDurationDescriptor((uintptr_t)own.cc,t.id-0x20,h);if(!d.available||!normalLeftDescriptorEqual(d.descriptor,f->childDescriptor))return "every_alias_Note_effective_duration_descriptor_required";}
   f->part.childNativeStart[i]=t.nativeStart;f->part.childNativeLength[i]=t.nativeLength;f->part.all.read.rows[i].start=f->curves.read.rows[c].start=scalar;if(t.kind==MidiUnifiedNote)f->part.all.read.rows[i].duration=f->curves.read.rows[c].duration=duration;
  }
  {auto again=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)own.cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));if(!snapSame(snap,again))return "every_alias_planned_endpoint_must_reconstruct_exactly";}
  if(!storeMember(*wanted,id,*f))return "bounded_linked_time_projection_failed";
 }
 return nullptr;
 }
 bool qualify(const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*t,int n){if(!midiUnifiedEqual(before.part.all,s)||n!=(int)changedIDs.size())return false;for(int i=0;i<n;++i)if(t[i].eventId!=changedIDs[i])return false;return true;}
 bool projectedEqual(const NormalLeftFrame&expect,const NormalLeftFrame&actual,const unsigned char*h){auto e=std::make_unique<NormalLeftFrame>(expect);std::vector<uintptr_t>b,a;for(int i=0;i<expect.part.all.read.count;++i)b.push_back(expect.part.all.read.rows[i].eventId);for(int i=0;i<actual.part.all.read.count;++i)a.push_back(actual.part.all.read.rows[i].eventId);std::unordered_set<uintptr_t>moved;for(auto&t:items)if(t.changed&&native_time_endpoint::bits(t.nativeStart)!=t.expectedStart)moved.insert(t.id);   // build 50: first item per id, as the old loop (ids are unique)
  if(!untouchedSubsequence(b,a,[&](uintptr_t id){return moved.count(id)!=0;}))return false;
  if(!midi_family_fields_edit::reorderExpected(*e,actual))return false;
  for(int i=0;i<e->part.all.read.count;++i)if(native_time_endpoint::bits(e->part.childNativeStart[i])!=native_time_endpoint::bits(actual.part.childNativeStart[i])||native_time_endpoint::bits(e->part.childNativeLength[i])!=native_time_endpoint::bits(actual.part.childNativeLength[i]))return false;
  // Only source-derived point durations may vary; Note length/native endpoints remain exact.
  bool cc=false,point=false;for(int i=0;i<e->part.all.extraCount;++i){int k=e->part.all.extra[i].kind;if(k<1||k>5)return false;cc|=k==2;point|=k>=3;}if((cc&&!ccDerivedDurationProfile(h))||(point&&!verifyFamilyDerivedDurations(actual.part,h)))return false;
  const RowIndex curveAt(e->curves.read);
  for(int i=0;i<e->part.all.read.count;++i){auto*x=midiUnifiedExtra(e->part.all,e->part.all.read.rows[i].eventId);if(x&&x->kind!=MidiUnifiedNote){auto*r=midiNoteTimeRow(actual.part.all.read,x->eventId);int c=curveAt(x->eventId);if(!r||c<0||!std::isfinite(r->duration))return false;e->part.all.read.rows[i].duration=e->curves.read.rows[c].duration=r->duration;}}
  return normalLeftFramesEqual(*e,actual);
 }
 bool pointScalars(BridgeUnknown*p,uintptr_t id,const NormalLeftFrame&actual,const unsigned char*h){bool ok=false;auto body=[&]{ok=pointScalarsUnguarded(p,id,actual,h);};return nativeGuardedWindow(body,"linked_point_scalars")&&ok;}
 bool pointScalarsUnguarded(BridgeUnknown*p,uintptr_t id,const NormalLeftFrame&actual,const unsigned char*h){part_endpoint_batch::Target own;for(auto&v:identities)if(v.part==id)for(auto a:v.path){if(!own.path.empty())own.path+='.';own.path+=std::to_string(a);}if(!part_endpoint_batch::acquire(p,h,own)||own.part!=id)return false;using Length=double(*)(void*);auto calls=nativeTimeVerifiedCalls((uintptr_t)h);
  NativeRegionCacheScope regions;const auto memberSnap=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)own.cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));   // build 50: once per member (was once per event)
  // Build 51 (live build 49: one-row CC move cost ~18 ms per event IN THE PART): every event's start endpoint was read with
  // readVerifiedContextNativeEndpoint unscoped and unprofiled -- 3 roundtrip queries, 2 snapshot reads and the full pinned
  // binary re-verification per event. Now the context is qualified once per member (NativeTimeContextReadScope + profile)
  // and revalidated after the loop; per event only the pure tempo-map conversions remain. A context the scope cannot
  // qualify falls back to the old per-event route (same result, old cost).
  NativeTimeReadProfile timeProfile;NativeTimeContextReadScope timeScope(timeSnapshotCandidateImageSize(h));
  const bool scoped=timeScope.qualify(nullptr,timeSnapshotCandidateRead,(uintptr_t)own.cc,(uintptr_t)h,calls,&timeProfile);
  for(int i=0;i<actual.part.all.read.count;++i){auto&r=actual.part.all.read.rows[i];auto*x=midiUnifiedExtra(actual.part.all,r.eventId);if(!x||x->kind<1||x->kind>5)return false;if(x->kind==1)continue;size_t primaryVT=x->kind==2?0x5f3d078:x->kind==3?0x5f3cab8:x->kind==4?0x5f3c4f8:0x5f3d638;void*primary=(void*)(r.eventId-0x20),*vt=nullptr,*getter=nullptr;if(!nativePointerAt(primary,0,&vt)||vt!=h+primaryVT||!nativePointerAt(vt,29*8,&getter)||getter!=h+0x1baea30)return false;if(x->kind==2?!ccDerivedDurationProfile(h):!familyPointDurationBinary(h))return false;
   double length=((Length)getter)(primary);auto start=scoped?readVerifiedContextNativeEndpoint((uintptr_t)own.cc,h,actual.part.childNativeStart[i],&timeProfile,&timeScope):readVerifiedContextNativeEndpoint((uintptr_t)own.cc,h,actual.part.childNativeStart[i]);const auto&snap=memberSnap;if(!std::isfinite(length)||!start.available||start.endpoint.scalarBits!=native_time_endpoint::bits(r.start)||!snap.legacy.available||!normalLeftDescriptorEqual(snap.legacy.descriptor58,actual.childDescriptor)||!normalLeftDescriptorEqual(snap.origin.descriptor88,actual.childOriginDescriptor)||native_time_endpoint::bits(snap.origin.coordinate)!=native_time_endpoint::bits(actual.childOrigin))return false;
   auto*map=(void*)(uintptr_t)snap.legacy.descriptor58.payload8;double nativeEnd=start.endpoint.projected+length;double end=calls.toScalar(map,nativeEnd),again=calls.toScalar(map,nativeEnd);double duration=end-start.endpoint.scalar;double lengthAgain=((Length)getter)(primary);if(!std::isfinite(nativeEnd)||!std::isfinite(duration)||native_time_endpoint::bits(length)!=native_time_endpoint::bits(lengthAgain)||native_time_endpoint::bits(end)!=native_time_endpoint::bits(again)||native_time_endpoint::bits(duration)!=native_time_endpoint::bits(r.duration))return false;
  }if(scoped&&(!timeScope.revalidate()||!timeProfile.revalidate()))return false;auto memberAgain=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)own.cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));return snapSame(memberSnap,memberAgain);
 }
 bool effect(const part_geometry::Frame&now){auto*h=(const unsigned char*)GetModuleHandleW(nullptr);auto e=std::make_unique<part_geometry::Frame>(*wanted);for(auto id:cohort){auto expected=std::make_unique<NormalLeftFrame>(),actual=std::make_unique<NormalLeftFrame>();if(!member(*e,id,*expected)||!member(now,id,*actual))return false;auto*p=currentProjectOwned();bool scalar=p&&(uintptr_t)p==root&&pointScalars(p,id,*actual,h);if(p)p->release();if(!scalar||!projectedEqual(*expected,*actual,h))return false;if(!storeMember(*e,id,*actual))return false;}return part_geometry::same(*e,now);}
 bool effectSnapshot(const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){return midiUnifiedEqual(before.part.all,b)&&afterCaptured&&midiUnifiedEqual(after.part.all,a);}
 bool planUnchanged(BridgeUnknown*p){auto fresh=std::make_unique<Protection>();fresh->before=before;fresh->part=part;fresh->backing=backing;fresh->identities=identities;fresh->cohort=cohort;MidiNoteBatchRequest unused;if(fresh->planTimes(p,requested,unused)||fresh->changedIDs!=changedIDs||!part_geometry::same(*wanted,*fresh->wanted)||fresh->items.size()!=items.size())return false;for(size_t i=0;i<items.size();++i){auto&a=items[i];auto&b=fresh->items[i];if(native_time_endpoint::bits(a.nativeStart)!=native_time_endpoint::bits(b.nativeStart)||native_time_endpoint::bits(a.nativeLength)!=native_time_endpoint::bits(b.nativeLength)||native_time_endpoint::bits(a.stageDuration)!=native_time_endpoint::bits(b.stageDuration))return false;}return true;}
 bool boundary(int phase){bool ok=false;auto body=[&]{ok=boundaryUnguarded(phase);};return nativeGuardedWindow(body,"linked_boundary")&&ok;}
 bool boundaryUnguarded(int phase){if(pid!=GetCurrentProcessId())return false;NativeRegionCacheScope regions;   // build 50: one read stretch per boundary check
  auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto*h=(const unsigned char*)GetModuleHandleW(nullptr);auto a=project_part_repeat::census(p,h);auto f=std::make_unique<part_geometry::Frame>();midi_note_mute::States flags;bool ok=a.complete&&linked_part_cohort::sameIdentities(identities,rows(a))&&part_geometry::capture(p,part,h,*f)&&midi_note_mute::collect(*f,h,flags)&&midi_note_mute::same(source,flags)&&emptyExpression(p,h)&&(phase!=0||planUnchanged(p));auto b=project_part_repeat::census(p,h);p->release();if(!ok||!b.complete||!project_part_repeat::same(a,b))return false;if(phase==0||phase==3)return part_geometry::same(before,*f);if(phase==1){after=*f;afterCaptured=true;return effect(after);}return afterCaptured&&part_geometry::same(after,*f);}
 MidiNoteBatchStage stage(BridgeUnknown*const*events,BridgeUnknown*c,BridgeUnknown*edit,const unsigned char*h){MidiNoteBatchStage out;out.ready=true;out.error=nullptr;/*R79 (build 51): id -> item indices once (was a scan of every item per changed id, O(n^2))*/std::unordered_map<uintptr_t,std::vector<size_t>>itemAt;itemAt.reserve(items.size());for(size_t k=0;k<items.size();++k)itemAt[items[k].id].push_back(k);for(size_t i=0;i<changedIDs.size();++i){if(!events[i]||(uintptr_t)events[i]!=changedIDs[i]){out.error="linked_time_child_identity_changed";return out;}auto found=itemAt.find(changedIDs[i]);if(found!=itemAt.end())for(size_t k:found->second){auto&t=items[k];const char*error=nullptr;bool ok=false;bool move=native_time_endpoint::bits(t.nativeStart)!=t.expectedStart;if(t.kind==MidiUnifiedNote){auto s=stageMidiExistingNoteTime(events[i],c,edit,h,move,t.start,true,t.stageDuration);ok=!s.error;error=s.error;out.commands+=int(move)+1;}else if(t.kind==MidiUnifiedCC){MidiControllerChange change;change.start=true;change.startSeconds=t.start;auto s=stageLinkedControllerStart(events[i],c,edit,h,change);ok=!s.error;error=s.error;++out.commands;}else{ok=midi_family_fields::stage(events[i],c,edit,h,t.kind,false,0,true,t.start,&error);++out.commands;}if(!ok){out.error=error?error:"original_linked_time_stage_refused";return out;}++out.targets;}}return out;}
 void emit(FILE*f,const MidiUnifiedSnapshot&s){fputc('[',f);for(size_t i=0;i<items.size();++i){auto&t=items[i];auto*r=midiNoteTimeRow(s.read,t.id);fprintf(f,"%s{\"event_id\":\"%llx\",\"kind\":%d,\"start_seconds\":",i?",":"",(unsigned long long)t.id,t.kind);if(r)fprintf(f,"%.17g",r->start);else fputs("null",f);fputs(",\"Note_duration_seconds\":",f);if(r&&t.kind==MidiUnifiedNote)fprintf(f,"%.17g",r->duration);else fputs("null",f);fprintf(f,",\"planned_stored_start_bits\":\"%016llx\",\"planned_Note_length_bits\":\"%016llx\"}",(unsigned long long)native_time_endpoint::bits(t.nativeStart),(unsigned long long)native_time_endpoint::bits(t.nativeLength));}fputc(']',f);}
};
static void run(FILE*f,unsigned long long id,const char*arg){Request r;auto fail=[&](const char*e){fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":",f);jsonString(f,e);fputc('}',f);};if(!parse(arg,r)||r.context.pid!=GetCurrentProcessId()){fail("closed_reference_canonical_linked_time_request_required");return;}if(collectNativeOrdinaryEditPending().any()){fail("resolve_pending_receipts_before_linked_time");return;}auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=r.context.root){if(p)p->release();fail("expected_active_project_required");return;}auto protect=std::make_shared<Protection>();protect->pid=r.context.pid;protect->root=r.context.root;protect->part=r.context.mute.scope.part.partId;bool captured=protect->capture(p,r.context);MidiNoteBatchRequest out;const char*error=captured?protect->planTimes(p,r,out):"complete_exact_cohort_music_mutes_empty_NE_required";p->release();if(error){fail(error);return;}if(!protect->boundary(0)){fail("whole_cohort_changed_before_time_delegate");return;}
 if(r.unshared){
  fprintf(f,"\"scope_guard_verified\":true,\"scope_project_root\":\"%llx\",\"scope_part_id\":\"%llx\",\"shared_content_policy\":\"refuse_shared_contents\",\"formal_backing_token\":\"%llx\",\"expected_project_tick_bits\":\"%016llx\",\"target_project_tick_bits\":\"%016llx\",",
          (unsigned long long)r.context.root,(unsigned long long)protect->part,(unsigned long long)protect->backing,
          (unsigned long long)r.oldProjectTick,(unsigned long long)r.newProjectTick);
 }
 fprintf(f,"\"semantic_action\":\"%s\",\"cohort_size\":%zu,\"reference_Part_id\":\"%llx\",\"each_alias_uses_own_mapper\":true,\"shared_stored_native_plan\":%s,\"point_duration_is_not_editable_length\":true,\"NE_policy\":\"complete_empty_required\",\"Part_edges_offset_unchanged\":true,\"ordinary_copies_mutes_CCshape_guarded\":true,",r.unshared?"unshared_CC_reference_canonical_time_geometry":"linked_reference_canonical_time_geometry",protect->cohort.size(),(unsigned long long)protect->part,r.unshared?"false":"true");if(!out.count){fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true}",f);return;}
 // All legacy request flags stay false: the existing default-off external stage/effect hooks
 // own the explicit time plan, while the original aggregate/history/receipt remains unchanged.
 NativePlannedTypedFieldAdapter adapter;adapter.qualify=[protect](const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*t,int n){return protect->qualify(s,t,n);};adapter.stage=[protect](BridgeUnknown*const*e,BridgeUnknown*c,BridgeUnknown*a,const unsigned char*h){return protect->stage(e,c,a,h);};adapter.effect=[protect](const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){return protect->effectSnapshot(b,a);};adapter.emit=[protect](FILE*out,const MidiUnifiedSnapshot&s){protect->emit(out,s);};
 if(r.unshared){
  adapter.units="project_canonical_seconds_and_exact_native_project_ticks";
  adapter.scope="one_existing_unshared_CC_point; full_Part_payload_curves_mutes_and_project_peers_guarded";
 }
 runNativePlannedNotesBatchTransaction(f,id,out,false,&protect->before.part.all,[protect](int p){return protect->boundary(p);},false,false,&adapter);
}
}
