#pragma once
#include "formal-selection-plan.hpp"
namespace piano_selection_actions {
enum class Action{All,None,Invert};
inline bool parseAction(const char*s,Action&out){if(!strcmp(s,"all"))out=Action::All;else if(!strcmp(s,"none"))out=Action::None;else if(!strcmp(s,"invert"))out=Action::Invert;else return false;return true;}
inline bool sameExpected(const FormalSelectionEvent*a,const FormalSelectionEvent*b,unsigned count){if(count>formalSelectionCap||(!a&&count)||(!b&&count))return false;for(unsigned i=0;i<count;++i)if(a[i].eventId!=b[i].eventId||a[i].primary!=b[i].primary||a[i].partId!=b[i].partId||a[i].family!=b[i].family||a[i].selectedKnown!=b[i].selectedKnown||(a[i].selectedKnown&&a[i].selected!=b[i].selected))return false;return true;}
struct Summary{unsigned domainRows=0,domainUnique=0,beforeSelected=0,targetUnique=0;bool complete=false;const char*error=nullptr;};
// Derive explicit canonical IDs only; reuse the established native selection planner.
inline bool prepare(const FormalSelectionEvent*rows,unsigned count,Action action,FormalSelectionScope scope,FormalSelectionDomain domain,FormalSelectionPlan&out,Summary&summary){summary={};std::vector<uintptr_t> targets;std::unordered_set<uintptr_t> seen;unsigned n=0;
 if(count>formalSelectionCap||(!rows&&count)){summary.error="complete_selection_scope_exceeds_memory_safety_ceiling_no_truncation";return false;}
 for(unsigned k=0;k<count;++k){auto&r=rows[k];if(!formalSelectionInDomain(r.family,domain))continue;++summary.domainRows;if(!seen.insert(r.eventId).second)continue;++summary.domainUnique;if(r.selectedKnown&&r.selected)++summary.beforeSelected;
  bool wanted=action==Action::All||(action==Action::Invert&&!r.selected);if(wanted){targets.push_back(r.eventId);++n;}
 }
 if(!planFormalSelection(rows,count,targets.empty()?nullptr:targets.data(),n,FormalSelectionMode::Replace,scope,true,out,domain)){summary.error=out.error;return false;}summary.targetUnique=n;summary.complete=true;return true;
}
}
