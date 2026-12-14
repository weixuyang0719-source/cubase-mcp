#pragma once
namespace piano_parameter_lifecycle {
struct Result{bool ok=false,setAttempted=false,restoreAttempted=false,restored=false,accepted=false;bool postSetCaptureAttempted=false,postSetCaptureComplete=false,postSetDesiredEvaluated=false,postSetDesiredMatched=false;const char*error=nullptr;};
// Ordinary native parameter lifecycle only. No history/music transaction and no
// retry. The caller's exact State includes backing model, descriptor and text.
template<class State,class Capture,class Same,class Desired,class Set,class Journal>
Result run(const State&before,int target,bool restore,Capture capture,Same same,Desired desired,Set set,Journal journal,State&accepted,State&final,State*postSetObserved=nullptr){
 Result r;State queued{};accepted=final=before;
 if(!capture(queued)||!same(before,queued)){r.error="parameter_before_changed_no_set";return r;}
 if(!journal("before",before)){r.error="parameter_before_journal_failed_no_set";return r;}
 if(!desired(before,target)){
  r.setAttempted=true;if(!set(target)){r.error="parameter_set_result_unknown_no_replay";return r;}
  r.postSetCaptureAttempted=true;r.postSetCaptureComplete=capture(queued);if(postSetObserved)*postSetObserved=queued;if(r.postSetCaptureComplete){r.postSetDesiredEvaluated=true;r.postSetDesiredMatched=desired(queued,target);}if(!r.postSetCaptureComplete||!r.postSetDesiredMatched){r.error="parameter_set_readback_unknown_no_replay";return r;}accepted=final=queued;
 }
 r.accepted=true;
 if(restore){
  if(!capture(queued)||!same(accepted,queued)){r.error="parameter_expected_after_changed_no_restore";return r;}
  if(!same(before,accepted)){
   r.restoreAttempted=true;if(!set(before.value)){r.error="parameter_restore_result_unknown_no_replay";return r;}
   if(!capture(queued)||!same(before,queued)){r.error="parameter_restore_readback_not_original_no_replay";return r;}final=queued;
  }
  r.restored=true;
 }
 if(!capture(queued)||!same(final,queued)){r.error="parameter_final_unstable_no_replay";return r;}final=queued;
 if(!journal("final",final)){r.error="parameter_final_journal_failed";return r;}r.ok=true;return r;
}
}
