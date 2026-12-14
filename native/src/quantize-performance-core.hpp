#pragma once
#include "quantize-executor-config-core.hpp"
namespace quantize_performance {
using State=quantize_executor_config::State;
inline bool same(const State&a,const State&b){return quantize_executor_config::same(a,b);}
struct Value{int id=0,value=0;};
inline bool domain(int id,int v){return id==30013?(v==0||v==1):id==30012||id==30005?v>=0&&v<=100:id==30010?v>=0&&v<=240:false;}
inline bool qualified(const State&s,uintptr_t b){if(quantize_settings::unsupported(s.panel,b)||!s.execution.available||s.execution.model!=s.panel.model.identity)return false;for(int id:{30013,30012,30010,30005}){auto r=quantize_settings::row(s.panel,id);if(!r||!r->known||!r->range||!domain(id,r->value))return false;}return true;}
inline bool projected(const State&a,const State&z,int id,int v){if(!domain(id,v))return false;State e=a;for(auto&r:e.panel.frame)if(r.id==id)r.value=v;
 if(id==30013)e.execution.branch=(unsigned char)v;
 else if(id==30012){float x=(float)v/100.0f;memcpy(&e.execution.strength,&x,4);}
 else if(id==30010){int16_t x=(int16_t)v;memcpy(e.execution.fields.data()+24,&x,2);}
 else if(id==30005){double x=(double)((float)v/100.0f);memcpy(e.execution.fields.data()+14,&x,8);}
 if(!quantize_group::same(e.panel.frame,z.panel.frame)||!quantize_group_extended::matches(e.panel.model,z.panel.model)||!quantize_executor_snapshot::same(e.execution,z.execution)||e.panel.texts.size()!=z.panel.texts.size()||!z.panel.presetKnown||z.panel.preset< -1)return false;
 for(size_t i=0;i<e.panel.texts.size();++i){int key=e.panel.frame[i].id;if(key==30022||key==30032){if(e.panel.texts[i].known!=z.panel.texts[i].known)return false;}else if(!(e.panel.texts[i]==z.panel.texts[i]))return false;}return true;}
struct Step{int id=0,value=0;bool recovery=false,verified=false;State before,after;};
struct Result{bool ok=false,restorationAttempted=false,restored=false,finalKnown=true;const char*error=nullptr;unsigned setters=0,callbacks=0;State before,changed,final;std::vector<Step>steps;};
template<class Capture,class Set>Result run(uintptr_t b,const State&initial,const std::vector<Value>&values,bool restore,Capture capture,Set set){Result r;r.before=r.changed=r.final=initial;State current,check;if(values.empty()||values.size()>4||!qualified(initial,b)){r.error="four_qualified_performance_parameters_and_AutoApply_false_required";return r;}for(size_t i=0;i<values.size();++i){if(!domain(values[i].id,values[i].value)){r.error="unknown_parameter_or_domain_zero_setters";return r;}auto originalRow=quantize_settings::row(initial.panel,values[i].id);if(!originalRow||!projected(initial,initial,values[i].id,originalRow->value)){r.error="original_parameter_display_and_native_payload_not_exact_setter_reconstructible_read_only";return r;}for(size_t j=0;j<i;++j)if(values[i].id==values[j].id){r.error="duplicate_parameter_zero_setters";return r;}}
 if(!capture(current)||!quantize_performance::same(initial,current)||!capture(check)||!quantize_performance::same(current,check)){r.error="fresh_full_panel_executor_CAS_changed_zero_setters";return r;}
 auto step=[&](int id,int value,bool recovery){auto row=quantize_settings::row(current.panel,id);if(!row)return false;if(row->value==value&&projected(current,current,id,value))return true;if(!capture(check)||!quantize_performance::same(current,check)){r.error="fresh_pre_step_CAS_changed_no_retry";return false;}Step st;st.id=id;st.value=value;st.recovery=recovery;st.before=current;if(!set(current,id,value)){r.error="formal_parameter_role_changed_no_retry";return false;}++r.setters;++r.callbacks;if(!capture(st.after)){r.steps.push_back(st);r.finalKnown=false;r.error="post_set_capture_unknown_no_replay_or_blind_restore";return false;}st.verified=projected(current,st.after,id,value);r.steps.push_back(st);current=st.after;if(!st.verified){r.error="unexpected_full_panel_executor_transition_no_blind_restore";return false;}return true;};
 for(auto v:values)if(!step(v.id,v.value,false)){r.changed=r.final=current;return r;}r.changed=current;
 if(restore){r.restorationAttempted=true;for(auto it=values.rbegin();it!=values.rend();++it)if(!step(it->id,quantize_settings::row(initial.panel,it->id)->value,true)){r.final=current;return r;}}
 if(!capture(check)||!quantize_performance::same(current,check)){r.finalKnown=false;r.error="final_state_changed_or_unreadable_no_retry";r.final=current;return r;}r.final=current;r.restored=quantize_performance::same(initial,current);r.ok=!restore||r.restored;if(!r.ok)r.error="native_preset_text_or_original_dual_role_state_not_exactly_restored";return r;}
}

