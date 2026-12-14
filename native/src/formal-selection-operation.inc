#pragma once
#include <memory>
#include <new>
#include "formal-selection-native.inc"
#include "formal-selection-payload.inc"
#include "formal-selection-rebase.hpp"
struct FormalEditorSelectionRequest{MidiNoteReadArgument part;uintptr_t view=0;GrowVec<uintptr_t> ids;unsigned count=0;FormalSelectionScope scope=FormalSelectionScope::ExplicitPart;FormalSelectionMode mode=FormalSelectionMode::Add;FormalSelectionDomain domain=FormalSelectionDomain::Events;};
#ifndef FORMAL_SELECTION_RUNTIME
#define FORMAL_SELECTION_RUNTIME FormalSelectionNativeRuntime
#endif
#ifndef FORMAL_SELECTION_CONTEXT_READ
#define FORMAL_SELECTION_CONTEXT_READ formalSelectionNativeEnumerateContext
#endif
#ifdef FORMAL_SELECTION_FIXTURE
struct FormalEditorSelectionSession;
static bool formalFixtureInitialize(FormalEditorSelectionSession*,const FormalEditorSelectionRequest&,bool);
static bool formalFixtureScopeGuard(FormalEditorSelectionSession*);
static bool formalFixtureReadAll(FormalEditorSelectionSession*,FormalSelectionEvent*);
static bool formalFixtureRebaseRestore(FormalEditorSelectionSession*);
#endif
static bool formalSelectionHex(const char*b,const char*e,uintptr_t&out){out=0;if(!b||!e||b==e||e-b>16)return false;for(auto p=b;p<e;++p){unsigned d=*p>='0'&&*p<='9'?*p-'0':*p>='a'&&*p<='f'?*p-'a'+10:*p>='A'&&*p<='F'?*p-'A'+10:16;if(d>15||out>(UINTPTR_MAX-d)/16)return false;out=out*16+d;}return out!=0;}
static bool parseFormalEditorSelectionRequest(const char*arg,bool write,FormalEditorSelectionRequest&r){
 r={};const size_t prefix=write?strlen("set_editor_event_selection:"):strlen("inspect_editor_event_selection:");if(!arg||!*arg||strlen(arg)+prefix>=bridge_ceiling::kWireBytes)return false;
 unsigned seen=0;char part[512]{};bool none=false;std::unordered_set<uintptr_t> seenIds;   // build 45: ids were [128] in a 4096-byte wire
 for(auto p=arg;*p;){auto e=strchr(p,':');if(!e)e=p+strlen(p);auto equals=(const char*)memchr(p,'=',e-p);if(!equals||equals==p||equals+1==e)return false;auto v=equals+1;size_t k=equals-p,n=e-v;
  auto key=[&](const char*s){return k==strlen(s)&&! compat_pins::compare(p,s,k);};unsigned bit=0;
  if(key("part_path")){bit=1;if(n+11>=sizeof(part))return false;memcpy(part,"part_path=",10);memcpy(part+10,v,n);}
  else if(key("view")){bit=2;if(!formalSelectionHex(v,e,r.view))return false;}
  else if(key("scope")){bit=4;if(n==4&&! compat_pins::compare(v,"part",4))r.scope=FormalSelectionScope::ExplicitPart;else if(n==6&&! compat_pins::compare(v,"editor",6))r.scope=FormalSelectionScope::AllEditorMemberParts;else return false;}
  else if(key("domain")){bit=32;if(n==5&&! compat_pins::compare(v,"notes",5))r.domain=FormalSelectionDomain::Notes;else if(n==11&&! compat_pins::compare(v,"controllers",11))r.domain=FormalSelectionDomain::Controllers;else if(n==6&&! compat_pins::compare(v,"events",6))r.domain=FormalSelectionDomain::Events;else return false;}
  else if(write&&key("mode")){bit=8;if(n==3&&! compat_pins::compare(v,"add",3))r.mode=FormalSelectionMode::Add;else if(n==6&&! compat_pins::compare(v,"remove",6))r.mode=FormalSelectionMode::Remove;else if(n==7&&! compat_pins::compare(v,"replace",7))r.mode=FormalSelectionMode::Replace;else return false;}
  else if(write&&key("event_ids")){bit=16;if(n==4&&! compat_pins::compare(v,"none",4))none=true;else for(auto q=v;q<e;){auto comma=(const char*)memchr(q,',',e-q);if(!comma)comma=e;if(r.count>=formalSelectionCap||!formalSelectionHex(q,comma,r.ids[r.count]))return false;if(!seenIds.insert(r.ids[r.count]).second)return false;++r.count;if(comma==e)break;q=comma+1;if(q==e)return false;}}
  else return false;
  if(seen&bit)return false;seen|=bit;if(!*e)break;p=e+1;if(!*p)return false;
 }
 return (seen&~32u)==(write?31u:7u)&&midiNoteReadArgument(part,&r.part)&&r.part.hasPartPath&&!r.part.hasPitchFilter&&(!write||(none?r.mode==FormalSelectionMode::Replace:r.count!=0));
}
struct FormalEditorOwnedSource{uintptr_t window=0,mtime=0,unit=0,view=0;EditorUnitSelectionViews graph;};
static bool formalLocateOwnedSource(uintptr_t image,uintptr_t view,uintptr_t requestedPartPrimary,FormalEditorOwnedSource&out){
 out={};native_window_context::Result windows;if(!native_window_context::acquire(image,nativeWindowContextRead,windows))return false;unsigned found=0;
 for(unsigned wi=0;wi<windows.count;++wi){modern_time_context::Result mt;if(!modern_time_context::acquire(image,windows.rows[wi].owner,nativeWindowContextRead,mt))continue;EditorOwnedViews owned;if(!readEditorOwnedViews(image,mt.primary,nativeWindowContextRead,owned))continue;
  for(int ui=0;ui<owned.count;++ui){if(!owned.rows[ui].current)continue;EditorUnitSelectionViews graph;if(!readEditorUnitSelectionViews(image,owned.rows[ui].object,mt.primary,nativeWindowContextRead,graph))continue;bool hasView=false,hasPart=false;for(int j=0;j<graph.views.count;++j)hasView|=graph.views.rows[j].object==view;
   for(int j=0;j<graph.contexts.count;++j){uintptr_t held=0;if(graph.contexts.rows[j].vtable==image+0x61d4d78&&nativeWindowContextRead(graph.contexts.rows[j].object+0x28,&held,8)&&held==requestedPartPrimary)hasPart=true;}
   if(!hasView||!hasPart)continue;if(found){if(out.mtime!=mt.primary||out.unit!=graph.unit)return false;continue;}out.window=windows.rows[wi].window;out.mtime=mt.primary;out.unit=graph.unit;out.view=view;out.graph=graph;++found;
  }
 }
 return found==1;
}
static bool sameFormalOwnedGraph(const FormalEditorOwnedSource&a,const FormalEditorOwnedSource&b){
 if(a.window!=b.window||a.mtime!=b.mtime||a.unit!=b.unit||a.view!=b.view||a.graph.contextIndex!=b.graph.contextIndex||a.graph.contexts.count!=b.graph.contexts.count||a.graph.views.count!=b.graph.views.count)return false;
 for(int i=0;i<a.graph.contexts.count;++i)if(a.graph.contexts.rows[i].object!=b.graph.contexts.rows[i].object||a.graph.contexts.rows[i].vtable!=b.graph.contexts.rows[i].vtable)return false;
 for(int i=0;i<a.graph.views.count;++i)if(a.graph.views.rows[i].object!=b.graph.views.rows[i].object||a.graph.views.rows[i].vtable!=b.graph.views.rows[i].vtable)return false;return true;
}
static ExistingDeleteFrame formalSelectionScratchFrame;static MidiNoteRead formalSelectionScratchPlain;
struct FormalEditorSelectionSession{
 BridgeUnknown*project=nullptr,*anchorPrimary=nullptr;GrowVec<BridgeUnknown*> eventRefs;   /* build 45: event rows were [512] */MidiCensusFind anchorFind;std::vector<MidiCensusFind> finds;   /* build 46: editor members were [128] */FormalEditorSelectionRequest request;FormalEditorOwnedSource source;FormalMidiSelectionBinding binding;FormalSelectionStoreLease lease;
 std::vector<FormalSelectionContextMember> members;unsigned memberCount=0,rowCount=0,scopeCount=0;GrowVec<FormalSelectionEvent> all,scopeRows,afterAll;GrowVec<unsigned> scopeToAll;bool identityGuardOnly=false;std::deque<bool> memberFull;bool notificationOutstanding=false,afterComplete=false,allKnown=false,fullPayload=false,nativeGetterCalled=false;const char*error=nullptr;
 std::vector<std::unique_ptr<ExistingDeleteFrame>> frames;std::vector<std::unique_ptr<MidiNoteRead>> plain;FormalSelectionPlan plan;
 ~FormalEditorSelectionSession(){lease.clear();for(auto p:eventRefs)if(p)p->release();for(auto&x:finds)releaseMidiCensusFind(x);if(anchorPrimary)anchorPrimary->release();releaseMidiCensusFind(anchorFind);if(project)project->release();}
 bool fail(const char*s){error=s;return false;}
 bool scopeGuard(){
 error=nullptr;
#ifdef FORMAL_SELECTION_FIXTURE
 return formalFixtureScopeGuard(this);
#else
  auto fresh=currentProjectOwned();bool okay=fresh&&fresh==project;if(fresh)fresh->release();if(!okay)return fail("selection_project_changed");
  if(formalSelectionLightGuardActive){   // build 45: inside a large batch (see formal-selection-execute.hpp)
   if(lease.owned){FormalMidiSelectionBinding nowBinding;if(!bindFormalMidiSelectionStore(binding.image,binding.view,nativeWindowContextRead,nowBinding)||!sameFormalMidiSelectionBinding(binding,nowBinding))return fail("selection_exact_store_binding_changed");}
   return true;}
  MidiCensusFind anchor;okay=midiNoteTimeResolve(project,request.part,anchor)&&anchor.event==anchorFind.event;releaseMidiCensusFind(anchor);if(!okay)return fail("selection_anchor_path_changed");
  FormalEditorOwnedSource now;if(!formalLocateOwnedSource((uintptr_t)GetModuleHandleW(nullptr),request.view,(uintptr_t)anchorPrimary,now)||!sameFormalOwnedGraph(source,now))return fail("selection_editor_owned_graph_or_current_part_changed");
  if(lease.owned){FormalMidiSelectionBinding nowBinding;if(!bindFormalMidiSelectionStore(binding.image,binding.view,nativeWindowContextRead,nowBinding)||!sameFormalMidiSelectionBinding(binding,nowBinding))return fail("selection_exact_store_binding_changed");}
  for(unsigned i=0;i<memberCount;++i){uintptr_t held=0;if(!nativeWindowContextRead(members[i].context+0x28,&held,8)||held!=members[i].partPrimary)return fail("selection_part_membership_changed");MidiNoteReadArgument target;target.hasPartId=true;target.partId=members[i].partId;MidiCensusFind freshPart;okay=midiNoteTimeResolve(project,target,freshPart)&&freshPart.event==finds[i].event;releaseMidiCensusFind(freshPart);if(!okay)return fail("selection_member_no_longer_in_project");
   if(identityGuardOnly)continue;
   formalSelectionScratchPlain=MidiNoteRead{};if(!midiNoteTimeSnapshot(project,members[i].partId,formalSelectionScratchPlain)||!midiNoteTimeEqual(*plain[i],formalSelectionScratchPlain))return fail("selection_member_basic_snapshot_changed");
   if(frames[i]){bool complete=false;if(!formalSelectionKnownPayload(finds[i],formalSelectionScratchPlain,(const unsigned char*)GetModuleHandleW(nullptr),formalSelectionScratchFrame,complete)||complete!=memberFull[i]||!existingDeleteFrameEqual(*frames[i],formalSelectionScratchFrame))return fail("selection_native_scalar_curve_or_member_payload_changed");}
  }
  return true;
#endif
 }
 bool rebaseRestorePayload(){
#ifdef FORMAL_SELECTION_FIXTURE
 return formalFixtureRebaseRestore(this);
#else
 // Cross-request restore preserves identities and expected selected flags, but
 // captures musical values afresh. A legitimate pitch/time edit is not undone.
 identityGuardOnly=true;bool identityOkay=scopeGuard();identityGuardOnly=false;if(!identityOkay)return false;
 GrowVec<FormalSelectionEvent> selected;if(!readAllSelection(selected))return false;for(unsigned i=0;i<rowCount;++i)if(selected[i].selectedKnown!=afterAll[i].selectedKnown||(selected[i].selectedKnown&&selected[i].selected!=afterAll[i].selected))return fail("formal_selection_after_state_changed_restore_refused");
 std::vector<std::unique_ptr<MidiNoteRead>> nextPlain(memberCount);std::vector<std::unique_ptr<ExistingDeleteFrame>> nextFrames(memberCount);std::deque<bool> nextFull(memberCount,false);
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);
 for(unsigned i=0;i<memberCount;++i){nextPlain[i].reset(new(std::nothrow)MidiNoteRead);nextFrames[i].reset(new(std::nothrow)ExistingDeleteFrame);if(!nextPlain[i]||!nextFrames[i])return fail("selection_restore_rebase_allocation_failed");if(!midiNoteTimeSnapshot(project,members[i].partId,*nextPlain[i]))return fail("selection_restore_fresh_payload_unreadable");
  if(!formalSelectionSameMemberIdentities(*plain[i],*nextPlain[i]))return fail("selection_restore_event_membership_or_class_changed");
  unsigned expected=0;for(unsigned k=0;k<rowCount;++k)if(all[k].partId==members[i].partId)++expected;if(expected!=(unsigned)nextPlain[i]->count)return fail("selection_restore_event_membership_changed");
  // build 45: hashed (was rows x all x old rows)
  std::unordered_multimap<uintptr_t,uintptr_t> oldClass;std::unordered_map<uintptr_t,std::vector<unsigned>> rowsOfEvent;std::unordered_set<uintptr_t> seenNext;
  for(int old=0;old<plain[i]->count;++old)oldClass.emplace(plain[i]->rows[old].eventId,(uintptr_t)plain[i]->rows[old].vtableRaw);
  for(unsigned k=0;k<rowCount;++k)if(all[k].partId==members[i].partId)rowsOfEvent[all[k].eventId].push_back(k);
  for(int j=0;j<nextPlain[i]->count;++j){auto&r=nextPlain[i]->rows[j];unsigned matched=0;auto rowsHit=rowsOfEvent.find(r.eventId);if(rowsHit!=rowsOfEvent.end())for(unsigned k:rowsHit->second){bool originalClass=false;{auto range=oldClass.equal_range(r.eventId);for(auto o=range.first;o!=range.second;++o)if(o->second==(uintptr_t)r.vtableRaw)originalClass=true;}if(!originalClass)return fail("selection_restore_event_class_changed");FormalEventSelectionRead actual;bool known=readFormalEventSelection((uintptr_t)h,all[k].primary,r.eventId,nativeWindowContextRead,formalSelectionNativeBool,actual);if(actual.family!=all[k].family||known!=all[k].selectedKnown)return fail("selection_restore_event_family_or_identity_changed");++matched;}if(matched!=1)return fail("selection_restore_event_membership_changed");if(!seenNext.insert(r.eventId).second)return fail("selection_restore_duplicate_event_identity");}
  if(!formalSelectionKnownPayload(finds[i],*nextPlain[i],h,*nextFrames[i],nextFull[i]))return fail("selection_restore_fresh_native_payload_unreadable");
 }
 // Re-read all fresh payloads before committing the baseline; this also pins
 // this operation to current native order after a legal event-time edit.
 identityGuardOnly=true;identityOkay=scopeGuard();identityGuardOnly=false;if(!identityOkay)return false;
 for(unsigned i=0;i<memberCount;++i){formalSelectionScratchPlain=MidiNoteRead{};bool full=false;if(!midiNoteTimeSnapshot(project,members[i].partId,formalSelectionScratchPlain)||!midiNoteTimeEqual(*nextPlain[i],formalSelectionScratchPlain)||!formalSelectionKnownPayload(finds[i],formalSelectionScratchPlain,h,formalSelectionScratchFrame,full)||full!=nextFull[i]||!existingDeleteFrameEqual(*nextFrames[i],formalSelectionScratchFrame))return fail("selection_restore_fresh_payload_unstable");}
 if(!readAllSelection(selected))return false;for(unsigned i=0;i<rowCount;++i)if(selected[i].selectedKnown!=afterAll[i].selectedKnown||(selected[i].selectedKnown&&selected[i].selected!=afterAll[i].selected))return fail("formal_selection_after_state_changed_restore_refused");
 fullPayload=true;for(unsigned i=0;i<memberCount;++i){plain[i]=std::move(nextPlain[i]);frames[i]=std::move(nextFrames[i]);memberFull[i]=nextFull[i];fullPayload&=nextFull[i];}return scopeGuard();
#endif
 }
 static bool guard(void*ptr){return ((FormalEditorSelectionSession*)ptr)->scopeGuard();}
 bool readAllSelection(GrowVec<FormalSelectionEvent>&out){out.resize(rowCount);return readAllSelection(out.v.empty()?nullptr:out.v.data());}   // build 45: sized storage
 bool readAllSelection(FormalSelectionEvent*out){
#ifdef FORMAL_SELECTION_FIXTURE
 return formalFixtureReadAll(this,out);
#else
  for(unsigned i=0;i<rowCount;++i){out[i]=all[i];FormalEventSelectionRead r;bool read=readFormalEventSelection((uintptr_t)GetModuleHandleW(nullptr),all[i].primary,all[i].eventId,nativeWindowContextRead,formalSelectionNativeBool,r);if(!read&&all[i].selectedKnown)return fail(r.error);out[i].family=r.family;out[i].selectedKnown=read;out[i].selected=read?r.selected:false;}return true;
#endif
 }
 bool initialize(const FormalEditorSelectionRequest&r,bool requirePayload){
#ifdef FORMAL_SELECTION_FIXTURE
 return formalFixtureInitialize(this,r,requirePayload);
#else
  request=r;auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!formalSelectionWriterBinary(h)||!midiPartConcreteLayout(h)||!editorUnitSelectionBinary(h))return fail("unsupported_formal_selection_binary");project=currentProjectOwned();if(!project)return fail("no_current_project");
  if(!midiNoteTimeResolve(project,r.part,anchorFind))return fail("fresh_selection_part_path_resolution_failed");unsigned char iid[16];memcpy(iid,h+0x7794438,16);if(anchorFind.event->query(iid,(void**)&anchorPrimary)!=OK||!anchorPrimary)return fail("fresh_anchor_primary_qi_failed");
  if(!formalLocateOwnedSource((uintptr_t)h,r.view,(uintptr_t)anchorPrimary,source))return fail("explicit_view_not_unique_owned_current_unit_part_member");
  memberCount=(unsigned)source.graph.contexts.count;members.assign(memberCount,FormalSelectionContextMember{});finds.resize(memberCount);memberFull.assign(memberCount,false);frames.clear();frames.resize(memberCount);plain.clear();plain.resize(memberCount);std::unordered_set<uintptr_t> seenMemberContexts,seenMemberParts;for(unsigned i=0;i<memberCount;++i){auto&c=source.graph.contexts.rows[i];uintptr_t held=0;if(c.vtable!=(uintptr_t)h+0x61d4d78||!nativeWindowContextRead(c.object+0x28,&held,8)||held>UINTPTR_MAX-0x20||!midiPartConcreteRole((BridgeUnknown*)(held+0x20),h))return fail("unsupported_exact_editor_member_part_context");members[i]={c.object,held,held+0x20};
   if(!seenMemberContexts.insert(members[i].context).second||!seenMemberParts.insert(members[i].partId).second)return fail("duplicate_editor_part_context_member");MidiNoteReadArgument target;target.hasPartId=true;target.partId=members[i].partId;if(!midiNoteTimeResolve(project,target,finds[i])||(uintptr_t)finds[i].event!=members[i].partId)return fail("editor_member_not_in_fresh_project");
   plain[i].reset(new(std::nothrow)MidiNoteRead);frames[i].reset(new(std::nothrow)ExistingDeleteFrame);if(!plain[i]||!frames[i])return fail("selection_snapshot_allocation_failed");if(!midiNoteTimeSnapshot(project,members[i].partId,*plain[i]))return fail("selection_member_snapshot_incomplete");if(!formalSelectionKnownPayload(finds[i],*plain[i],h,*frames[i],memberFull[i])){frames[i].reset();if(requirePayload)return fail("known_member_native_scalar_curve_payload_unreadable");}if(requirePayload&&r.mode==FormalSelectionMode::Replace&&(r.scope==FormalSelectionScope::AllEditorMemberParts||members[i].partId==(uintptr_t)anchorFind.event)&&!memberFull[i])return fail("replace_scope_contains_unknown_selection_family");
   for(int j=0;j<plain[i]->count;++j){if(rowCount>=formalSelectionCap)return fail("complete_editor_member_event_capacity_memory_safety_ceiling");auto&row=plain[i]->rows[j];if(((BridgeUnknown*)row.eventId)->query(iid,(void**)&eventRefs[rowCount])!=OK||!eventRefs[rowCount])return fail("fresh_selection_event_primary_qi_failed");FormalEventSelectionRead selected;bool known=readFormalEventSelection((uintptr_t)h,(uintptr_t)eventRefs[rowCount],row.eventId,nativeWindowContextRead,formalSelectionNativeBool,selected);if(!known&&selected.family)return fail(selected.error);all[rowCount]={(uintptr_t)row.eventId,(uintptr_t)eventRefs[rowCount],members[i].partId,selected.family,known,known&&selected.selected};++rowCount;}
  }
  fullPayload=true;allKnown=true;for(unsigned i=0;i<memberCount;++i)fullPayload&=frames[i]!=nullptr&&memberFull[i];for(unsigned i=0;i<rowCount;++i){allKnown&=all[i].selectedKnown;if(r.scope==FormalSelectionScope::AllEditorMemberParts||all[i].partId==(uintptr_t)anchorFind.event){scopeToAll[scopeCount]=i;scopeRows[scopeCount++]=all[i];}}
  if(!scopeGuard())return false;if(!formalSelectionNativeAcquireBinding((uintptr_t)h,r.view,binding,nativeGetterCalled))return fail(binding.error);if(!lease.acquire(binding,formalSelectionNativePinStore,formalSelectionNativeReleasePinnedStore))return fail("formal_selection_store_pin_failed");return scopeGuard();
#endif
 }
 bool captureAfter(){if(!scopeGuard()||!readAllSelection(afterAll)||!scopeGuard())return false;GrowVec<FormalSelectionEvent> stable;if(!readAllSelection(stable))return false;for(unsigned i=0;i<rowCount;++i)if(stable[i].selectedKnown!=afterAll[i].selectedKnown||(stable[i].selectedKnown&&stable[i].selected!=afterAll[i].selected))return fail("selection_changed_during_after_capture");afterComplete=true;return true;}
};
static std::unique_ptr<FormalEditorSelectionSession> formalEditorSelectionReceipt;
static void clearFormalEditorSelectionReceipt(){formalEditorSelectionReceipt.reset();}
static void formalEmitSelectionRows(FILE*f,const FormalSelectionEvent*rows,unsigned count){fputc('[',f);for(unsigned i=0;i<count;++i){if(i)fputc(',',f);auto&r=rows[i];fprintf(f,"{\"event_id\":\"%llx\",\"primary_token\":\"%llx\",\"part_id\":\"%llx\",\"family\":%d,\"selected_known\":%s,\"selected\":",(unsigned long long)r.eventId,(unsigned long long)r.primary,(unsigned long long)r.partId,r.family,r.selectedKnown?"true":"false");fputs(r.selectedKnown?(r.selected?"true":"false"):"null",f);fputc('}',f);}fputc(']',f);}
static bool formalKnownSelectionEqual(const FormalSelectionEvent*a,const FormalSelectionEvent*b,unsigned count){for(unsigned i=0;i<count;++i)if(a[i].eventId!=b[i].eventId||a[i].primary!=b[i].primary||a[i].partId!=b[i].partId||a[i].selectedKnown!=b[i].selectedKnown||(a[i].selectedKnown&&a[i].selected!=b[i].selected))return false;return true;}
static void inspectFormalEditorEventSelection(FILE*f,const char*arg){
 FormalEditorSelectionRequest req;if(!parseFormalEditorSelectionRequest(arg,false,req)){controlError(f,"invalid_formal_selection_inspect_wire");return;}std::unique_ptr<FormalEditorSelectionSession>s(new(std::nothrow)FormalEditorSelectionSession);if(!s){controlError(f,"selection_allocation_failed");return;}if(!s->initialize(req,false)||!s->captureAfter()){controlError(f,s->error);return;}FormalSelectionContextCapture context;bool ctx=FORMAL_SELECTION_CONTEXT_READ(s->binding,s->members.data(),s->memberCount,context);if(!s->scopeGuard()){controlError(f,s->error);return;}
 fprintf(f,"\"selection_domain\":\"%s\",\"native_context_is_projection\":true,\"projection_is_authorization_boundary\":false,",formalSelectionDomainName(req.domain));
 unsigned known=0,selected=0;for(unsigned i=0;i<s->scopeCount;++i){auto&r=s->afterAll[s->scopeToAll[i]];known+=r.selectedKnown;selected+=r.selectedKnown&&r.selected;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"view_token\":\"%llx\",\"store_token\":\"%llx\",\"native_context_traversal_complete\":%s,\"native_context_error\":",(unsigned long long)req.view,(unsigned long long)s->binding.store,ctx?"true":"false");jsonString(f,context.error);fprintf(f,",\"native_context_failure_primary\":\"%llx\",\"native_context_failure_part_context\":\"%llx\",\"native_context_failure_context_vtable_rva\":\"%llx\",\"native_context_failure_held_part\":\"%llx\"",(unsigned long long)context.failedPrimary,(unsigned long long)context.failedContext,(unsigned long long)(context.failedContextVT?context.failedContextVT-s->binding.image:0),(unsigned long long)context.failedHeldPart);fprintf(f,",\"scope\":\"%s\",\"scope_count\":%u,\"selection_known_count\":%u,\"selected_known_count\":%u,\"selection_unknown_count\":%u,\"all_member_count\":%u,\"all_member_event_count\":%u,\"current_context_index\":%d,\"current_zone_focus_verified\":false,\"full_member_payload_proof\":%s,\"native_source_getter_called\":%s,\"native_setters_called\":0,\"rows\":",req.scope==FormalSelectionScope::ExplicitPart?"part":"editor",s->scopeCount,known,selected,s->scopeCount-known,s->memberCount,s->rowCount,s->source.graph.contextIndex,s->fullPayload?"true":"false",s->nativeGetterCalled?"true":"false");GrowVec<FormalSelectionEvent> rows;rows.resize(s->scopeCount);for(unsigned i=0;i<s->scopeCount;++i)rows[i]=s->afterAll[s->scopeToAll[i]];formalEmitSelectionRows(f,rows,s->scopeCount);fprintf(f,",\"unknown_payload_unassessed\":%s,\"requested_part_is_current_index_member\":%s",s->fullPayload?"false":"true",s->source.graph.contextIndex>=0&&(unsigned)s->source.graph.contextIndex<s->memberCount&&s->members[s->source.graph.contextIndex].partPrimary==(uintptr_t)s->anchorPrimary?"true":"false");fputs(",\"native_context_rows\":[",f);for(unsigned i=0;i<context.count;++i){if(i)fputc(',',f);auto&r=context.rows[i];fprintf(f,"{\"primary_token\":\"%llx\",\"part_context_token\":\"%llx\",\"part_primary_token\":\"%llx\",\"part_id\":\"%llx\"}",(unsigned long long)r.primary,(unsigned long long)r.partContext,(unsigned long long)r.partPrimary,(unsigned long long)r.partId);}fputs("]}",f);
}
static void executePreparedFormalEditorEventSelection(FILE*f,std::unique_ptr<FormalEditorSelectionSession>s,const FormalEditorSelectionRequest&req){
 FORMAL_SELECTION_RUNTIME runtime;if(!runtime.initialize(s->binding.image,req.view,s->scopeRows,s->scopeCount,s->plan,s->members.data(),s->memberCount,s.get(),FormalEditorSelectionSession::guard)){controlError(f,s->error?s->error:"formal_selection_runtime_preflight_failed");return;}
 fprintf(f,"\"selection_domain\":\"%s\",\"native_context_is_projection\":true,\"projection_is_authorization_boundary\":false,",formalSelectionDomainName(req.domain));
 FormalSelectionEffect effect;bool okay=executeFormalSelection(s->scopeRows,s->scopeCount,s->plan,runtime,effect);bool after=s->captureAfter(),isolation=after;unsigned sharedAliasChanges=0;
 std::unordered_map<uintptr_t,unsigned char> desiredByPrimary;   // build 45: bit 1 = some scope row of this primary wants selected, bit 2 = unselected
 if(after&&req.scope==FormalSelectionScope::ExplicitPart)for(unsigned j=0;j<s->scopeCount;++j)desiredByPrimary[s->scopeRows[j].primary]|=s->plan.desired[j]?1:2;
 if(after&&req.scope==FormalSelectionScope::ExplicitPart)for(unsigned i=0;i<s->rowCount;++i)if(s->all[i].partId!=(uintptr_t)s->anchorFind.event&&s->all[i].selectedKnown&&s->afterAll[i].selected!=s->all[i].selected){auto hit=desiredByPrimary.find(s->all[i].primary);bool alias=hit!=desiredByPrimary.end()&&(hit->second&(s->afterAll[i].selected?1:2));if(alias)++sharedAliasChanges;else isolation=false;}
 okay=okay&&after&&isolation;bool changed=after&&!formalKnownSelectionEqual(s->all,s->afterAll,s->rowCount);s->notificationOutstanding=effect.beforeNotified&&!effect.afterNotified;bool retain=effect.beforeNotified&&(changed||!after||s->notificationOutstanding);const char*error=okay?nullptr:!after?s->error:!isolation?"selection_outside_explicit_part_changed":effect.error;
 fprintf(f,"\"ok\":%s,\"effect\":%s,\"changed\":%s,\"partial_effect\":%s,\"view_token\":\"%llx\",\"store_token\":\"%llx\",\"scope\":\"%s\",\"cc_policy\":\"explicit_event_ids_only_not_menu_select_all\",\"before_notified\":%s,\"after_notified\":%s,\"native_mutation_calls\":%u,\"after_selection_complete\":%s,\"restore_available\":%s,\"save_called\":false,\"undo_called\":false,\"redo_called\":false,\"error\":",okay?"true":"false",okay?"true":"false",changed?"true":"false",!okay&&retain?"true":"false",(unsigned long long)req.view,(unsigned long long)s->binding.store,req.scope==FormalSelectionScope::ExplicitPart?"part":"editor",effect.beforeNotified?"true":"false",effect.afterNotified?"true":"false",effect.mutationCalls,after&&s->allKnown?"true":"false",retain&&s->afterComplete?"true":"false");jsonString(f,error);fprintf(f,",\"after_known_selection_captured\":%s,\"restore_contract\":\"original_known_member_selection\"",after?"true":"false");fprintf(f,",\"full_member_payload_proof\":%s,\"unknown_payload_unassessed\":%s,\"member_selection_complete\":%s",s->fullPayload?"true":"false",s->fullPayload?"false":"true",s->allKnown?"true":"false");fprintf(f,",\"shared_native_alias_changed_rows\":%u,\"receipt_retained\":%s,\"per_change_interleave_check\":\"%s\"",sharedAliasChanges,retain?"true":"false",effect.perChangeFullCheck?"all_rows":"changed_row_only_full_set_before_and_after");fputs(",\"after_all_member_rows\":",f);if(after)formalEmitSelectionRows(f,s->afterAll,s->rowCount);else fputs("null",f);fputc('}',f);if(retain)formalEditorSelectionReceipt=std::move(s);
}
static void setFormalEditorEventSelection(FILE*f,const char*arg){
 FormalEditorSelectionRequest req;if(!parseFormalEditorSelectionRequest(arg,true,req)){controlError(f,"invalid_formal_selection_set_wire");return;}if(formalEditorSelectionReceipt){controlError(f,"pending_formal_selection_requires_restore_or_release");return;}std::unique_ptr<FormalEditorSelectionSession>s(new(std::nothrow)FormalEditorSelectionSession);if(!s){controlError(f,"selection_allocation_failed");return;}if(!s->initialize(req,true)){controlError(f,s->error);return;}
 if(!planFormalSelection(s->scopeRows,s->scopeCount,req.ids,req.count,req.mode,req.scope,true,s->plan,req.domain)){controlError(f,s->plan.error);return;}// Native context enumeration is visibility diagnostics only; official store accepts fresh typed member events.
 executePreparedFormalEditorEventSelection(f,std::move(s),req);
}
static void releaseFormalEditorEventSelection(FILE*f){bool had=formalEditorSelectionReceipt!=nullptr;clearFormalEditorSelectionReceipt();fprintf(f,"\"ok\":true,\"released\":%s,\"native_mutation_calls\":0,\"undo_called\":false,\"redo_called\":false,\"save_called\":false}",had?"true":"false");}

static void restoreFormalEditorEventSelection(FILE*f){
 auto*s=formalEditorSelectionReceipt.get();if(!s){controlError(f,"no_owned_formal_selection_receipt");return;}if(!s->afterComplete){controlError(f,"formal_selection_restore_requires_complete_captured_after_release_available");return;}if(!s->rebaseRestorePayload()){controlError(f,s->error);return;}
 fputs("\"restore_payload_baseline\":\"fresh_before_restore\",\"musical_payload_rollback\":false,",f);
 GrowVec<FormalSelectionEvent> current;if(!s->readAllSelection(current)||!formalKnownSelectionEqual(current,s->afterAll,s->rowCount)){controlError(f,"formal_selection_after_state_changed_restore_refused");return;}
 FormalSelectionPlan inverse;if(!planFormalSelectionRestore(s->all,current,s->rowCount,inverse)){controlError(f,inverse.error);return;}// Restore captured fresh member identities independently of the filtered view projection.
 FORMAL_SELECTION_RUNTIME runtime;if(!runtime.initialize(s->binding.image,s->request.view,current,s->rowCount,inverse,s->members.data(),s->memberCount,s,FormalEditorSelectionSession::guard)){controlError(f,s->error?s->error:"formal_restore_runtime_preflight_failed");return;}
 FormalSelectionEffect effect;bool okay=false;if(!inverse.count&&s->notificationOutstanding){effect.beforeNotified=runtime.begin();effect.afterNotified=effect.beforeNotified&&runtime.end();okay=effect.beforeNotified&&effect.afterNotified&&runtime.validate();if(!okay)effect.error="restore_original_flags_still_requires_native_notification";}else okay=executeFormalSelection(current,s->rowCount,inverse,runtime,effect);if(effect.beforeNotified)s->notificationOutstanding=!effect.afterNotified;s->afterComplete=false;bool after=s->captureAfter();bool restored=okay&&after&&formalKnownSelectionEqual(s->all,s->afterAll,s->rowCount);fprintf(f,"\"ok\":%s,\"original_known_selection_restored\":%s,\"original_member_selection_complete\":%s,\"partial_effect\":%s,\"native_mutation_calls\":%u,\"before_notified\":%s,\"after_notified\":%s,\"restore_available\":%s,\"save_called\":false,\"undo_called\":false,\"redo_called\":false,\"error\":",restored?"true":"false",restored?"true":"false",s->allKnown?"true":"false",!restored&&effect.beforeNotified?"true":"false",effect.mutationCalls,effect.beforeNotified?"true":"false",effect.afterNotified?"true":"false",!restored&&after?"true":"false");jsonString(f,restored?nullptr:!after?s->error:effect.error?effect.error:"original_known_selection_not_restored");fprintf(f,",\"full_original_selection_restored\":%s",restored&&s->allKnown?"true":"false");fprintf(f,",\"full_member_payload_proof\":%s,\"unknown_payload_unassessed\":%s",s->fullPayload?"true":"false",s->fullPayload?"false":"true");fputs(",\"after_all_member_rows\":",f);if(after)formalEmitSelectionRows(f,s->afterAll,s->rowCount);else fputs("null",f);fputc('}',f);if(restored)clearFormalEditorSelectionReceipt();
}
