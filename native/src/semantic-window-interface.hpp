#pragma once
#include <cstdint>
#include <cstring>
namespace semantic_window_interface {
struct Snapshot {uintptr_t window=0,windowVT=0,owner=0,ownerVT=0,hwnd=0;bool typeKnown=false,isUWindow=false,ownerKnown=false,hwndVerified=false,stable=false;const char*error="not_read";};
// Only callers that freshly enumerated the native manager list may set member=true.
template<class Read,class Type,class Owner,class Handle,class Validate>Snapshot inspect(uintptr_t window,uintptr_t expectedVT,bool member,Read read,Type isWindow,Owner owner,Handle handle,Validate validate){
 Snapshot s;s.window=window;s.windowVT=expectedVT;auto fail=[&](const char*e){s.error=e;return s;};if(!member)return fail("fresh_native_manager_membership_required");uintptr_t vt=0;
 if(!window||!read(window,&vt,8)||vt!=expectedVT)return fail("fresh_window_identity_mismatch");
 s.isUWindow=isWindow(window);s.typeKnown=true;if(!s.isUWindow)return fail("formal_type_is_not_UWindow");
 s.owner=owner(window);s.ownerKnown=true;if(s.owner&&!read(s.owner,&s.ownerVT,8))return fail("formal_owner_vtable_unreadable");s.hwnd=handle(window);
 uintptr_t again=0,ov=0;if(!read(window,&again,8)||again!=expectedVT||owner(window)!=s.owner||(s.owner&&(!read(s.owner,&ov,8)||ov!=s.ownerVT))||handle(window)!=s.hwnd)return fail("formal_window_owner_handle_changed");s.stable=true;
 if(!s.hwnd)return fail("formal_native_handle_null");if(!validate(s.hwnd))return fail("formal_native_handle_PID_thread_validation_failed");s.hwndVerified=true;s.error=nullptr;return s;
}
template<class Read>bool profile(uintptr_t b,Read read){
 {static constexpr const auto& expected = ::compat_pins::tokens.k1233;unsigned char actual[227];if(!read(b+0x474ba70,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1234;unsigned char actual[36];if(!read(b+0x4741d30,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k82;unsigned char actual[5];if(!read(b+0x475d4e0,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1215;unsigned char actual[29];if(!read(b+0x4760e00,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 uintptr_t method=0;return read(b+0x65ca2b8+8,&method,8)&&method==b+0x474ba70;
}
}
