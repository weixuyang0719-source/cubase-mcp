#pragma once
#include "formal-selection-plan.hpp"
struct FormalSelectionEffect{unsigned mutationCalls=0,attemptedChanges=0;bool beforeNotified=false,afterNotified=false,effect=false,partial=false,beforeRestored=false,perChangeFullCheck=true;const char*error=nullptr;};
// Build 45: while a large batch (above formalSelectionPerChangeFullCheckRows) runs between the before and after
// notifications, the scope guard checks project identity and the pinned store binding only (no per-change re-snapshot
// of every member Part: that made a large selection O(changes x events) on the UI thread). The full guard runs
// before begin and before end. One flag, UI thread only; FormalSelectionLightGuard always clears it.
static bool formalSelectionLightGuardActive=false;
struct FormalSelectionLightGuard{explicit FormalSelectionLightGuard(bool on){formalSelectionLightGuardActive=on;}void off(){formalSelectionLightGuardActive=false;}~FormalSelectionLightGuard(){formalSelectionLightGuardActive=false;}};
// Ops pins store + all event primary refs before this call. No cross-request receipt.
// validate() freshly checks project, explicit view ownership, Part/member graph,
// exact binding and before musical/native payload. A whole-editor scope additionally
// requires the complete member universe. No first-current/first-nonempty heuristic.
// readSelected uses proven primary 140; change calls store E0/F0 and reports
// transport execution separately from native bool (F0 success returns false).
// end is attempted once after begin even if a change/readback fails. No blind retry.
template<class Ops>static bool executeFormalSelection(const FormalSelectionEvent*rows,unsigned count,const FormalSelectionPlan&plan,Ops&ops,FormalSelectionEffect&out){
 out={};auto fail=[&](const char*s){out.error=s;out.partial=out.attemptedChanges!=0;return false;};
 if(!plan.complete||plan.count>formalSelectionCap||count!=plan.rowCount||count>formalSelectionCap||(!rows&&count))return fail("complete_selection_plan_required");
 for(unsigned i=0;i<count;++i){auto&a=rows[i];auto&b=plan.before[i];if(a.eventId!=b.eventId||a.primary!=b.primary||a.partId!=b.partId||a.family!=b.family||a.selectedKnown!=b.selectedKnown||a.selected!=b.selected)return fail("plan_fresh_snapshot_identity_mismatch");}
 std::unordered_set<unsigned> changedRows;std::vector<unsigned char> expected;std::unordered_multimap<unsigned,unsigned> aliasRowsOf;
 try{changedRows.reserve(plan.count);expected.resize(count);for(unsigned j=0;j<count;++j)if(plan.canonical[j]!=j)aliasRowsOf.emplace(plan.canonical[j],j);}catch(const std::bad_alloc&){return fail("selection_execute_allocation_failed_memory_safety");}
 for(unsigned i=0;i<plan.count;++i){auto c=plan.changes[i];if(c.row>=count||plan.canonical[c.row]!=c.row||c.desired!=(plan.desired[c.row]!=0)||c.desired==rows[c.row].selected)return fail("selection_plan_change_inconsistent");if(!changedRows.insert(c.row).second)return fail("duplicate_selection_plan_change");}
 if(!ops.validate())return fail("fresh_binding_or_payload_precondition_failed");
 for(unsigned i=0;i<count;++i)if(rows[i].selectedKnown){bool value=false;if(!ops.readSelected(i,value)||value!=rows[i].selected)return fail("selection_changed_before_notification");}
 if(!plan.count){if(!ops.validate())return fail("noop_binding_or_payload_changed");out.effect=true;out.beforeRestored=true;return true;}
 if(!ops.begin())return fail("before_notification_not_executed");out.beforeNotified=true;
 bool okay=true;for(unsigned i=0;i<count;++i)expected[i]=rows[i].selected;
 const bool fullPerChange=count<=formalSelectionPerChangeFullCheckRows;out.perChangeFullCheck=fullPerChange;FormalSelectionLightGuard light(!fullPerChange);
 for(unsigned i=0;i<plan.count&&okay;++i){auto c=plan.changes[i];if(c.row>=count||!rows[c.row].selectedKnown){okay=false;out.error="invalid_planned_selection_change";break;}if(!ops.validate()){okay=false;out.error="selection_binding_changed_mid_batch";break;}if(fullPerChange){for(unsigned j=0;j<count&&okay;++j)if(rows[j].selectedKnown){bool observed=false;if(!ops.readSelected(j,observed)||observed!=(expected[j]!=0)){okay=false;out.error="selection_interleaved_during_notification";}}}else{bool observed=false;if(!ops.readSelected(c.row,observed)||observed!=(expected[c.row]!=0)){okay=false;out.error="selection_interleaved_during_notification";}}if(!okay)break;++out.attemptedChanges;bool nativeReturn=false;if(!ops.change(c.row,c.desired,nativeReturn)){okay=false;out.error="selection_native_transport_not_executed";break;}++out.mutationCalls;expected[c.row]=c.desired;{auto range=aliasRowsOf.equal_range(c.row);for(auto a=range.first;a!=range.second;++a)expected[a->second]=c.desired;}bool observed=false;if(!ops.readSelected(c.row,observed)||observed!=c.desired){okay=false;out.error="native_selected_state_did_not_match_target";}}
 // Ops::end checks observer binding while retaining store lifetime. If a callback
 // replaced/destroyed the owner it refuses rather than dereferencing a stale view.
 light.off();out.afterNotified=ops.end();if(!out.afterNotified){okay=false;out.error="after_notification_not_executed_binding_unknown";}
 bool target=true,original=true;
 for(unsigned i=0;i<count;++i)if(rows[i].selectedKnown){bool v=false;if(!ops.readSelected(i,v)){target=false;original=false;}else{target&=v==(plan.desired[i]!=0);original&=v==rows[i].selected;}}
 out.beforeRestored=original;
 bool stable=ops.validate();out.effect=okay&&target&&stable;out.partial=!out.effect&&out.attemptedChanges!=0;
 if(!out.effect&&!out.error)out.error=!stable?"selection_or_payload_postcondition_unstable":"selection_target_set_not_reached";
 return out.effect;
}
