#pragma once
#include "plugin-manager-scan-observer.hpp"
#include "plugin-manager-scan-pins.hpp"
namespace plugin_manager_scan {
struct Gate{Observer observer;bool blocked=false,active=false;};
inline Gate gate;
struct Result {bool submitted=false,returned=false,completion=false,detached=false,triggerRestored=false,noReplay=false;unsigned starts=0,finishes=0,lists=0;int32_t deltas[3]{};const char*error=nullptr;};
// Private adapter: caller must hold a fresh formal QI owner and host UI thread,
// zero pending receipts, stable active project and census ALL manager windows idle.
// The last condition is explicit, not inferred from this owner's empty progress.
// The native operation adapter supplies that complete census contract.
template<class Read,class Resolve,class Set,class Signals>
Result executeWithSignals(uintptr_t b,uintptr_t primary,uintptr_t controller,bool freshFormalOwner,bool uiThread,bool pendingZero,bool contextStable,bool allManagerOwnersIdle,Read read,Resolve resolve,Set set,Signals signals){
 auto&observer=gate.observer;auto&blocked=gate.blocked;auto&active=gate.active;
 Result r;auto fail=[&](const char*e){r.error=e;return r;};
 if(blocked||active)return fail("prior_scan_unknown_or_in_flight_no_replay");
 if(!freshFormalOwner||!uiThread||!pendingZero||!contextStable||!allManagerOwnersIdle)return fail("complete_formal_scan_preflight_required");
 if(controller!=primary+0x90||!actionProfile(b,read))return fail("unsupported_exact_scan_profile");
 View v;if(!view(b,primary,read,v)||v.dispatchDepth||v.progress)return fail("manager_signal_dispatch_or_progress_not_idle");
 uintptr_t registry=0;if(!read(b+0x76f5140,&registry,8)||!registry)return fail("original_scan_registry_not_initialized_do_not_lazy_construct");
 uintptr_t binding=0;int32_t current=-1;if(!resolve(binding,current)||!binding||(current!=0&&current!=1))return fail("named101_exact_bool_unavailable");
 observer=Observer{};active=true;
 auto attach=[&](Observer*o){bool present=false;if(!membership(v,(uintptr_t)o,read,present)||present)return false;signals.add(v.manager,o);View after;return view(b,primary,read,after)&&membership(after,(uintptr_t)o,read,present)&&present;};
 auto detach=[&](Observer*o){signals.remove(v.manager,o);View after;bool present=true;return view(b,primary,read,after)&&membership(after,(uintptr_t)o,read,present)&&!present;};
 auto outcome=run(observer,attach,[&](){if(current==1){if(!set(101,0))return false;uintptr_t armBinding=0;int32_t armValue=-1;if(!resolve(armBinding,armValue)||armBinding!=binding||armValue!=0||observer.starts||observer.finishes)return false;}r.submitted=set(101,1);r.returned=r.submitted;return r.returned;},detach);
 // Attach failure may still have retained storage. Verify absence before allowing
 // another request; observer is static even in uncertain membership outcomes.
 if(!outcome.attached){View after;bool present=true;bool absent=view(b,primary,read,after)&&membership(after,(uintptr_t)&observer,read,present)&&!present;blocked=!absent;r.noReplay=blocked;active=false;return fail("observer_attachment_unverified");}
 r.detached=outcome.detached;r.starts=observer.starts;r.finishes=observer.finishes;r.lists=observer.lists;for(unsigned i=0;i<3;++i)r.deltas[i]=observer.deltas[i];r.completion=outcome.complete;
 if(r.completion){uintptr_t afterBinding=0;int32_t afterValue=-1;if(resolve(afterBinding,afterValue)&&afterBinding==binding&&(afterValue==0||afterValue==1)){
   // Original notification ID101 tests value==true before scanning. Reset false
   // cannot enter the scan branch; it is not Undo of registry/cache changes.
   if(afterValue!=0&&!set(101,0)){blocked=true;r.noReplay=true;active=false;return fail("completed_scan_trigger_idle_reset_refused");}uintptr_t finalBinding=0;int32_t finalValue=-1;r.triggerRestored=resolve(finalBinding,finalValue)&&finalBinding==binding&&finalValue==0;
  }}
 blocked=!r.detached||!r.completion||!r.triggerRestored;r.noReplay=blocked;active=false;
 if(blocked)r.error="scan_outcome_or_trigger_restoration_unverified_no_replay";return r;
}
struct OriginalSignals{uintptr_t base;void add(uintptr_t manager,Observer*o){using F=bool(*)(void*,Observer*);((F)(base+0x2888090))((void*)manager,o);}void remove(uintptr_t manager,Observer*o){using F=bool(*)(void*,Observer*);((F)(base+0x28880a0))((void*)manager,o);}};
template<class Read,class Resolve,class Set>Result execute(uintptr_t b,uintptr_t primary,uintptr_t controller,bool formal,bool ui,bool pending,bool context,bool idle,Read read,Resolve resolve,Set set){return executeWithSignals(b,primary,controller,formal,ui,pending,context,idle,read,resolve,set,OriginalSignals{b});}
}
