#pragma once
#include <cstddef>
#include <cmath>
struct CcCurveCommandApi {
 void*(*allocate)(size_t);
 void*(*makeOwner)(void**,int);
 void(*setDetachedBezier)(void*,const float*);
 void*(*construct)(void*,void*,void*,void*,void**);
 void(*enqueue)(void*,void*);
 void(*releaseOwner)(void*);
};
// All pointers are scoped, independently validated by the native adapter.
// Only a freshly allocated detached owner is changed before queueing.
static bool ccStageCurveCommand(const CcCurveCommandApi& api,void* eventPrimary,void* curveInterface,void* notificationOwner,void* editPrimary,int kind,const float* xyw,const char** error){
 auto fail=[&](const char* e){if(error)*error=e;return false;};
 if(!eventPrimary||!curveInterface||!notificationOwner||!editPrimary)return fail("curve_command_scoped_objects_required");
 if(kind<0||kind>2)return fail("unsupported_native_curve_kind");
 if(kind==1&&(!xyw||!std::isfinite(xyw[0])||!std::isfinite(xyw[1])||!std::isfinite(xyw[2])))return fail("finite_bezier_xyw_required");
 if(!api.allocate||!api.makeOwner||!api.setDetachedBezier||!api.construct||!api.enqueue||!api.releaseOwner)return fail("curve_command_api_incomplete");
 void* owner=nullptr;api.makeOwner(&owner,kind);if(!owner)return fail("native_curve_owner_allocation_failed");
 if(kind==1)api.setDetachedBezier(owner,xyw);
 void* memory=api.allocate(0x48);if(!memory){api.releaseOwner(owner);return fail("native_curve_command_allocation_failed");}
 // Actual native constructor returns memory and AddRefs owner at command+0x40.
 void* command=api.construct(memory,eventPrimary,curveInterface,notificationOwner,&owner);
 api.enqueue(editPrimary,command);api.releaseOwner(owner);
 if(error)*error=nullptr;return true;
}
