#pragma once
#include <vector>
#include <cstdint>
namespace piano_inspector_reference_compensation {
struct Step{uintptr_t event=0;int16_t before=0,wanted=0,accepted=0;bool acceptedKnown=false,skipped=false,setterAttempted=false,setterReturned=false,eventNotifyAttempted=false,eventNotifyReturned=false,changedAttempted=false,changedReturned=false;};
// Preflight ALL targets first. A failed/unknown step never advances or retries.
// These are explicit original-interface metadata compensations, not music Undo.
template<class Ops>bool apply(Ops&o,std::vector<Step>&steps){
 for(size_t i=0;i<steps.size();++i)if(!o.preflight(i))return false;
 for(size_t i=0;i<steps.size();++i){auto&s=steps[i];if(s.before==s.wanted){s.skipped=true;s.accepted=s.before;s.acceptedKnown=true;continue;}
  if(!o.fresh(i))return false;s.setterAttempted=true;o.set(i,s.wanted);s.setterReturned=true;s.acceptedKnown=o.get(i,s.accepted);if(!s.acceptedKnown||s.accepted!=s.wanted)return false;
  s.eventNotifyAttempted=true;o.eventChanged(i);s.eventNotifyReturned=true;s.changedAttempted=true;o.changed(i);s.changedReturned=true;
 }
 return true;
}
}
