#pragma once
namespace quantize_executor_config {
struct State{quantize_settings::State panel;quantize_executor_snapshot::State execution;};
inline bool same(const State&a,const State&z){return quantize_settings::same(a.panel,z.panel)&&quantize_executor_snapshot::same(a.execution,z.execution);}
inline int display(const State&s){auto r=quantize_group::find(s.panel.frame,30020);return r&&r->known&&(r->value==0||r->value==1)?r->value:-1;}
inline bool aligned(const State&s){return s.execution.available&&display(s)==s.execution.cc();}
inline bool ccExpected(const State&a,const State&z,int target){if(!quantize_executor_snapshot::ccTransition(a.execution,z.execution,target)||!quantize_group::same(a.panel.frame,z.panel.frame,30020)||!quantize_group_extended::matches(a.panel.model,z.panel.model)||!aligned(z)||a.panel.texts.size()!=z.panel.texts.size()||!z.panel.presetKnown)return false;for(size_t i=0;i<a.panel.frame.size();++i)if(a.panel.frame[i].id!=30020&&a.panel.frame[i].id!=30022&&a.panel.frame[i].id!=30032&&!(a.panel.texts[i]==z.panel.texts[i]))return false;return true;}
inline bool displayExpected(const State&a,const State&z,int value){if(display(z)!=value||!quantize_executor_snapshot::same(a.execution,z.execution))return false;auto normalized=z;for(auto&r:normalized.panel.frame)if(r.id==30020)r.value=z.execution.cc();return ccExpected(a,normalized,z.execution.cc());}
struct Result{bool ok=false,restorationAttempted=false,restored=false,displayRestoreAttempted=false,executionRestored=false,displayRestored=false,fallbackAttempted=false;int originalDisplay=-1,originalExecution=-1;unsigned formalValueCalls=0,controllerCallbacks=0;const char*error=nullptr;State before,changed,final;};
template<class Capture,class SetGrid,class SetCC>Result run(uintptr_t image,const State&initial,int grid,int tuplet,int swing,int cc,bool restore,Capture capture,SetGrid setGrid,SetCC setCC){Result r;r.before=r.changed=r.final=initial;r.originalDisplay=display(initial);r.originalExecution=initial.execution.cc();State current,check;if(!capture(current)||!same(initial,current)||!capture(check)||!same(current,check)||display(current)<0){r.error="executor_panel_state_changed_or_CC_display_unknown_zero_setters";return r;}if((r.error=quantize_settings::unsupported(current.panel,image)))return r;if(cc<0||cc>1){r.error="explicit_include_controller_boolean_required";return r;}
 auto group=[&](int g,int q,int p){auto expected=current.execution;auto capturePanel=[&](quantize_settings::State&out){State next;if(!capture(next)){current={};return false;}if(!quantize_executor_snapshot::sameExceptGrid(expected,next.execution)){current=next;return false;}out=next.panel;current=next;return true;};auto original=current.panel;auto result=quantize_settings::run(image,original,g,q,p,false,capturePanel,[&](int id,int v){++r.formalValueCalls;setGrid(id,v);});if(!result.ok){r.error=result.error;return false;}State next;if(!capture(next)){current={};r.error="executor_post_group_capture_unknown_no_replay";return false;}current=next;if(!quantize_settings::same(result.final,next.panel)||!quantize_executor_snapshot::sameExceptGrid(expected,next.execution)){r.error="executor_changed_during_group_configuration_no_blind_recovery";return false;}return true;};
 auto controller=[&](int target){if(current.execution.cc()==target&&display(current)==target)return true;if(!capture(check)||!same(current,check)||display(check)<0){r.error="executor_changed_before_CC_set_no_call";return false;}auto old=current;if(!setCC(old.panel,target,true)){current={};r.error="formal_CC_callback_profile_failed_inspect_state_no_replay";return false;}++r.formalValueCalls;++r.controllerCallbacks;State next;if(!capture(next)){current={};r.error="CC_post_set_capture_unknown_no_replay";return false;}current=next;if(!ccExpected(old,next,target)){r.error="CC_actual_execution_model_or_full_frame_transition_unverified";return false;}return true;};
 // Configure the actual bit first even when the display already equals target.
 if(!controller(cc)||!group(grid,tuplet,swing)){r.changed=r.final=current;return r;}r.changed=r.final=current;if(!restore){r.ok=true;return r;}r.restorationAttempted=true;
 if(!group(quantize_group_extended::combined(initial.panel.model),initial.panel.model.tuplet,quantize_group_extended::exactRestorablePercent(initial.panel.model.swingBits))||!controller(initial.execution.cc())){r.final=current;return r;}
 if(display(current)!=r.originalDisplay){
  if(!capture(check)||!same(current,check)){current={};r.error="state_changed_before_original_display_restore_no_call";r.final=current;return r;}
  auto prior=current;r.displayRestoreAttempted=true;
  if(!setCC(prior.panel,r.originalDisplay,false)){current={};r.error="ordinary_display_restore_profile_failed_no_blind_recovery";r.final=current;return r;}++r.formalValueCalls;
  State next;if(!capture(next)){current={};r.error="ordinary_display_restore_capture_unknown_no_fallback";r.final=current;return r;}current=next;
  if(!displayExpected(prior,next,r.originalDisplay)){
   // Only an exact observed CC transition permits original-execution fallback.
   // Other drift or unknown state stops without another write.
   if(ccExpected(prior,next,r.originalDisplay)&&next.execution.cc()!=initial.execution.cc()){r.fallbackAttempted=true;if(!controller(initial.execution.cc())){r.final=current;return r;}}
   r.final=current;r.executionRestored=quantize_executor_snapshot::same(initial.execution,current.execution);r.displayRestored=display(current)==r.originalDisplay;r.error="original_display_execution_pair_not_recreatable_formally_partial";return r;
  }
 }
 r.final=current;r.executionRestored=quantize_executor_snapshot::same(initial.execution,current.execution);r.displayRestored=display(current)==r.originalDisplay;r.restored=same(initial,current);r.ok=r.restored;if(!r.ok)r.error="original_executor_panel_preset_text_not_exactly_restored";return r;
}
}
