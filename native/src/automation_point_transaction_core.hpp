#pragma once
#include "bridge-collection-ceiling.hpp"   // build 52 (d50 item 6): point count up to the request ceiling (was 32)
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <string>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <new>
#include <stdexcept>
struct ApxSpec{int action=0;uintptr_t id=0;double time=0,linearGain=0;}; // 1add 2value 3time 4both 5remove
struct ApxRequest{uint32_t expectedPid=0;uintptr_t expectedProject=0,expectedOwner=0;std::vector<ApxSpec> edits;std::string expectedSecondsKey;};
struct ApxRow{uintptr_t id=0;double time=0;float value=0;uint32_t flags=0;uintptr_t propertyStore=0;int shape=0;uintptr_t shapeVT=0,interpolatorVT=0;float xyw[3]={};};
struct ApxFrame{uintptr_t project=0,owner=0,collection=0,lane=0;int nativeKey=-1;bool complete=false;std::string secondsKey;std::vector<ApxRow>rows;};
static bool apxPayloadEqual(const ApxRow&a,const ApxRow&b){return ! compat_pins::compare(&a.time,&b.time,sizeof(double))&&! compat_pins::compare(&a.value,&b.value,sizeof(float))&&a.flags==b.flags&&a.propertyStore==b.propertyStore&&a.shape==b.shape&&a.shapeVT==b.shapeVT&&a.interpolatorVT==b.interpolatorVT&&! compat_pins::compare(a.xyw,b.xyw,sizeof(a.xyw));}
static bool apxFrameEqual(const ApxFrame&a,const ApxFrame&b){if(!a.complete||!b.complete||a.project!=b.project||a.owner!=b.owner||a.collection!=b.collection||a.lane!=b.lane||a.nativeKey!=b.nativeKey||a.secondsKey!=b.secondsKey||a.rows.size()!=b.rows.size())return false;for(size_t i=0;i<a.rows.size();++i)if(a.rows[i].id!=b.rows[i].id||!apxPayloadEqual(a.rows[i],b.rows[i]))return false;return true;}
static const char*apxValidate(const ApxRequest&r){if(!r.expectedPid)return "automation_expected_pid_required";if(!r.expectedProject||!r.expectedOwner)return "automation_expected_project_and_owner_required";if(r.edits.empty()||r.edits.size()>size_t(bridge_ceiling::kRequestItems))return "automation_edit_count_invalid";std::unordered_set<uintptr_t>seen;seen.reserve(r.edits.size()*2);/* 52.1: hashed duplicate check (was quadratic) */for(size_t i=0;i<r.edits.size();++i){auto&e=r.edits[i];if(e.action<1||e.action>5)return "automation_action_invalid";if((e.action==1)!=(e.id==0))return "automation_add_requires_zero_id_other_actions_exact_nonzero_id";if((e.action==1||e.action==3||e.action==4)&&(!std::isfinite(e.time)||e.time<0||e.time>1000000))return "automation_context_time_invalid";if((e.action==1||e.action==2||e.action==4)&&(!std::isfinite(e.linearGain)||e.linearGain<0))return "automation_linear_gain_invalid";if((e.action==2||e.action==5)&&e.time!=0)return "automation_unused_time_must_be_zero";if((e.action==3||e.action==5)&&e.linearGain!=0)return "automation_unused_gain_must_be_zero";if(e.action!=1&&!seen.insert(e.id).second)return "automation_duplicate_point_id";}return nullptr;}
static int apxRowIndex(const ApxFrame&f,uintptr_t id){for(size_t i=0;i<f.rows.size();++i)if(f.rows[i].id==id)return(int)i;return-1;}
// Build 53 (B7 / Round 19 LOW): hashed id -> FIRST row index (apxRowIndex semantics) of one frame that is not modified
// while the index is in use (a writer's before frame). Rebuilt when the frame object, its storage or its size differ.
struct ApxRowIndexMap{
 const ApxFrame*frame=nullptr;const ApxRow*data=nullptr;size_t n=0;std::unordered_map<uintptr_t,int>m;
 int find(const ApxFrame&f,uintptr_t id){
  if(&f!=frame||f.rows.data()!=data||f.rows.size()!=n){
   m.clear();frame=nullptr;
   try{m.reserve(f.rows.size()*2+1);for(size_t i=0;i<f.rows.size();++i)m.emplace(f.rows[i].id,(int)i);}catch(...){m.clear();return apxRowIndex(f,id);}
   frame=&f;data=f.rows.data();n=f.rows.size();}
  auto it=m.find(id);return it==m.end()?-1:it->second;
 }
};
// Build 53 (B7): O(n + m log) instead of O(n * m). Same result as the former in-order apply (kept below as
// apxBuildExpectedReference for the offline equivalence test): value/time edits apply to the before row with that id;
// remove drops it (a later edit naming a removed id fails, as the erased row could not be found before); adds append in
// request order after the surviving before rows; then the same stable sort by time.
template<class Request>static bool apxBuildExpected(const ApxFrame&before,const Request&r,const std::vector<ApxRow>&canonical,ApxFrame&expected){
 if(!before.complete||canonical.size()!=r.edits.size())return false;
 try{
  expected=before;std::unordered_map<uintptr_t,size_t>at;at.reserve(before.rows.size()*2+1);for(size_t i=0;i<before.rows.size();++i)at.emplace(before.rows[i].id,i);
  std::vector<unsigned char>removed(before.rows.size(),0);std::vector<ApxRow>added;
  for(size_t i=0;i<r.edits.size();++i){auto&e=r.edits[i];
   if(e.action==1){auto row=canonical[i];row.id=0;added.push_back(row);continue;}
   auto it=e.id?at.find(e.id):at.end();if(it==at.end()||removed[it->second])return false;const size_t k=it->second;
   if(e.action==5){removed[k]=1;continue;}
   if(e.action==2||e.action==4)expected.rows[k].value=canonical[i].value;if(e.action==3||e.action==4)expected.rows[k].time=canonical[i].time;}
  size_t w=0;for(size_t k=0;k<expected.rows.size();++k)if(!removed[k]){if(w!=k)expected.rows[w]=expected.rows[k];++w;}
  expected.rows.resize(w);expected.rows.insert(expected.rows.end(),added.begin(),added.end());
  std::stable_sort(expected.rows.begin(),expected.rows.end(),[](const ApxRow&a,const ApxRow&b){return a.time<b.time;});return true;
 }catch(const std::bad_alloc&){expected.complete=false;return false;}catch(const std::length_error&){expected.complete=false;return false;}
}
#ifdef APX_BUILD_EXPECTED_REFERENCE
template<class Request>static bool apxBuildExpectedReference(const ApxFrame&before,const Request&r,const std::vector<ApxRow>&canonical,ApxFrame&expected){
 if(!before.complete||canonical.size()!=r.edits.size())return false;try{expected=before;for(size_t i=0;i<r.edits.size();++i){auto&e=r.edits[i];if(e.action==1){auto row=canonical[i];row.id=0;expected.rows.push_back(row);continue;}int at=apxRowIndex(expected,e.id);if(at<0)return false;if(e.action==5){expected.rows.erase(expected.rows.begin()+at);continue;}if(e.action==2||e.action==4)expected.rows[at].value=canonical[i].value;if(e.action==3||e.action==4)expected.rows[at].time=canonical[i].time;}
 std::stable_sort(expected.rows.begin(),expected.rows.end(),[](const ApxRow&a,const ApxRow&b){return a.time<b.time;});return true;}catch(const std::bad_alloc&){expected.complete=false;return false;}catch(const std::length_error&){expected.complete=false;return false;}
}
#endif
static bool apxExpectedEffect(const ApxFrame&before,const ApxFrame&expected,const ApxFrame&after){
 if(!expected.complete||!after.complete||expected.project!=after.project||expected.owner!=after.owner||expected.collection!=after.collection||expected.lane!=after.lane||expected.nativeKey!=after.nativeKey||expected.secondsKey!=after.secondsKey||expected.rows.size()!=after.rows.size())return false;
 try{std::unordered_set<uintptr_t>beforeIDs,afterIDs;for(auto&r:before.rows)beforeIDs.insert(r.id);
 for(size_t i=0;i<expected.rows.size();++i){auto&e=expected.rows[i];auto&a=after.rows[i];if(!a.id||!apxPayloadEqual(e,a))return false;if(e.id?e.id!=a.id:beforeIDs.count(a.id)!=0)return false;if(!afterIDs.insert(a.id).second)return false;}return true;
 }catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
}
template<class Backend>static auto apxBackendNoop(Backend&b,int)->decltype(b.noop()){return b.noop();}
template<class Backend>static bool apxBackendNoop(Backend&,...){return false;}
// build 43: written during a recording take (History grouped) -> verified by content only
template<class Backend>static auto apxTakeOpen(Backend&b,int)->decltype(b.takeOpen()){return b.takeOpen();}
template<class Backend>static bool apxTakeOpen(Backend&,...){return false;}
template<class Backend>static auto apxTakeUnchanged(Backend&b,int)->decltype(b.unchangedAfter()){return b.unchangedAfter();}
template<class Backend>static bool apxTakeUnchanged(Backend&,...){return false;}
struct ApxResult{bool no_op=false,submitted=false,precommit=false,owned=false,readback=false,effect=false,recoveryAttempted=false,restored=false,take=false,takeUnchanged=false;int queued=0;uint64_t receipt=0;const char*error=nullptr;};
template<class Backend,class Request,class Validate>static ApxResult apxRunWithValidator(Backend&b,const Request&r,Validate validate){ApxResult o;if((o.error=validate(r))||(o.error=b.open(r)))return o;for(size_t i=0;i<r.edits.size();++i){if((o.error=b.stage((int)i,r.edits[i]))){o.precommit=b.precommit();return o;}++o.queued;}if(!(o.precommit=b.precommit())){o.error="automation_precommit_changed";return o;}if(apxBackendNoop(b,0)){o.no_op=true;o.readback=true;o.effect=true;return o;}b.submit();o.submitted=true;o.owned=b.owned();o.readback=b.readAfter();o.effect=o.readback&&b.effect();if(!o.owned&&apxTakeOpen(b,0)){o.take=true;if(o.effect)return o;if(o.readback&&apxTakeUnchanged(b,0)){o.takeUnchanged=true;o.error="cubase_did_not_apply_the_automation_edit_while_recording";return o;}}if(!o.owned){o.receipt=b.rememberUnowned();o.error=o.take?"automation_effect_unverified_while_recording_receipt_kept":"automation_submit_history_ownership_unverified";return o;}if(!o.effect){o.recoveryAttempted=true;o.restored=b.recoverImmediately();if(!o.restored)o.receipt=b.storeReceipt(false,o.readback);o.error=o.restored?"automation_failed_effect_owned_undo_restored":"automation_failed_effect_recovery_preserved";return o;}o.receipt=b.storeReceipt(true,true);return o;}

template<class Backend>static ApxResult apxRun(Backend&b,const ApxRequest&r){return apxRunWithValidator(b,r,apxValidate);}
