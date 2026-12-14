#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
namespace repeat_action {
struct Api {
 void* context=nullptr;
 bool (*profile)(void*)=nullptr;
 void* (*allocate)(void*,size_t)=nullptr;
 void* (*construct)(void*,void*,const char*,const char*)=nullptr;
 bool (*role)(void*,void*)=nullptr;
 bool (*setInt)(void*,void*,const char*,int64_t)=nullptr;
 int64_t (*getInt)(void*,void*,const char*)=nullptr;
 uint32_t (*release)(void*,void*)=nullptr;
};
struct Result {
 bool ok=false,profileVerified=false,constructed=false,roleVerified=false;
 bool setCount=false,setShared=false,readback=false,toggleReadback=false,restoredReadback=false,releaseCalled=false;
 int64_t count=0,shared=0,afterToggle=0,afterRestore=0;
 uint32_t releaseResult=0;
 const char* error=nullptr;
};
// Only a detached, private GAction is modified. No receiver, dispatcher, selection or project API exists in Api.
inline Result probe(Api a) {
 Result r;
 if(!a.profile||!a.allocate||!a.construct||!a.role||!a.setInt||!a.getInt||!a.release){r.error="incomplete_detached_api";return r;}
 if(!a.profile(a.context)){r.error="unsupported_repeat_action_profile";return r;}r.profileVerified=true;
 void* storage=a.allocate(a.context,0xc0);if(!storage){r.error="native_allocation_failed";return r;}
 // Binary-proven constructor always returns this. It is not a fallible factory returning a different role.
 void* obj=a.construct(a.context,storage,"Edit","Repeat");r.constructed=obj==storage;
 if(!r.constructed){r.error="native_constructor_return_contract_failed";return r;}
 auto finish=[&](){r.releaseCalled=true;r.releaseResult=a.release(a.context,obj);if(r.releaseResult){r.ok=false;r.error="detached_reference_not_fully_released";}return r;};
 if(!a.role(a.context,obj)){r.error="constructed_action_role_mismatch";return finish();}r.roleVerified=true;
 r.setCount=a.setInt(a.context,obj,"RepeatCount",2);
 r.setShared=a.setInt(a.context,obj,"SharedCopies",1);
 if(!r.setCount||!r.setShared){r.error="detached_integer_set_failed";return finish();}
 r.count=a.getInt(a.context,obj,"RepeatCount");r.shared=a.getInt(a.context,obj,"SharedCopies");
 r.readback=r.count==2&&r.shared==1;
 if(!r.readback){r.error="detached_integer_roundtrip_mismatch";return finish();}
 if(!a.setInt(a.context,obj,"SharedCopies",0)){r.error="detached_toggle_set_failed";return finish();}
 r.afterToggle=a.getInt(a.context,obj,"SharedCopies");r.toggleReadback=r.afterToggle==0&&a.getInt(a.context,obj,"RepeatCount")==2;
 if(!r.toggleReadback){r.error="detached_toggle_roundtrip_mismatch";return finish();}
 if(!a.setInt(a.context,obj,"SharedCopies",1)){r.error="detached_restore_set_failed";return finish();}
 r.afterRestore=a.getInt(a.context,obj,"SharedCopies");r.restoredReadback=r.afterRestore==1&&a.getInt(a.context,obj,"RepeatCount")==2;
 if(!r.restoredReadback){r.error="detached_restore_roundtrip_mismatch";return finish();}
 r.ok=true;return finish();
}
}
