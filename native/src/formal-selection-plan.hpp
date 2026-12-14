#pragma once
#include <stdint.h>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include "bridge-grow-array.hpp"
// Build 45 (owner rule: the bridge's limits must not exceed Cubase's own): the selection planner held 512 rows in fixed
// arrays, so selecting in an editor scope above 512 events refused. Rows, targets and the plan are heap storage now,
// bounded only by the named memory-safety ceiling (an editor scope cannot hold more events than the project has nodes),
// and the identity / alias / target checks are hashed (they were O(n^2)).
static const unsigned formalSelectionCap=bridge_ceiling::kProjectNodes;
// Up to this many rows the executor keeps the old per-change full interleave check (every known row re-read before
// each change). Above it the per-change check reads the changed row only; the complete set is still read before the
// first change and after the last one, so an interleaved change is still detected -- at the end instead of mid-batch.
static const unsigned formalSelectionPerChangeFullCheckRows=512;
enum class FormalSelectionScope{ExplicitPart,AllEditorMemberParts,CapturedKnownRestoration};
enum class FormalSelectionDomain{Events,Notes,Controllers};
static bool formalSelectionInDomain(int family,FormalSelectionDomain d){return d==FormalSelectionDomain::Events?(family>=2&&family<=6):d==FormalSelectionDomain::Notes?family==2:family>=3&&family<=6;}
static const char* formalSelectionDomainName(FormalSelectionDomain d){return d==FormalSelectionDomain::Notes?"notes":d==FormalSelectionDomain::Controllers?"controllers":"events";}
enum class FormalSelectionMode{Add,Remove,Replace,RestoreCaptured};
struct FormalSelectionEvent{uintptr_t eventId=0,primary=0,partId=0;int family=0;bool selectedKnown=false,selected=false;};
struct FormalSelectionChange{unsigned row=0;bool desired=false;};
// desired/targeted are 0/1 bytes (std::vector<bool> has no element references).
struct FormalSelectionPlan{GrowVec<FormalSelectionChange> changes;unsigned count=0,aliasRows=0;GrowVec<unsigned> canonical;GrowVec<unsigned char> desired,targeted;FormalSelectionMode mode=FormalSelectionMode::Add;FormalSelectionScope scope=FormalSelectionScope::ExplicitPart;GrowVec<FormalSelectionEvent> before;unsigned rowCount=0;FormalSelectionDomain domain=FormalSelectionDomain::Events;bool complete=false;const char*error=nullptr;};
static bool planFormalSelection(const FormalSelectionEvent*rows,unsigned count,const uintptr_t*targets,unsigned targetCount,FormalSelectionMode mode,FormalSelectionScope scope,bool completeMemberUniverse,FormalSelectionPlan&out,FormalSelectionDomain domain=FormalSelectionDomain::Events){
 out={};out.domain=domain;auto fail=[&](const char*s){out.error=s;return false;};
 if(mode!=FormalSelectionMode::Add&&mode!=FormalSelectionMode::Remove&&mode!=FormalSelectionMode::Replace)return fail("invalid_selection_mode");
 if(scope!=FormalSelectionScope::ExplicitPart&&scope!=FormalSelectionScope::AllEditorMemberParts)return fail("invalid_selection_scope");
 if(count>formalSelectionCap||targetCount>formalSelectionCap||(!rows&&count)||(!targets&&targetCount))return fail("invalid_selection_request_capacity");
 if(scope==FormalSelectionScope::AllEditorMemberParts&&!completeMemberUniverse)return fail("complete_fresh_editor_member_universe_required");
 try{
 out.rowCount=count;out.mode=mode;out.scope=scope;out.before.resize(count);out.canonical.resize(count);out.desired.resize(count);out.targeted.resize(count);
 // An alias group (one event shown in several member Parts) shares eventId AND primary; its first row is canonical.
 std::unordered_map<uintptr_t,unsigned> firstByEvent,firstByPrimary;std::unordered_map<unsigned,std::unordered_set<uintptr_t>> groupParts;
 for(unsigned i=0;i<count;++i){out.before[i]=rows[i];if(scope==FormalSelectionScope::ExplicitPart&&i&&rows[i].partId!=rows[0].partId)return fail("explicit_part_scope_contains_other_part");if(!rows[i].eventId||!rows[i].primary||!rows[i].partId)return fail("fresh_event_identity_missing");out.canonical[i]=i;
  unsigned j=count;{auto a=firstByEvent.find(rows[i].eventId);if(a!=firstByEvent.end())j=a->second;else{auto b=firstByPrimary.find(rows[i].primary);if(b!=firstByPrimary.end())j=b->second;}}
  if(j!=count){if(scope!=FormalSelectionScope::AllEditorMemberParts||rows[i].partId==rows[j].partId||rows[i].eventId!=rows[j].eventId||rows[i].primary!=rows[j].primary||rows[i].family!=rows[j].family||rows[i].selectedKnown!=rows[j].selectedKnown||rows[i].selected!=rows[j].selected)return fail("inconsistent_or_duplicate_event_alias");
   auto&parts=groupParts[j];if(parts.empty())parts.insert(rows[j].partId);if(!parts.insert(rows[i].partId).second)return fail("inconsistent_or_duplicate_event_alias");out.canonical[i]=out.canonical[j];}
  else{firstByEvent.emplace(rows[i].eventId,i);firstByPrimary.emplace(rows[i].primary,i);}
  if(out.canonical[i]!=i)++out.aliasRows;out.desired[i]=rows[i].selected;}
 std::vector<unsigned char> groupTargeted(count);std::unordered_set<uintptr_t> seenTargets;seenTargets.reserve(targetCount);
 for(unsigned i=0;i<targetCount;++i){if(!seenTargets.insert(targets[i]).second)return fail("duplicate_target_event_id");auto hit=firstByEvent.find(targets[i]);if(hit==firstByEvent.end())return fail("target_not_in_fresh_scope");const unsigned at=hit->second;if(!rows[at].selectedKnown||(rows[at].family<2||rows[at].family>6))return fail("target_family_selection_unknown");if(!formalSelectionInDomain(rows[at].family,domain))return fail("target_outside_selection_domain");groupTargeted[out.canonical[at]]=1;}
 for(unsigned i=0;i<count;++i){const bool targeted=groupTargeted[out.canonical[i]]!=0;out.targeted[i]=targeted;if(mode==FormalSelectionMode::Replace){if(!rows[i].selectedKnown||(rows[i].family<2||rows[i].family>6))return fail("replace_scope_contains_unknown_selection_family");if(formalSelectionInDomain(rows[i].family,domain))out.desired[i]=targeted;}else if(targeted)out.desired[i]=mode==FormalSelectionMode::Add;if((out.desired[i]!=0)!=rows[i].selected&&out.canonical[i]==i)out.changes[out.count++]={i,out.desired[i]!=0};}
 }catch(const std::bad_alloc&){return fail("selection_plan_allocation_failed_memory_safety");}
 out.complete=true;return true;
}

static bool planFormalSelectionRestore(const FormalSelectionEvent*original,const FormalSelectionEvent*current,unsigned count,FormalSelectionPlan&out){
 out={};if(count>formalSelectionCap||(!original&&count)||(!current&&count)){out.error="invalid_selection_restore_capacity";return false;}
 try{
 out.rowCount=count;out.mode=FormalSelectionMode::RestoreCaptured;out.scope=FormalSelectionScope::CapturedKnownRestoration;out.before.resize(count);out.canonical.resize(count);out.desired.resize(count);out.targeted.resize(count);
 std::unordered_map<uintptr_t,unsigned> firstByPrimary;   // alias groups share primary; checked against the group's first row
 for(unsigned i=0;i<count;++i){auto&a=original[i];auto&b=current[i];if(a.eventId!=b.eventId||a.primary!=b.primary||a.partId!=b.partId||a.family!=b.family||a.selectedKnown!=b.selectedKnown){out.error="selection_restore_identity_or_family_changed";return false;}out.before[i]=b;out.canonical[i]=i;
 auto hit=firstByPrimary.find(a.primary);if(hit!=firstByPrimary.end()){const unsigned j=hit->second;if(a.eventId!=original[j].eventId||a.family!=original[j].family||a.selectedKnown!=original[j].selectedKnown||(a.selectedKnown&&a.selected!=original[j].selected)||(b.selectedKnown&&b.selected!=current[j].selected)){out.error="selection_restore_alias_mismatch";return false;}out.canonical[i]=out.canonical[j];}else firstByPrimary.emplace(a.primary,i);
 out.desired[i]=a.selectedKnown?a.selected:b.selected;out.targeted[i]=a.selectedKnown&&a.selected!=b.selected;if(out.targeted[i]&&out.canonical[i]==i)out.changes[out.count++]={i,a.selected};if(out.canonical[i]!=i)++out.aliasRows;
 }
 }catch(const std::bad_alloc&){out.error="selection_restore_allocation_failed_memory_safety";return false;}
 out.complete=true;return true;
}
