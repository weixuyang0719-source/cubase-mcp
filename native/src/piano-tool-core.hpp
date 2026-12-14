#pragma once
#include <cstdint>
#include <cstring>
namespace piano_tool {
struct Target{const char*name;const char*key;int id;};
static const Target targets[]={{"select","Select Tool",500001},{"range","Range Tool",500002},{"draw","Draw Tool",500003},{"trim","Trim Tool",500005},{"split","Split Tool",500006},{"glue","Glue Tool",500007},{"mute","Mute Tool",500008},{"zoom","Zoom Tool",500009}};
static const char*keys[]={"Select Tool","Range Tool","Draw Tool","Delete Tool","Trim Tool","Split Tool","Glue Tool","Mute Tool","Zoom Tool","TimeWarp Tool","Curve Tool"};
static const char*stateNames[]={"select","range","draw","delete","trim","split","glue","mute","zoom","timewarp","curve"};
inline int stateIndex(const char*s){for(int i=0;i<11;++i)if(s&&!strcmp(s,stateNames[i]))return i;return -1;}
inline const Target*target(const char*s){for(auto&t:targets)if(s&&!strcmp(s,t.name))return &t;return nullptr;}
struct State{std::uint64_t graph[7]{},bindings[11]{},records[11]{};int values[11]{};bool valid=false;};
inline bool identity(const State&a,const State&z){return a.valid&&z.valid&&! compat_pins::compare(a.graph,z.graph,sizeof(a.graph))&&! compat_pins::compare(a.bindings,z.bindings,sizeof(a.bindings))&&! compat_pins::compare(a.records,z.records,sizeof(a.records));}
inline bool same(const State&a,const State&z){return identity(a,z)&&! compat_pins::compare(a.values,z.values,sizeof(a.values));}
inline int active(const State&s){if(!s.valid)return -1;int a=-1;for(int i=0;i<11;++i){if(s.values[i]!=0&&s.values[i]!=1)return -1;if(s.values[i]){if(a!=-1)return -1;a=i;}}return a;}
inline int index(const Target&t){return t.id-500001;}
struct Result{bool ok=false,noOp=false,targetVerified=false,restoreAttempted=false,restored=false,afterKnown=false,finalKnown=false;unsigned dispatchAttempts=0,queuedCalls=0;int armStatus=0,rawCommandState=-1;const char*error=nullptr;State before,after,finalState;};
// Capture must freshly prove exact owned Piano route and stable typed bank.
// Dispatch uses the existing command service, returns 0 settled, 1 refused, 2 pending.
template<class Capture,class Dispatch>Result run(const char*name,const char*expected,bool restore,Capture capture,Dispatch dispatch){
 Result r;auto t=target(name),e=target(expected);int expectedIndex=stateIndex(expected);if(!t||expectedIndex<0||(restore&&!e)){r.error="unsupported_target_or_roundtrip_restore_tool";return r;}
 if(!capture(r.before)){r.error="fresh_exact_Piano_context_or_bank_not_verified";return r;}
 int old=active(r.before);if(old!=expectedIndex){r.error="expected_current_tool_mismatch_or_nonexclusive_bank";return r;}
 if(old==index(*t)){r.noOp=r.ok=r.targetVerified=true;r.after=r.finalState=r.before;r.afterKnown=r.finalKnown=true;r.restored=restore;return r;}
 ++r.dispatchAttempts;int status=dispatch(t->name,r.armStatus,r.rawCommandState,r.queuedCalls);
 if(status){r.error=status==2?"dispatch_still_in_flight_effect_unknown_no_retry":"existing_tool_command_refused";return r;}
 if(!capture(r.after)){r.error="fresh_Piano_context_or_bank_lost_after_dispatch";return r;}r.afterKnown=true;
 if(!identity(r.before,r.after)||active(r.after)!=index(*t)){r.error="target_tool_not_independently_confirmed_no_retry";return r;}
 State expectedAfter=r.before;expectedAfter.values[old]=0;expectedAfter.values[index(*t)]=1;
 if(!same(expectedAfter,r.after)){r.error="unrequested_bank_state_changed_no_retry";return r;}r.targetVerified=true;
 if(!restore){r.ok=true;r.finalState=r.after;r.finalKnown=true;return r;}
 State fresh;if(!capture(fresh)||!same(fresh,r.after)){r.error="context_or_expected_after_changed_before_restore";return r;}
 r.restoreAttempted=true;++r.dispatchAttempts;status=dispatch(e->name,r.armStatus,r.rawCommandState,r.queuedCalls);
 if(status){r.error=status==2?"restore_dispatch_still_in_flight_no_retry":"restore_command_refused_no_retry";return r;}
 if(!capture(r.finalState)){r.error="fresh_Piano_context_or_bank_lost_after_restore";return r;}r.finalKnown=true;r.restored=same(r.before,r.finalState);r.ok=r.restored;
 if(!r.ok)r.error="full_original_bank_not_restored_no_retry";return r;
}
}
