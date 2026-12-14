#include "direct-piano-action-native.hpp"
#include "piano-tool-direct-core11.hpp"
// Include after existing piano-tool-operation.inc and repeat-action-native.inc.
// Same explicit request grammar; separate synchronous exact-recipient operation.
namespace piano_tool_direct11_native {
static bool parse(const char*s,piano_tool_native::Request&r){unsigned long long root=0,hwnd=0;char policy[24]{};int n=0;
 if(!s||sscanf(s,"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:target=%15[a-z]:expected_current_tool=%15[a-z]:policy=%23[a-z_]:%n",&r.pid,&root,&hwnd,r.name,r.expected,policy,&n)!=6||!n||!r.pid||!root||!hwnd)return false;
 r.root=(uintptr_t)root;r.hwnd=(uintptr_t)hwnd;if(strcmp(policy,"keep")&&strcmp(policy,"roundtrip_restore"))return false;r.restore=!strcmp(policy,"roundtrip_restore");
 return piano_tool_direct11::target(r.name)&&piano_tool_direct11::target(r.expected)&&parseFormalEditorSelectionRequest(s+n,false,r.selection)&&r.selection.scope==FormalSelectionScope::ExplicitPart;
}
}
static void setPianoToolDirect(FILE*f,unsigned long long /*requestId*/,const char*arg){
 piano_tool_native::Request req;if(!piano_tool_direct11_native::parse(arg,req)){controlError(f,"explicit_Piano_direct_tool_context_policy_fields_required");return;}
 piano_tool_native::Capture outer(req);unsigned constructed=0,canCalls=0,interpretCalls=0,releaseCalls=0,postNotifyCalls=0,ownerLeases=0;int canRaw=0,interpretRaw=0;unsigned releaseRaw=0;uintptr_t lastRecipient=0,lastOwner=0;const char*directError=nullptr;
 auto send=[&](const char*name,int&arm,int&raw,unsigned&queued){
  // No queued command service call and no editAwait/editPump operation.
  (void)queued;arm=0;piano_tool::State state;if(!outer.get(state)){directError=outer.error?outer.error:"fresh_direct_context_lost_before_action";return 1;}
  int current=piano_tool::active(state);if(current<0){directError="nonexclusive_tool_state_before_direct_action";return 1;}
  auto innerReq=req;strcpy_s(innerReq.expected,piano_tool::stateNames[current]);piano_tool_native::Capture context(innerReq);direct_piano_action::Native native(context);
  auto target=piano_tool_direct11::target(name);auto result=direct_owner_action::run(native,target->key);constructed+=result.constructed;canCalls+=result.canCalled;interpretCalls+=result.interpretCalled;releaseCalls+=result.released;ownerLeases+=result.acquired;postNotifyCalls+=native.originalPostNotifyCalled;canRaw=result.canRaw;interpretRaw=result.interpretRaw;releaseRaw=result.releaseRaw;raw=canRaw;
  if(context.originalKnown){lastOwner=context.original.mtime;lastRecipient=lastOwner+0xb0;}
  if(result.error||!result.interpretCalled||!native.originalPostNotifyCalled){directError=native.error?native.error:context.error?context.error:result.error?result.error:"direct_action_post_notification_unverified";return 1;}
  return 0;
 };
 auto r=piano_tool_direct11::run(req.name,req.expected,req.restore,[&](piano_tool::State&s){return outer.get(s);},send);
 fprintf(f,"\"ok\":%s,\"effect_verified\":%s,\"target_verified\":%s,\"no_op\":%s,\"read_only\":false,\"target\":",r.ok?"true":"false",r.ok?"true":"false",r.targetVerified?"true":"false",r.noOp?"true":"false");jsonString(f,req.name);
 fprintf(f,",\"policy\":\"%s\",\"direct_action_attempts\":%u,\"queued_command_calls\":0,\"explicit_message_pump_calls\":0,\"native_GActions_constructed\":%u,\"retained_owner_leases_acquired\":%u,\"CanInterpret_calls\":%u,\"Interpret_calls\":%u,\"last_CanInterpret_raw\":%d,\"last_Interpret_raw\":%d,\"action_release_calls\":%u,\"last_action_release_raw\":%u,\"original_post_Interpret_notifications\":%u,\"restore_attempted\":%s,\"full_bank_restored\":%s,\"last_retained_MTime_owner_token\":\"%llx\",\"last_exact_support_recipient_token\":\"%llx\",\"direct_callsite_receiver_fixed_verified\":%s,\"context_validation_error\":",req.restore?"roundtrip_restore":"keep",r.dispatchAttempts,constructed,ownerLeases,canCalls,interpretCalls,canRaw,interpretRaw,releaseCalls,releaseRaw,postNotifyCalls,r.restoreAttempted?"true":"false",r.restored?"true":"false",(unsigned long long)lastOwner,(unsigned long long)lastRecipient,interpretCalls&&interpretCalls==postNotifyCalls&&!directError?"true":"false");if(outer.error)jsonString(f,outer.error);else fputs("null",f);
 fputs(",\"before_values\":",f);piano_tool_native::values(f,r.before,r.before.valid);fputs(",\"target_values\":",f);piano_tool_native::values(f,r.after,r.afterKnown);fputs(",\"final_values\":",f);piano_tool_native::values(f,r.finalState,r.finalKnown);
 fputs(",\"dispatch_kind\":\"synchronous_exact_retained_MTime_UParameterSupport\",\"effect_verification_scope\":\"observed_Piano_tool_state_only\",\"formal_priority1_Piano_precondition_retained\":true,\"all_downstream_callbacks_target_fixed_verified\":false,\"downstream_message_pump_absence_verified\":false,\"global_observer_side_effects_assessed\":false,\"native_bool_setters_called\":false,\"editing_gestures_executed\":false,\"music_unchanged_verified\":false,\"history_unchanged_verified\":false,\"automatic_retry\":false,\"cross_request_receipt_created\":false,\"error\":",f);if(directError)jsonString(f,directError);else if(r.error)jsonString(f,r.error);else fputs("null",f);fputc('}',f);
}
