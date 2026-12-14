#pragma once
#include <cstdint>
#include <cmath>
namespace semantic_bound_value {
struct Scalar{bool targetPresent=false,pinned=false,released=false,floatTypeKnown=false,floatType=false,known=false;uintptr_t target=0,vtable=0;float value=0;const char*error=nullptr;};
template<class Ops>Scalar proxy(Ops&o){Scalar r;auto fail=[&](const char*e){r.error=e;return r;};if(!o.valid())return fail("proxy_role_or_descriptor_unverified");r.target=o.target();if(!r.target)return fail("proxy_target_absent");r.targetPresent=true;
 if(!o.pin(r.target))return fail("proxy_target_reference_pin_failed");r.pinned=true;auto done=[&](const char*e){o.release(r.target);r.released=true;return fail(e);};
 if(!o.stable(r.target,r.vtable))return done("proxy_target_changed_before_query");if(!o.isFloat(r.target,r.floatType))return done("formal_FloatValue_type_predicate_unreadable");r.floatTypeKnown=true;
 if(!r.floatType)return done("proxy_target_not_formal_FloatValue");if(!o.getFloat(r.target,r.value))return done("formal_FloatValue_getter_unreadable");if(!std::isfinite(r.value))return done("proxy_native_float_not_finite");uintptr_t after=0;if(!o.stable(r.target,after)||after!=r.vtable)return done("proxy_target_changed_after_query");
 o.release(r.target);r.released=true;r.known=true;return r;
}
struct Selection{bool known=false;int32_t index=0;const char*error=nullptr;};
template<class Ops>Selection preset(Ops&o){Selection r;if(!o.valid()){r.error="preset_role_or_descriptor_unverified";return r;}int32_t after=0;if(!o.read(r.index)||!o.valid()||!o.read(after)||after!=r.index){r.error="formal_preset_index_changed_or_unreadable";return r;}r.known=true;return r;}
}
