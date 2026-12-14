#pragma once
// Exact original derived MTime construction, not its temporary base proxy VT.
// All reads; caller invokes the independently source-pinned getter only if ready.
namespace piano_snap_scale_role {
struct Result{bool ready=false;uintptr_t primaryVT=0,proxyThis=0,proxyVT=0,getter=0;const char*error="MTime_derived_TimeScale_proxy_unread";};
template<class Read>Result inspect(uintptr_t b,uintptr_t primary,Read copy){Result r;if(!primary||primary>UINTPTR_MAX-0x368){r.error="MTime_primary_identity_overflow";return r;}r.proxyThis=primary+0x2c8;
 static constexpr const auto& p0 = ::compat_pins::tokens.k952;unsigned char q0[sizeof(p0)]{};if(!copy(b+0x37816c0,q0,sizeof(q0))|| compat_pins::compare(p0,q0,sizeof(p0))){r.error="original_derived_proxy_constructor_or_getter_profile_changed";return r;}
 static constexpr const auto& p1 = ::compat_pins::tokens.k953;unsigned char q1[sizeof(p1)]{};if(!copy(b+0x3781736,q1,sizeof(q1))|| compat_pins::compare(p1,q1,sizeof(p1))){r.error="original_derived_proxy_constructor_or_getter_profile_changed";return r;}
 static constexpr const auto& p2 = ::compat_pins::tokens.k954;unsigned char q2[sizeof(p2)]{};if(!copy(b+0x37c0b30,q2,sizeof(q2))|| compat_pins::compare(p2,q2,sizeof(p2))){r.error="original_derived_proxy_constructor_or_getter_profile_changed";return r;}
 static constexpr const auto& p3 = ::compat_pins::tokens.k955;unsigned char q3[sizeof(p3)]{};if(!copy(b+0x3790c28,q3,sizeof(q3))|| compat_pins::compare(p3,q3,sizeof(p3))){r.error="original_derived_proxy_constructor_or_getter_profile_changed";return r;}
 if(!copy(primary,&r.primaryVT,8)||r.primaryVT!=b+0x62c53c8){r.error="exact_MTime_derived_primary_required";return r;}
 if(!copy(r.proxyThis,&r.proxyVT,8)||r.proxyVT!=b+0x62c5898){r.error="exact_MTime_derived_TimeScale_proxy_required_not_base_interface";return r;}
 if(!copy(r.proxyVT+0x18,&r.getter,8)||r.getter!=b+0x37c0b30){r.error="original_TimeScale_proxy_getter_role_mismatch";return r;}
 r.ready=true;r.error=nullptr;return r;}
}
