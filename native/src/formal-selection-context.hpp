#pragma once
#include <stdint.h>
#include <map>
#include <utility>
#include "bridge-grow-array.hpp"
static const unsigned formalSelectionContextCap=bridge_ceiling::kProjectNodes;   // build 45: was 512
struct FormalSelectionContextMember{uintptr_t context=0,partPrimary=0,partId=0;};
struct FormalSelectionContextItem{uintptr_t primary=0,partContext=0,partPrimary=0,partId=0;};
struct FormalSelectionContextCapture{GrowVec<FormalSelectionContextItem> rows;std::unordered_multimap<uintptr_t,uintptr_t> seen;unsigned count=0;uintptr_t failedPrimary=0,failedContext=0,failedContextVT=0,failedHeldPart=0;bool complete=false;const char*error=nullptr;};
template<class Read>static bool captureFormalSelectionContextItem(uintptr_t image,uintptr_t primary,uintptr_t context,const FormalSelectionContextMember*members,unsigned memberCount,Read read,FormalSelectionContextCapture&out){
 auto fail=[&](const char*s){if(!out.error)out.error=s;return false;};
 if(out.error)return false;if(!primary||!context||memberCount>bridge_ceiling::kProjectNodes||(!members&&memberCount))return fail("invalid_native_context_callback");
 uintptr_t vt=0,held=0;out.failedPrimary=primary;out.failedContext=context;read(context,&out.failedContextVT,8);read(context+0x28,&out.failedHeldPart,8);if(!read(context,&vt,8)||vt!=image+0x61d4d78||!read(context+0x28,&held,8)||!held)return fail("native_context_callback_part_layout_unknown");
 uintptr_t part=0;unsigned matches=0;for(unsigned i=0;i<memberCount;++i)if(members[i].context==context&&members[i].partPrimary==held){part=members[i].partId;++matches;}
 if(matches!=1||!part)return fail("context_callback_not_in_fresh_exact_member_graph");
 if(out.count==formalSelectionContextCap)return fail("native_selection_context_capacity");
 {auto range=out.seen.equal_range(primary);for(auto s=range.first;s!=range.second;++s)if(s->second==context)return fail("duplicate_native_context_event");}out.seen.emplace(primary,context);
 out.rows[out.count++]={primary,context,held,part};out.failedPrimary=out.failedContext=out.failedContextVT=out.failedHeldPart=0;return true;
}

#include "formal-selection-plan.hpp"
static bool formalSelectionUniverseMatchesContext(const FormalSelectionContextCapture&context,const FormalSelectionEvent*rows,unsigned count,const FormalSelectionPlan&plan,const char**error=nullptr){
 auto fail=[&](const char*s){if(error)*error=s;return false;};if(error)*error=nullptr;
 if(!context.complete||context.error||!plan.complete||count!=plan.rowCount||count>formalSelectionCap)return fail("complete_fresh_native_context_and_plan_required");
 unsigned matches=0;std::map<std::pair<uintptr_t,uintptr_t>,unsigned> exposed;for(unsigned j=0;j<context.count;++j)++exposed[{context.rows[j].primary,context.rows[j].partId}];
 for(unsigned i=0;i<count;++i){auto hit=exposed.find({rows[i].primary,rows[i].partId});unsigned found=hit==exposed.end()?0:hit->second;
 bool required=plan.scope==FormalSelectionScope::AllEditorMemberParts||plan.mode==FormalSelectionMode::Replace||plan.targeted[i];if(required&&found!=1)return fail("target_or_replace_scope_not_exactly_exposed_by_native_view_context");if(found==1)++matches;}
 if(plan.scope==FormalSelectionScope::AllEditorMemberParts&&(matches!=count||context.count!=count))return fail("editor_context_and_fresh_member_universe_not_equal");
 return true;
}
