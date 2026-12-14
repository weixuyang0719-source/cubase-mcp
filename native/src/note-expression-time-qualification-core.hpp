#pragma once
#include "native-time-endpoint-frame.hpp"
namespace note_expression_time {
struct Result {
 bool available=false;double stored=0,formal=0,requested=0,origin=0,currentSeconds=0,acceptedSeconds=0,targetAbsolute=0,targetLocal=0;
 bool formalMatchesCanonical=false;const char*error="not_qualified";
};
// Ops owns qualified original tempo conversion bindings and a fresh retained nested context.
// No setters, event factory, aggregate, Submit, Undo or guessed seconds offsets.
template<class Ops>Result qualify(double stored,double formal,double requested,Ops&o){
 Result r;r.stored=stored;r.formal=formal;r.requested=requested;
 auto fail=[&](const char*e){r.error=e;return r;};
 if(!std::isfinite(stored)||!std::isfinite(formal)||!std::isfinite(requested))return fail("finite_stored_formal_and_requested_time_required");
 if(!o.prepare(requested,r.origin,r.targetAbsolute,r.acceptedSeconds))return fail(o.error());
 auto current=native_time_endpoint::decode(stored,r.origin,[&](double s){return o.fromSeconds(s);},[&](double n){return o.toSeconds(n);});
 if(!current.available)return fail(current.error);
 r.currentSeconds=current.scalar;r.formalMatchesCanonical=formal==current.scalar;
 r.targetLocal=r.targetAbsolute-r.origin;
 if(!std::isfinite(r.targetLocal)||r.targetLocal+r.origin!=r.targetAbsolute)return fail("requested_native_origin_reconstruction_not_exact");
 auto target=native_time_endpoint::decode(r.targetLocal,r.origin,[&](double s){return o.fromSeconds(s);},[&](double n){return o.toSeconds(n);});
 if(!target.available||target.scalar!=r.acceptedSeconds)return fail("requested_native_endpoint_not_canonical");
 if(!o.stable())return fail("nested_context_or_mapping_changed_during_qualification");
 r.available=true;r.error=nullptr;return r;
}
}
