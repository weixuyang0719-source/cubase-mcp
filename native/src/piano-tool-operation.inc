#include "piano-tool-core.hpp"
#include "repeat-recipient-scope.hpp"
// After piano-embedded-operation.inc and existing selection_commands.inc.
namespace piano_tool_native {
struct Request{unsigned pid=0;uintptr_t root=0,hwnd=0;char name[16]{},expected[16]{};bool restore=false;FormalEditorSelectionRequest selection;};
static bool parse(const char*s,Request&r){unsigned long long root=0,hwnd=0;char policy[24]{};int n=0;
 if(!s||sscanf(s,"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:target=%15[a-z]:expected_current_tool=%15[a-z]:policy=%23[a-z_]:%n",&r.pid,&root,&hwnd,r.name,r.expected,policy,&n)!=6||!n||!r.pid||!root||!hwnd)return false;
 r.root=(uintptr_t)root;r.hwnd=(uintptr_t)hwnd;if(strcmp(policy,"keep")&&strcmp(policy,"roundtrip_restore"))return false;r.restore=!strcmp(policy,"roundtrip_restore");
 return piano_tool::target(r.name)&&piano_tool::stateIndex(r.expected)>=0&&(!r.restore||piano_tool::target(r.expected))&&parseFormalEditorSelectionRequest(s+n,false,r.selection)&&r.selection.scope==FormalSelectionScope::ExplicitPart;
}
struct Capture{
 Request req;uintptr_t b=0;BridgeUnknown*projectPin=nullptr;FormalEditorOwnedSource original;bool originalKnown=false;const char*error=nullptr;
 explicit Capture(const Request&r):req(r),b((uintptr_t)GetModuleHandleW(nullptr)){}
 ~Capture(){if(projectPin)projectPin->release();}
 bool get(piano_tool::State&out){out={};auto fail=[&](const char*s){error=s;return false;};
  if(req.pid!=GetCurrentProcessId()||!nativeWindowContextBinary(b)||!semantic_binding::profile(b,nativeWindowContextRead)||!piano_embedded::profile(b,nativeWindowContextRead)||!semantic_window_interface::profile(b,nativeWindowContextRead)||!repeat_recipient::profile(b,nativeWindowContextRead))return fail("PID_or_Piano_binary_profile_mismatch");
  BridgeUnknown*project=currentProjectOwned(),*primary=nullptr,*mtime=nullptr;MidiCensusFind part;
  auto clean=[&]{if(mtime)mtime->release();if(primary)primary->release();releaseMidiCensusFind(part);if(project)project->release();};
  auto stop=[&](const char*s){clean();return fail(s);};
  if(!project||(uintptr_t)project!=req.root||(projectPin&&projectPin!=project))return stop("expected_active_project_mismatch");
  if(!projectPin){projectPin=project;projectPin->addRef();}
  if(!midiNoteTimeResolve(project,req.selection.part,part))return stop("fresh_explicit_Part_resolution_failed");unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);
  if(part.event->query(iid,(void**)&primary)!=OK||!primary)return stop("fresh_Part_primary_QI_failed");
  FormalEditorOwnedSource source;if(!formalLocateOwnedSource(b,req.selection.view,(uintptr_t)primary,source))return stop("explicit_view_not_owned_current_unit_member");
  if(originalKnown&&!sameFormalOwnedGraph(original,source))return stop("owned_Piano_graph_changed");
  native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows))return stop("fresh_window_registry_failed");
  auto route=repeat_recipient::inspect(b,nativeWindowContextRead,windows.rows,windows.count);if(!route.ok||route.windows[0]!=source.window)return stop("formal_priority1_not_explicit_Piano_window");
  unsigned hits=0;for(unsigned i=0;i<windows.count;++i){auto&w=windows.rows[i];if(w.window!=source.window||w.ownerVt!=b+0x62c5650)continue;uintptr_t qi=0;if(!nativeWindowContextRead(w.ownerVt,&qi,8)||qi!=b+0x3790bf8)continue;
   BridgeUnknown*q=nullptr;if(((BridgeUnknown*)w.owner)->query(iid,(void**)&q)!=OK||!q)continue;bool matches=(uintptr_t)q==source.mtime;if(!matches){q->release();continue;}
   struct Predicate{uintptr_t vt;const char*name;};Predicate pred{b+0x65ca2b8,nullptr};
   auto type=[&](uintptr_t p){return ((bool(*)(const void*,const void*))(b+0x474ba70))(&pred,(void*)p);};auto owner=[&](uintptr_t p){return ((uintptr_t(*)(const void*))(b+0x475d4e0))((void*)p);};auto handle=[&](uintptr_t p){return ((uintptr_t(*)(const void*))(b+0x4760e00))((void*)p);};auto valid=[&](uintptr_t h){DWORD pid=0;auto thread=GetWindowThreadProcessId((HWND)h,&pid);return IsWindow((HWND)h)&&pid==req.pid&&thread==GetCurrentThreadId();};
   auto hw=semantic_window_interface::inspect(w.window,w.windowVt,true,nativeWindowContextRead,type,owner,handle,valid);
   if(hw.hwndVerified&&hw.owner==w.owner&&hw.hwnd==req.hwnd){++hits;if(!mtime){mtime=q;q=nullptr;}}if(q)q->release();
  }
  if(hits!=1||!mtime)return stop("formal_Piano_HWND_owner_QI_not_unique");
  piano_embedded::Support support;EditorActivePartContext active;
  if(!piano_embedded::bind(b,source.mtime,source.unit,nativeWindowContextRead,support)||!readEditorActivePartContext(b,source.unit,source.mtime,req.selection.view,(uintptr_t)primary,nativeWindowContextRead,active)||!active.requestedIsCurrent)return stop("requested_Part_not_current_or_support_unverified");
  auto page=semantic_binding::inspect(b,support.controllers[0],0,16,nativeWindowContextRead,semantic_binding_native::integer);auto again=semantic_binding::inspect(b,support.controllers[0],0,16,nativeWindowContextRead,semantic_binding_native::integer);
  if(!piano_embedded::samePage(page,again)||page.total!=11||page.count!=11)return stop("full_eleven_tool_bool_bank_not_stable");
  bool seen[11]{};for(unsigned i=0;i<page.count;++i){auto&d=page.rows[i];int j=d.id-500001;if(j<0||j>=11||seen[j]||strcmp(d.key,piano_tool::keys[j])||d.type!=semantic_binding::Type::Bool||!d.valueKnown||!d.rangeKnown||d.minimum!=0||d.maximum!=1)return stop("exact_tool_name_ID_bool_profile_failed");seen[j]=true;out.values[j]=d.integer;out.bindings[j]=d.binding;out.records[j]=d.record;}
  FormalEditorOwnedSource after;EditorActivePartContext activeAfter;piano_embedded::Support supportAfter;auto current=currentProjectOwned();bool projectSame=current==project;if(current)current->release();
  native_window_context::Result windowsAfter;bool routeSame=native_window_context::acquire(b,nativeWindowContextRead,windowsAfter);if(routeSame){auto rr=repeat_recipient::inspect(b,nativeWindowContextRead,windowsAfter.rows,windowsAfter.count);routeSame=rr.ok&&rr.manager==route.manager&&rr.windows[0]==source.window&&rr.windows[1]==route.windows[1];}
  if(!projectSame||!routeSame||!formalLocateOwnedSource(b,req.selection.view,(uintptr_t)primary,after)||!sameFormalOwnedGraph(source,after)||!piano_embedded::bind(b,source.mtime,source.unit,nativeWindowContextRead,supportAfter)||!piano_embedded::same(support,supportAfter)||!readEditorActivePartContext(b,source.unit,source.mtime,req.selection.view,(uintptr_t)primary,nativeWindowContextRead,activeAfter)||active.context!=activeAfter.context||active.partId!=activeAfter.partId||!activeAfter.requestedIsCurrent)return stop("Piano_context_changed_during_bank_capture");
  out.graph[0]=req.root;out.graph[1]=source.window;out.graph[2]=source.mtime;out.graph[3]=source.unit;out.graph[4]=req.selection.view;out.graph[5]=active.partId;out.graph[6]=req.hwnd;out.valid=true;if(!originalKnown){original=source;originalKnown=true;}clean();return true;
 }
};
static void values(FILE*f,const piano_tool::State&s,bool known){if(!known){fputs("null",f);return;}fputc('[',f);for(int i=0;i<11;++i)fprintf(f,"%s%d",i?",":"",s.values[i]);fputc(']',f);}
}
static void setPianoToolContext(FILE*f,unsigned long long requestId,const char*arg){
 piano_tool_native::Request req;if(!piano_tool_native::parse(arg,req)){controlError(f,"explicit_Piano_tool_context_policy_fields_required");return;}
 piano_tool_native::Capture capture(req);auto dispatch=[&](const char*name,int&arm,int&state,unsigned&queued){auto t=piano_tool::target(name);FILE*sink=editRefusalSink();if(!sink||!t){arm=-1;return 1;}arm=editArmChecked(sink,"set_piano_tool","Tool",t->key,requestId,&state);if(arm!=armDispatchOk)return 1;++queued;if(!editAwaitOrReport(sink,"set_piano_tool"))return 2;editPumpFor(editReadGraceMs);return 0;};
 auto r=piano_tool::run(req.name,req.expected,req.restore,[&](piano_tool::State&s){return capture.get(s);},dispatch);
 fprintf(f,"\"ok\":%s,\"effect_verified\":%s,\"target_verified\":%s,\"no_op\":%s,\"read_only\":false,\"target\":",r.ok?"true":"false",r.ok?"true":"false",r.targetVerified?"true":"false",r.noOp?"true":"false");jsonString(f,req.name);
 fprintf(f,",\"policy\":\"%s\",\"dispatch_attempts\":%u,\"queued_command_calls\":%u,\"last_arm_status\":%d,\"last_command_state_raw\":%d,\"restore_attempted\":%s,\"full_bank_restored\":%s,\"context_validation_error\":",req.restore?"roundtrip_restore":"keep",r.dispatchAttempts,r.queuedCalls,r.armStatus,r.rawCommandState,r.restoreAttempted?"true":"false",r.restored?"true":"false");if(capture.error)jsonString(f,capture.error);else fputs("null",f);
 fputs(",\"before_values\":",f);piano_tool_native::values(f,r.before,r.before.valid);fputs(",\"target_values\":",f);piano_tool_native::values(f,r.after,r.afterKnown);fputs(",\"final_values\":",f);piano_tool_native::values(f,r.finalState,r.finalKnown);
 fputs(",\"verification_source\":\"fresh_exact_Piano_full_typed_bank\",\"effect_verification_scope\":\"observed_Piano_tool_state_only\",\"actual_Interpret_recipient_verified\":false,\"routing_atomicity_verified\":false,\"message_pump_route_race_tested\":false,\"other_window_side_effects_assessed\":false,\"registered_tools_not_automatically_available\":true,\"native_bool_setters_called\":false,\"editing_gestures_executed\":false,\"music_unchanged_verified\":false,\"history_unchanged_verified\":false,\"current_zone_focus_verified\":false,\"automatic_retry\":false,\"cross_request_receipt_created\":false,\"error\":",f);if(r.error)jsonString(f,r.error);else fputs("null",f);fputc('}',f);
}
