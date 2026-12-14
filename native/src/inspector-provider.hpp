#pragma once
#include <cstdint>
#include <cstring>
// Formal IController roles. This adapter never dereferences model storage to set it.
namespace piano_inspector_provider {
struct Key { const char* name; uint32_t id; };
static constexpr Key lengthKeys[]={{"legatoSliding",3000},{"legatoMode",3001},{"overlap",3002},{"lengthTab",3003},{"processLegato",3004},{"freezeLength",3005}};
static constexpr Key transposeKeys[]={{"amount",1000},{"topNote",1001},{"bottomNote",1002},{"useRange",1003},{"useScaleCorrection",1004},{"keyNote",1005},{"scaleNumber",1006},{"oldRefKeyNote",1007},{"oldScaleNumber",1008},{"transposeTab",1009}};
struct Value {uintptr_t binding=0,vtable=0;uint32_t id=0;int32_t integer=0,minimum=0,maximum=0;bool known=false,rangeKnown=false,boolean=false;};
struct Group {uintptr_t controller=0,primary=0;Value values[10]{};unsigned count=0;bool complete=false;};
template<class Backend> bool capture(Backend& b,uintptr_t controller,const Key*keys,unsigned count,Group&out){
 out={};out.controller=controller;out.primary=controller?controller-0x10:0;
 if(!controller||count>10||!b.controllerRole(controller))return false;
 out.count=count;
 for(unsigned i=0;i<count;++i){auto&v=out.values[i];v.binding=b.lookup(controller,keys[i].name);
  if(!v.binding||!b.value(v.binding,v)||!v.known||v.id!=keys[i].id)return false;
 }
 out.complete=true;return true;
}
inline bool same(const Group&a,const Group&b){
 if(!a.complete||!b.complete||a.controller!=b.controller||a.primary!=b.primary||a.count!=b.count)return false;
 for(unsigned i=0;i<a.count;++i){auto&x=a.values[i];auto&y=b.values[i];if(!x.known||!y.known||x.binding!=y.binding||x.vtable!=y.vtable||x.id!=y.id||x.integer!=y.integer||x.rangeKnown!=y.rangeKnown||x.minimum!=y.minimum||x.maximum!=y.maximum||x.boolean!=y.boolean)return false;}
 return true;
}
}
