#pragma once
#include "semantic-binding-model.hpp"
#include "piano-embedded-pins.hpp"
namespace piano_embedded {
struct Support{uintptr_t owner=0,unit=0,support=0,observer=0,controllers[2]{};bool complete=false;const char*error=nullptr;};
template<class Read>bool profile(uintptr_t image,Read read){unsigned char bytes[64];for(auto&p:pins)if(!read(image+p.rva,bytes,p.size)|| compat_pins::compare(bytes,p.bytes,p.size))return false;return true;}
template<class Read>bool bind(uintptr_t b,uintptr_t owner,uintptr_t unit,Read read,Support&out){out={};out.owner=owner;out.unit=unit;auto fail=[&](const char*s){out.error=s;return false;};if(!profile(b,read))return fail("embedded_UParameterSupport_binary_mismatch");if(!owner||owner>UINTPTR_MAX-0x280||!unit||unit>UINTPTR_MAX-0x30)return fail("embedded_owner_unit_invalid");uintptr_t v=0;
 if(!read(owner,&v,8)||v!=b+0x62c53c8||!read(owner+0x10,&v,8)||v!=b+0x62c5650||!read(unit,&v,8)||v!=b+0x5f17160||!read(unit+0x28,&v,8)||v!=owner)return fail("exact_MTime_current_MKey_owner_backreference_required");
 out.support=owner+0xb0;out.observer=owner+0x38;if(!read(out.support,&v,8)||v!=b+0x6049ef8||!read(out.support+0x30,&v,8)||v!=out.observer)return fail("embedded_UParameterSupport_role_or_observer_mismatch");
 out.controllers[0]=out.support+0x40;out.controllers[1]=out.support+0x108;for(auto c:out.controllers)if(!read(c,&v,8)||v!=b+0x65bee80)return fail("embedded_GParamController_role_mismatch");
 uintptr_t after=0;if(!read(owner,&after,8)||after!=b+0x62c53c8||!read(unit+0x28,&after,8)||after!=owner||!read(out.support+0x30,&after,8)||after!=out.observer)return fail("embedded_support_binding_changed");out.complete=true;return true;}
inline bool same(const Support&a,const Support&z){return a.complete&&z.complete&&a.owner==z.owner&&a.unit==z.unit&&a.support==z.support&&a.observer==z.observer&&a.controllers[0]==z.controllers[0]&&a.controllers[1]==z.controllers[1];}
inline bool samePage(const semantic_binding::Page&a,const semantic_binding::Page&z){if(!a.complete||!z.complete||a.controller!=z.controller||a.begin!=z.begin||a.end!=z.end||a.capacity!=z.capacity||a.offset!=z.offset||a.total!=z.total||a.count!=z.count)return false;for(unsigned i=0;i<a.count;++i){auto&x=a.rows[i];auto&y=z.rows[i];if(x.binding!=y.binding||x.vtable!=y.vtable||x.record!=y.record||x.id!=y.id||strcmp(x.key,y.key)||x.type!=y.type||x.valueKnown!=y.valueKnown||(x.valueKnown&&x.integer!=y.integer)||x.rangeKnown!=y.rangeKnown||(x.rangeKnown&&(x.minimum!=y.minimum||x.maximum!=y.maximum)))return false;}return true;}
}
