#pragma once
#include <cstdint>
namespace track_remove_action_tag {
struct Api{void*c=nullptr;bool(*profile)(void*)=nullptr;bool(*role)(void*,void*)=nullptr;bool(*contains)(void*,void*)=nullptr;bool(*add)(void*,void*)=nullptr;int64_t(*value)(void*,void*)=nullptr;bool(*remove)(void*,void*)=nullptr;uint32_t(*release)(void*,void*)=nullptr;};
struct Result{bool required=false,absentBefore=false,addAttempted=false,verified=false,cleanupAttempted=false,removed=false,released=false;uint32_t releaseResult=0;const char*error=nullptr;};
struct Lease{
 Api api;Result result;void*action=nullptr;
 Lease()=default;Lease(const Lease&)=delete;Lease&operator=(const Lease&)=delete;
 bool attach(void*p,bool required){if(action||!p){result.error="private_action_lifetime_invalid";return false;}action=p;result.required=required;if(!required)return true;
  if(!api.profile(api.c)||!api.role(api.c,p)){result.error="action_local_NoDialog_source_or_role_profile_required";return false;}
  result.absentBefore=!api.contains(api.c,p);if(!result.absentBefore){result.error="fresh_private_action_has_unexpected_NoDialog_no_dispatch";return false;}
  result.addAttempted=true;bool added=api.add(api.c,p);result.verified=added&&api.contains(api.c,p)&&api.value(api.c,p)==1;if(!result.verified)result.error="NoDialog_integer1_readback_failed_no_Interpret";return result.verified;
 }
 uint32_t close(){if(!action)return result.releaseResult;void*p=action;action=nullptr;bool known=api.role(api.c,p);bool tagProfile=!result.required||api.profile(api.c);
  if(result.required&&result.addAttempted){result.cleanupAttempted=true;if(known&&tagProfile){bool has=api.contains(api.c,p);bool removed=!has||api.remove(api.c,p);result.removed=removed&&!api.contains(api.c,p);}if(!result.removed)result.error="action_local_NoDialog_cleanup_unverified_no_retry";}
  if(known){result.released=true;result.releaseResult=api.release(api.c,p);}else result.error="private_action_role_changed_no_unknown_release";return result.releaseResult;
 }
 bool success()const{return !result.required||(result.absentBefore&&result.verified&&result.removed&&result.released);}
 ~Lease(){if(action)close();}
};
}
