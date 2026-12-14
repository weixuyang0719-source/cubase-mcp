#pragma once
#include <cstdint>
#include <cmath>
namespace semantic_time_readonly {
struct Result{bool known=false,queryAttempted=false,queryPinned=false,getterCalled=false,released=false;double seconds=0;const char*error=nullptr;};
// Interface callbacks are formal native QI, getter and release. No pointer is retained after return.
template<class Ops>Result query(uintptr_t binding,Ops&o){Result r;uintptr_t time=0;auto fail=[&](const char*e){r.error=e;return r;};
 if(!o.profile()||!o.identity(binding))return fail("time_value_profile_or_identity_unverified");
 r.queryAttempted=true;bool qi=o.acquire(binding,time);r.queryPinned=time!=0;
 if(!qi||!time){if(time){o.release(time);r.released=true;}return fail("formal_time_interface_QI_failed");}
 if(time!=binding+0x78||!o.interfaceRole(time)){o.release(time);r.released=true;return fail("formal_time_interface_role_mismatch");}
 r.getterCalled=true;double value=o.seconds(time);bool stable=o.identity(binding)&&o.interfaceRole(time);o.release(time);r.released=true;
 if(!stable)return fail("time_binding_or_interface_changed_during_query");if(!std::isfinite(value))return fail("canonical_time_not_finite");r.seconds=value;r.known=true;return r;
}
}
