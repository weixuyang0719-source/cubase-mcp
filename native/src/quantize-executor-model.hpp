#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
namespace quantize_executor_model {
struct State{uintptr_t manager=0,model=0,parent=0,vt=0;unsigned char includeController=0;float strength=0;bool available=false;const char*error=nullptr;};
template<class Read>static State capture(uintptr_t image,uintptr_t retainedPanelPrimary,uintptr_t knownBindingModel,Read read){State s;auto fail=[&](const char*e){s.error=e;return s;};
 if(!read(image+0x76e2ac0,&s.manager,8)||!s.manager||!read(s.manager+0x128,&s.model,8)||!s.model)return fail("execution_model_not_initialized_no_ensure_or_allocation_called");
 if(!read(retainedPanelPrimary+0x38,&s.parent,8)||!s.parent||s.model!=s.parent||s.model!=knownBindingModel)return fail("panel_binding_and_native_execution_models_differ");
 if(!read(s.model,&s.vt,8)||s.vt!=image+0x5f43208)return fail("native_execution_model_not_pinned_MGridQuantize");
 if(!read(s.model+0x34,&s.includeController,1)||s.includeController>1||!read(s.manager+0x4c,&s.strength,4)||!std::isfinite(s.strength))return fail("execution_model_payload_unreadable");
 uintptr_t manager=0,model=0,parent=0;if(!read(image+0x76e2ac0,&manager,8)||manager!=s.manager||!read(manager+0x128,&model,8)||model!=s.model||!read(retainedPanelPrimary+0x38,&parent,8)||parent!=s.parent)return fail("execution_model_join_changed_during_read");
 s.available=true;return s;
}
static bool same(const State&a,const State&b){return a.available==b.available&&a.manager==b.manager&&a.model==b.model&&a.parent==b.parent&&a.vt==b.vt&&a.includeController==b.includeController&&! compat_pins::compare(&a.strength,&b.strength,4);}
static void emit(FILE*f,const State&s){fprintf(f,"{\"available\":%s,\"manager_token\":\"%llx\",\"execution_model_token\":\"%llx\",\"panel_model_token\":\"%llx\",\"pointer_join_verified\":%s,\"include_controller\":",s.available?"true":"false",(unsigned long long)s.manager,(unsigned long long)s.model,(unsigned long long)s.parent,s.available?"true":"false");if(s.available)fputs(s.includeController?"true":"false",f);else fputs("null",f);fputs(",\"include_controller_source\":\"MGridQuantize+0x34; Apply virtual0xc8 original getter1bfc550\",\"strength_source\":\"manager+0x4c float32 used by Apply1b87156; user-facing_scale_unassessed\",\"strength_raw\":",f);if(s.available&&std::isfinite(s.strength))fprintf(f,"%.9g",s.strength);else fputs("null",f);fputs(",\"setter_called\":false,\"ensure_model_called\":false,\"error\":",f);if(s.error)jsonString(f,s.error);else fputs("null",f);fputc('}',f);}
}
