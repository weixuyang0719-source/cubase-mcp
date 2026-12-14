#pragma once
#include <cstdint>
namespace direct_owner_action {
struct Result{bool acquired=false,constructed=false,typed=false,canCalled=false,interpretCalled=false,released=false;int canRaw=0,interpretRaw=0;unsigned releaseRaw=0;const char*error=nullptr;};
// Ops must own an exact recipient lease, not a global router address.
// Message send is synchronous, creates/destroys its own borrowed Action envelope.
template<class Ops>Result run(Ops&ops,const char*command){
 Result r;if(!ops.acquire()){r.error="exact_retained_owner_context_acquisition_failed";return r;}r.acquired=true;
 auto done=[&]{ops.clear();return r;};
 void*storage=ops.allocate();if(!storage){r.error="GAction_allocation_failed";return done();}
 void*action=ops.construct(storage,command);if(action!=storage){r.error="GAction_constructor_return_mismatch_no_unknown_release";return done();}r.constructed=true;
 if(!ops.role(action)){r.error="GAction_role_mismatch_no_unknown_release";return done();}r.typed=true;
 auto release=[&]{r.released=true;r.releaseRaw=ops.release(action);if(r.releaseRaw&&!r.error)r.error="native_action_still_retained_after_synchronous_send";return done();};
 if(!ops.fresh()){r.error="exact_owner_context_changed_before_CanInterpret";return release();}
 r.canCalled=true;r.canRaw=ops.send(action,false);if(r.canRaw<=0){r.error="exact_owner_CanInterpret_not_positive";return release();}
 if(!ops.fresh()){r.error="exact_owner_context_changed_after_CanInterpret";return release();}
 r.interpretCalled=true;r.interpretRaw=ops.send(action,true);if(r.interpretRaw<=0)r.error="exact_owner_Interpret_not_positive_inspect_effect_no_retry";
 return release();
}
}
