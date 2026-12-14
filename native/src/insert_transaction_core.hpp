#pragma once
#include <cmath>
#include <cstdint>
#include <vector>
#include "bridge-collection-ceiling.hpp"
#include "bridge-grow-array.hpp"
struct ExistingPartInsertSpec{int kind=0,number=0,value=0,key=-1;double start=0,duration=0;std::vector<unsigned char>sysex;int release=-1;};
struct ExistingPartInsertRequest{uintptr_t partId=0;int path[bridge_ceiling::kNestingDepth]={},pathCount=0,count=0;char expectedObservation[65]={};GrowVec<ExistingPartInsertSpec> events;   /* build 45: was [32] */std::vector<ExistingPartInsertSpec> fileEvents;
 const ExistingPartInsertSpec& event(int index)const{return fileEvents.empty()?events[index]:fileEvents[index];}
};
static const char* validateExistingPartInsertRequest(const ExistingPartInsertRequest&r){
 // build 44 (R25): path bounds follow the resolver's ceilings (were depth 8 / index 511)
 if(r.pathCount<1||r.pathCount>(int)(sizeof(r.path)/sizeof(r.path[0])))return "explicit_part_path_required";
 for(int i=0;i<r.pathCount;++i)if(r.path[i]<0||(size_t)r.path[i]>=bridge_ceiling::kChildrenPerNode)return "part_path_out_of_range";
 if(r.count<1||r.count>bridge_ceiling::kRequestItems)return "insert_count_out_of_range";
 for(int i=0;i<r.count;++i){const auto&s=r.events[i];
  if(s.kind!=1&&s.kind!=2)return "only_note_or_cc_insert_supported";
  if(s.key < -1 || s.key>15)return "insert_channel_out_of_range";
  if(s.number<0||s.number>127||s.value<0||s.value>127)return "insert_midi1_value_out_of_range";
  if(!std::isfinite(s.start)||s.start<0||s.start>1000000)return "insert_start_invalid";
  if(!std::isfinite(s.duration)||(s.kind==1?(s.duration<=0||s.duration>1000000):s.duration!=0))return "note_duration_positive_cc_has_no_length";
 }
 return nullptr;
}
struct ExistingPartInsertResult{bool submitted=false,precommit=false,owned=false,readback=false,effect=false,restored=false,recoveryAttempted=false,take=false,takeUnchanged=false;int queued=0;uint64_t receipt=0;const char*error=nullptr;};
// build 43: a backend that ran during a recording take (History grouped, no own
// entry possible) says so with takeOpen(); the result is then verified by content alone. Backends without it: false.
template<class B> auto epiTakeOpen(B&b,int)->decltype(b.takeOpen()){return b.takeOpen();}
template<class B> bool epiTakeOpen(B&,long){return false;}
template<class B> auto epiTakeUnchanged(B&b,int)->decltype(b.unchangedAfter()){return b.unchangedAfter();}
template<class B> bool epiTakeUnchanged(B&,long){return false;}
// This exact sequencing kernel is used by both host adapter and failure fixtures.
template<class Backend> ExistingPartInsertResult runExistingPartInsertPreparedCore(Backend&b,const ExistingPartInsertRequest&r){
 ExistingPartInsertResult o;
 if((o.error=b.open(r)))return o;
 for(int i=0;i<r.count;++i){if((o.error=b.stage(i,r.event(i)))){o.precommit=b.precommit();return o;}++o.queued;}
 b.releaseDetachedViews();
 o.precommit=b.precommit();if(!o.precommit){o.error="existing_part_precommit_changed";return o;}
 b.submit();o.submitted=true;
 o.owned=b.owned();o.readback=b.readAfter();o.effect=o.readback&&b.effect();
 if(!o.owned&&epiTakeOpen(b,0)){
  // during a take: verified content -> applied, no receipt; unchanged -> Cubase did not apply it (passed through), no receipt
  o.take=true;
  if(o.effect)return o;
  if(o.readback&&epiTakeUnchanged(b,0)){o.takeUnchanged=true;o.error="cubase_did_not_apply_the_insert_while_recording";return o;}
 }
 if(!o.owned){o.receipt=b.rememberUnowned();o.error=o.take?"insert_effect_unverified_while_recording_receipt_kept":"submitted_insert_history_ownership_unverified";return o;}
 if(!o.effect){
  // Still in the same host request. Undo ONLY our verified current-top action.
  o.recoveryAttempted=true;o.restored=b.recoverImmediately();
  if(!o.restored)o.receipt=b.storeReceipt(false,o.readback);
  o.error=o.restored?"insert_effect_failed_owned_undo_restored":"insert_effect_failed_recovery_receipt_preserved";
  return o;
 }
 o.receipt=b.storeReceipt(true,true);return o;
}

template<class Backend> ExistingPartInsertResult runExistingPartInsertCore(Backend&b,const ExistingPartInsertRequest&r){
 ExistingPartInsertResult o;if((o.error=validateExistingPartInsertRequest(r)))return o;return runExistingPartInsertPreparedCore(b,r);
}
