#include "piano-named-parameters.hpp"
#include "piano-named-pins.hpp"
#include "piano-named-layout-core.hpp"
namespace piano_named_native {
struct Context{
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);unsigned pid=0;uintptr_t root=0;
 FormalEditorSelectionRequest request;FormalEditorOwnedSource source;BridgeUnknown*project=nullptr,*partPrimary=nullptr,*owner=nullptr,*unit=nullptr;MidiCensusFind part;const char*error=nullptr;uintptr_t initialView=0,layoutViewsBefore[8]{},layoutViewsAfter[8]{};unsigned layoutRebindCount=0;
 const char*failedCheck=nullptr;
 void emitAcquisitionError(FILE*f,const char*fallback=nullptr)const{
  if(failedCheck){fputs("\"failed_check\":",f);jsonString(f,failedCheck);fputc(',',f);}
  controlError(f,error?error:fallback);
 }
 ~Context(){if(unit)unit->release();if(owner)owner->release();if(partPrimary)partPrimary->release();releaseMidiCensusFind(part);if(project)project->release();}
 bool roles(){uintptr_t v=0,f=0;return nativeWindowContextRead(source.mtime,&v,8)&&v==b+0x62c53c8&&nativeWindowContextRead(source.mtime+0x10,&v,8)&&v==b+0x62c5650&&nativeWindowContextRead(v+0x20,&f,8)&&f==b+0x3784d90&&nativeWindowContextRead(source.unit,&v,8)&&v==b+0x5f17160&&nativeWindowContextRead(source.unit+0x10,&v,8)&&v==b+0x5f174f0&&nativeWindowContextRead(v+0x20,&f,8)&&f==b+0x1af1ed0;}
 bool fresh(){auto*p=currentProjectOwned();bool same=p&&p==project;if(p)p->release();FormalEditorOwnedSource now;EditorActivePartContext active;return same&&roles()&&formalLocateOwnedSource(b,request.view,(uintptr_t)partPrimary,now)&&sameFormalOwnedGraph(source,now)&&readEditorActivePartContext(b,source.unit,source.mtime,request.view,(uintptr_t)partPrimary,nativeWindowContextRead,active)&&active.requestedIsCurrent;}
 bool acquire(){
  auto verified=[&](bool ok,const char*name){if(!ok)failedCheck=name;return ok;};
  failedCheck=nullptr;
  if(!verified(pid==GetCurrentProcessId(),"expected_pid")||
     !verified(nativeWindowContextBinary(b),"native_window_context")||
     !verified(semantic_binding::profile(b,nativeWindowContextRead),"semantic_binding")||
     !verified(piano_embedded::profile(b,nativeWindowContextRead),"piano_embedded")||
     !verified(piano_named::profile(b,nativeWindowContextRead),"piano_named")){
   error="piano_named_profile_or_PID_mismatch";return false;
  }
  project=currentProjectOwned();if(!project||(uintptr_t)project!=root){error="expected_active_root_mismatch";return false;}
  if(!midiNoteTimeResolve(project,request.part,part)){error="fresh_Part_resolution_failed";return false;}unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);
  if(part.event->query(iid,(void**)&partPrimary)!=OK||!partPrimary||!formalLocateOwnedSource(b,request.view,(uintptr_t)partPrimary,source)){error="fresh_Part_view_owner_binding_failed";return false;}
  native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){error="fresh_window_registry_failed";return false;}unsigned matches=0;
  for(unsigned i=0;i<windows.count;++i){auto&w=windows.rows[i];if(w.window!=source.window||w.ownerVt!=b+0x62c5650)continue;BridgeUnknown*q=nullptr;uintptr_t fn=0;if(!nativeWindowContextRead(w.ownerVt,&fn,8)||fn!=b+0x3790bf8)continue;
   if(((BridgeUnknown*)w.owner)->query(iid,(void**)&q)==OK&&q&&(uintptr_t)q==source.mtime){++matches;if(!owner){owner=q;q=nullptr;}}if(q)q->release();}
  if(matches!=1||!owner||!roles()||((BridgeUnknown*)(source.unit+0x10))->query(iid,(void**)&unit)!=OK||!unit||(uintptr_t)unit!=source.unit||!fresh()){error="exact_retained_MTime_MKey_current_Part_required";return false;}initialView=request.view;return true;
 }
 bool descriptor(unsigned index,semantic_binding::Descriptor&d){
  d={};auto&k=piano_named::keys[index];strcpy_s(d.key,k.native);uintptr_t target=!strcmp(k.owner,"unit")?source.unit:source.mtime;
  using Lookup=uintptr_t(*)(void*,const char*);d.binding=((Lookup)(b+(!strcmp(k.owner,"unit")?0x1af1ed0:0x3784d90)))((void*)(target+0x10),k.native);
  if(!d.binding){d.error="named_parameter_absent_in_bound_owner";return true;}
  if(!nativeWindowContextRead(d.binding,&d.vtable,8)||!nativeWindowContextRead(d.binding+0x24,&d.id,4)){d.error="named_parameter_identity_unreadable";return false;}
  uintptr_t relative=d.vtable-b,fn=0;if(relative==0x6596630)d.type=semantic_binding::Type::Bool;else if(relative==0x5ec8fe8)d.type=semantic_binding::Type::Integer;else if(relative==0x5ec9378)d.type=semantic_binding::Type::String;else if(relative==0x65bf000)d.type=semantic_binding::Type::EnumProvider;
  if(d.type==semantic_binding::Type::Unknown){auto*r=semantic_binding_derived::find(relative);if(r){d.derivedReadOnly=true;d.nativeClass=r->name;if(semantic_binding_derived::verify(b,d.vtable,*r,nativeWindowContextRead))d.type=r->boolean?semantic_binding::Type::Bool:semantic_binding::Type::Integer;}}
  if(d.type==semantic_binding::Type::Bool||d.type==semantic_binding::Type::Integer||d.type==semantic_binding::Type::EnumProvider){uintptr_t getter=d.type==semantic_binding::Type::Bool?0x4559080:0x455bb30;
   if(!nativeWindowContextRead(d.vtable+0xe0,&fn,8)||fn!=b+getter){d.error="named_integer_getter_unverified";return true;}
   using Get=int32_t(*)(void*);d.integer=((Get)(b+getter))((void*)d.binding);d.valueKnown=true;
   if(d.type==semantic_binding::Type::Bool){d.minimum=0;d.maximum=1;d.rangeKnown=true;if(d.integer<0||d.integer>1){d.valueKnown=false;d.error="named_bool_outside_zero_one";}}
   else d.rangeKnown=nativeWindowContextRead(d.binding+0x44,&d.minimum,4)&&nativeWindowContextRead(d.binding+0x48,&d.maximum,4)&&d.minimum<=d.maximum;
  }
  return true;
 }
 bool capture(piano_named::Frame&frame){frame={};if(!fresh()){error="Piano_context_changed";return false;}for(unsigned i=0;i<piano_named::count;++i)if(!descriptor(i,frame.rows[i])){error="named_descriptor_read_failed";return false;}frame.complete=fresh();return frame.complete;}
 piano_named_layout::Identity identity(const FormalEditorOwnedSource&s,uintptr_t activePart){piano_named_layout::Identity out;out.project=(uintptr_t)project;out.window=s.window;out.owner=s.mtime;out.unit=s.unit;out.part=activePart;out.contextIndex=s.graph.contextIndex;out.count=(unsigned)s.graph.contexts.count;out.complete=s.graph.complete;out.contexts.assign(out.count,0);out.classes.assign(out.count,0);for(unsigned i=0;out.complete&&i<out.count;++i){out.contexts[i]=s.graph.contexts.rows[i].object;out.classes[i]=s.graph.contexts.rows[i].vtable;}return out;}
 bool afterSetter(unsigned index,piano_named::Frame&frame){
  if(capture(frame))return true;
  // Only the known, already-submitted lane visibility setter authorizes this one graph rebind.
  if(index!=2||layoutRebindCount==8||!roles())return false;auto*p=currentProjectOwned();bool sameProject=p&&p==project;if(p)p->release();if(!sameProject)return false;
  EditorUnitSelectionViews graph;if(!readEditorUnitSelectionViews(b,source.unit,source.mtime,nativeWindowContextRead,graph))return false;
  uintptr_t view=0;unsigned hits=0;for(int i=0;i<graph.views.count;++i)if(graph.views.rows[i].vtable==b+0x5f192b0){view=graph.views.rows[i].object;++hits;}
  if(hits!=1)return false;FormalEditorOwnedSource next;if(!formalLocateOwnedSource(b,view,(uintptr_t)partPrimary,next))return false;
  EditorActivePartContext active;if(!readEditorActivePartContext(b,next.unit,next.mtime,view,(uintptr_t)partPrimary,nativeWindowContextRead,active)||!active.requestedIsCurrent)return false;
  auto before=identity(source,(uintptr_t)part.event),after=identity(next,active.partId);
  if(!piano_named_layout::canRebind(true,hits,before,after))return false;
  layoutViewsBefore[layoutRebindCount]=request.view;layoutViewsAfter[layoutRebindCount]=view;++layoutRebindCount;source=next;request.view=view;error=nullptr;return capture(frame);
 }
 bool set(const semantic_binding::Descriptor&d,int32_t value){uintptr_t secondary=0,fn=0,primarySet=0;
  if(!fresh()||!nativeWindowContextRead(d.binding+0x10,&secondary,8)||!nativeWindowContextRead(secondary+0x30,&fn,8)||fn!=b+0x45595f0||!nativeWindowContextRead(d.vtable+0xd8,&primarySet,8)||primarySet!=b+(d.type==semantic_binding::Type::Bool?0x4559040:0x455bb40))return false;
  using Set=void(*)(void*,int32_t);((Set)(b+0x45595f0))((void*)(d.binding+0x10),value);return true;
 }
};
static void emitFrame(FILE*f,uintptr_t b,const piano_named::Frame&frame){fputc('[',f);if(frame.complete)for(unsigned i=0;i<piano_named::count;++i){if(i)fputc(',',f);auto&k=piano_named::keys[i];auto&d=frame.rows[i];fputs("{\"parameter\":",f);jsonString(f,k.name);fputs(",\"owner_role\":",f);jsonString(f,k.owner);fputs(",\"units\":",f);jsonString(f,k.units);fputs(",\"scope\":",f);jsonString(f,k.scope);fputs(",\"effect\":",f);jsonString(f,k.effect);fputs(",\"original_manual_id\":",f);jsonString(f,k.manual);char observedClass[128]{};if(d.vtable)semantic_bound_value_native::className(b,d.vtable,observedClass,sizeof(observedClass));fputs(",\"observed_native_class\":",f);if(observedClass[0])jsonString(f,observedClass);else fputs("null",f);fprintf(f,",\"volatile_observation\":%s,\"native_write_candidate\":%s,\"descriptor\":",k.volatileValue?"true":"false",piano_named::writable(i,d,d.integer)?"true":"false");semantic_binding_native::emit(f,b,d);fputc('}',f);}fputc(']',f);}
static bool journal(unsigned long long id,const char*phase,const piano_named::Frame&frame){wchar_t path[1024];swprintf_s(path,L"%lspiano-named-parameter-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");if(!j)return false;fprintf(j,"{\"request\":%llu,\"phase\":\"%s\",\"values\":[",id,phase);for(unsigned i=0;i<piano_named::count;++i)fprintf(j,"%s{\"index\":%u,\"known\":%s,\"value\":%d}",i?",":"",i,frame.rows[i].valueKnown?"true":"false",frame.rows[i].integer);fputs("]}\n",j);bool ok=pluginJournalCommit(j,ferror(j)?-1:0);fclose(j);return ok;}
}
static void pianoNamedParameterOperation(FILE*f,unsigned long long request,const char*arg,bool write){
 using namespace piano_named_native;Context context;unsigned long long root=0;char policy[24]{};char edits[512]{};int n=0;
 int fields=write?sscanf(arg,"expected_pid=%u:expected_active_root=%llx:policy=%23[a-z_]:edits=%511[^:]:%n",&context.pid,&root,policy,edits,&n):sscanf(arg,"expected_pid=%u:expected_active_root=%llx:%n",&context.pid,&root,&n);
 if(fields!=(write?4:2)||!n||!root||!parseFormalEditorSelectionRequest(arg+n,false,context.request)||context.request.scope!=FormalSelectionScope::ExplicitPart||(write&&strcmp(policy,"keep")&&strcmp(policy,"roundtrip_restore"))){controlError(f,"explicit_named_Piano_context_and_value_policy_required");return;}context.root=(uintptr_t)root;
 unsigned indices[8]{};int32_t expected[8]{},targets[8]{};unsigned count=0;if(write){char*next=nullptr;for(char*token=strtok_s(edits,",",&next);token;token=strtok_s(nullptr,",",&next)){char key[64]{};int consumed=0;if(count==8||sscanf(token,"%63[a-z_]=%d/%d%n",key,&expected[count],&targets[count],&consumed)!=3||token[consumed]){controlError(f,"invalid_named_parameter_batch_max8");return;}int i=piano_named::index(key);if(i<0){controlError(f,"unknown_named_Piano_parameter");return;}for(unsigned j=0;j<count;++j)if(indices[j]==(unsigned)i){controlError(f,"duplicate_named_parameter");return;}indices[count++]=(unsigned)i;}if(!count){controlError(f,"empty_named_parameter_batch");return;}}
 // Execute layout-affecting visibility last. Restore all other values before restoring visibility.
 if(write)for(unsigned j=0;j<count;++j)if(indices[j]==2){unsigned ix=indices[j];int32_t ex=expected[j],target=targets[j];for(unsigned k=j+1;k<count;++k){indices[k-1]=indices[k];expected[k-1]=expected[k];targets[k-1]=targets[k];}indices[count-1]=ix;expected[count-1]=ex;targets[count-1]=target;break;}
 if(!context.acquire()){context.emitAcquisitionError(f);return;}piano_named::Frame before,queued,after,final;
 if(!context.capture(before)||!context.capture(queued)||!piano_named::same(before,queued)){controlError(f,context.error?context.error:"named_Piano_baseline_unstable");return;}
 bool ok=true,restored=false;unsigned submitted=0,restoreSubmitted=0;int lastSubmitted=-1,lastRestored=-1;const char*error=nullptr;
 if(write){for(unsigned j=0;j<count;++j)if(!piano_named::writable(indices[j],before.rows[indices[j]],targets[j])||before.rows[indices[j]].integer!=expected[j]){controlError(f,"named_value_expected_current_type_range_or_write_policy_mismatch");return;}
  if(!journal(request,"before",before)||!context.capture(queued)||!piano_named::same(before,queued)){controlError(f,"named_Piano_precommit_journal_or_state_changed");return;}after=before;
  for(unsigned j=0;j<count;++j){unsigned i=indices[j];if(after.rows[i].integer==targets[j])continue;if(!context.set(after.rows[i],targets[j])){ok=false;error="named_set_not_submitted_context_or_setter_changed";break;}++submitted;lastSubmitted=(int)i;
   if(!context.afterSetter(i,queued)||!piano_named::same(after,queued,(int)i)||!queued.rows[i].valueKnown||queued.rows[i].integer!=targets[j]){ok=false;error="named_set_result_unknown_or_unexpected_no_replay";break;}after=queued;}
  if(ok&&!strcmp(policy,"roundtrip_restore")){if(!context.capture(queued)||!piano_named::same(after,queued)){ok=false;error="named_expected_after_changed_no_restore";}
   else{unsigned order[8]{},restoreCount=0;for(unsigned j=count;j-->0;)if(indices[j]!=2)order[restoreCount++]=indices[j];for(unsigned j=0;j<count;++j)if(indices[j]==2)order[restoreCount++]=2;
    for(unsigned j=0;j<restoreCount;++j){unsigned i=order[j];if(after.rows[i].integer==before.rows[i].integer)continue;if(!context.set(after.rows[i],before.rows[i].integer)){ok=false;error="named_restore_not_submitted_context_changed";break;}++restoreSubmitted;lastRestored=(int)i;
     if(!context.afterSetter(i,queued)||!piano_named::same(after,queued,(int)i)||queued.rows[i].integer!=before.rows[i].integer){ok=false;error="named_restore_result_unknown_no_replay";break;}after=queued;}restored=ok&&piano_named::same(before,after);}}
  if(!context.capture(final)||!piano_named::same(after,final)){ok=false;if(!error)error="named_final_observation_failed_or_changed";}if(!journal(request,"after",final)){ok=false;if(!error)error="named_after_journal_failed";}
 }else{after=final=queued;}
 bool sameContext=context.fresh();if(!sameContext){ok=false;if(!error)error="named_final_context_changed";}
 fputs("\"last_submitted_parameter\":",f);if(lastSubmitted>=0)jsonString(f,piano_named::keys[lastSubmitted].name);else fputs("null",f);fputs(",\"last_restore_submitted_parameter\":",f);if(lastRestored>=0)jsonString(f,piano_named::keys[lastRestored].name);else fputs("null",f);fputs(",\"accepted_frame_is_last_confirmed_not_unobserved_submissions\":true,\"context_error\":",f);if(context.error)jsonString(f,context.error);else fputs("null",f);fputc(',',f);
 fprintf(f,"\"initial_view_token\":\"%llx\",\"layout_rebind_count\":%u,\"layout_policy\":\"lane_visibility_last_apply_and_last_restore_same_owned_Part_only\",\"layout_view_transitions\":[",(unsigned long long)context.initialView,context.layoutRebindCount);for(unsigned i=0;i<context.layoutRebindCount;++i)fprintf(f,"%s{\"before\":\"%llx\",\"after\":\"%llx\"}",i?",":"",(unsigned long long)context.layoutViewsBefore[i],(unsigned long long)context.layoutViewsAfter[i]);fputs("],",f);
 fprintf(f,"\"expected_pid\":%u,\"expected_active_root\":\"%llx\",\"view_token\":\"%llx\",\"policy\":\"%s\",\"requested_changes\":[",context.pid,(unsigned long long)context.root,(unsigned long long)context.request.view,write?policy:"read_only");for(unsigned j=0;j<count;++j){if(j)fputc(',',f);fputs("{\"parameter\":",f);jsonString(f,piano_named::keys[indices[j]].name);fprintf(f,",\"expected_current\":%d,\"value\":%d}",expected[j],targets[j]);}fputs("],",f);
 fprintf(f,"\"ok\":%s,\"read_only_project\":%s,\"native_named_lookup_called\":true,\"native_lookup_may_initialize_parameter_caches_and_observers\":true,\"same_current_Part_owner_unit_view_verified\":%s,\"scope_complete_all_toolbar_or_inspector\":false,\"set_submissions\":%u,\"restore_submissions\":%u,\"exact_assessed_parameter_frame_restored\":%s,\"effect_scope\":\"named_native_parameter_state_only\",\"music_effect_verified\":false,\"native_undo_verified\":false,\"persistence_verified\":false,\"automatic_retry\":false,\"cross_request_receipt_created\":false,\"before\":",ok?"true":"false",write?"false":"true",sameContext?"true":"false",submitted,restoreSubmitted,restored?"true":"false");emitFrame(f,context.b,before);fputs(",\"accepted\":",f);emitFrame(f,context.b,after);fputs(",\"final\":",f);emitFrame(f,context.b,final);fputs(",\"error\":",f);if(error)jsonString(f,error);else fputs("null",f);fputc('}',f);
}
