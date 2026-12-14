#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include "semantic-derived-readonly.hpp"
namespace semantic_binding {
struct Role{const char*family;uintptr_t primaryVT,ownerVT,qi,offset;};
static const Role roles[]={{"repeat",0x62d4a90,0x62d4b60,0x198ef68,0x28},{"audio_mixdown",0x5fc4c68,0x5fc4d48,0x1fcc69c,0},{"audio_mixdown",0x5fc7410,0x5fc74f0,0x1fcc69c,0},{"quantize",0x5ef6d50,0x5ef6e18,0x198ef68,0x70},{"audio_import_options",0x602c4a8,0x602c570,0x198ef68,0x30},{"plugin_manager",0x60e51b8,0x60e5280,0x198ef68,0x90}};
enum class Type{Unknown,Bool,Integer,String,EnumProvider};
inline const char*typeName(Type t){return t==Type::Bool?"bool":t==Type::Integer?"integer":t==Type::String?"string":t==Type::EnumProvider?"native_enum_provider":"unknown";}
struct Descriptor{uintptr_t binding=0,vtable=0,record=0;int32_t id=0,minimum=0,maximum=0,integer=0;Type type=Type::Unknown;char key[128]{};bool valueKnown=false,rangeKnown=false;const char*nativeClass=nullptr;bool derivedReadOnly=false;const char*error=nullptr;};
struct Page{Descriptor rows[16]{};unsigned count=0,total=0,offset=0;uintptr_t controller=0,begin=0,end=0,capacity=0;bool complete=false;const char*error=nullptr;};
template<class Read>bool name(uintptr_t str,Read read,char*out){unsigned char s[32]{};if(!read(str,s,32))return false;uintptr_t len=0,cap=0,p=0;memcpy(&len,s+16,8);memcpy(&cap,s+24,8);if(len>127||cap<len)return false;if(cap<=15){if(len>15)return false;p=str;}else{memcpy(&p,s,8);if(!p)return false;}if(!read(p,out,len+1)||out[len]!=0||memchr(out,0,len))return false;return true;}
template<class Read,class Get>Page inspect(uintptr_t b,uintptr_t controller,unsigned offset,unsigned limit,Read read,Get get){
 Page p;p.controller=controller;p.offset=offset;auto fail=[&](const char*s){p.error=s;return p;};
 if(!controller||limit<1||limit>16||!read(controller+0x28,&p.begin,8)||!read(controller+0x30,&p.end,8)||!read(controller+0x38,&p.capacity,8))return fail("parameter_record_vector_unreadable");
 if(p.end<p.begin||p.capacity<p.end||(p.end-p.begin)%40||(p.capacity-p.begin)%40||(p.end-p.begin)/40>1024||((p.end!=p.begin)&&!p.begin))return fail("parameter_record_vector_invalid_or_capacity_exceeded");p.total=(unsigned)((p.end-p.begin)/40);
 if(offset>p.total)return fail("parameter_page_offset_out_of_range");
 for(unsigned i=offset;i<p.total&&p.count<limit;++i){auto&r=p.rows[p.count];r.record=p.begin+i*40;
  if(!read(r.record,&r.binding,8)||!r.binding||!name(r.record+8,read,r.key)||!read(r.binding,&r.vtable,8)||!read(r.binding+0x24,&r.id,4))return fail("parameter_descriptor_unreadable");
  uintptr_t vt=r.vtable-b,fn=0;
  if(vt==0x6596630)r.type=Type::Bool;else if(vt==0x5ec8fe8)r.type=Type::Integer;else if(vt==0x5ec9378)r.type=Type::String;else if(vt==0x65bf000)r.type=Type::EnumProvider;
  if(r.type==Type::Unknown){const auto*derived=semantic_binding_derived::find(vt);if(derived){
   r.nativeClass=derived->name;r.derivedReadOnly=true;
   if(!semantic_binding_derived::verify(b,r.vtable,*derived,read))r.error="derived_value_getter_role_unverified";
   else r.type=derived->boolean?Type::Bool:Type::Integer;
  }}
  if(r.type==Type::Bool||r.type==Type::Integer||r.type==Type::EnumProvider){const uintptr_t expected=r.type==Type::Bool?0x4559080:0x455bb30;
   if(!read(r.vtable+0xe0,&fn,8)||fn!=b+expected){r.error="typed_integer_getter_role_mismatch";}else{r.valueKnown=get(controller,r.id,r.binding,r.integer);if(!r.valueKnown)r.error="formal_parameter_get_integer_failed";}
   if(r.type==Type::Bool){r.minimum=0;r.maximum=1;r.rangeKnown=true;if(r.valueKnown&&(r.integer<0||r.integer>1)){r.valueKnown=false;r.error="boolean_native_value_not_zero_one";}}
   else r.rangeKnown=read(r.binding+0x44,&r.minimum,4)&&read(r.binding+0x48,&r.maximum,4)&&r.minimum<=r.maximum;
  }
  ++p.count;
 }
 uintptr_t after[3]{};if(!read(controller+0x28,after,24)||after[0]!=p.begin||after[1]!=p.end||after[2]!=p.capacity)return fail("parameter_vector_changed_during_snapshot");
 for(unsigned i=0;i<p.count;++i){auto&r=p.rows[i];uintptr_t binding=0,vt=0;int32_t id=0;char key[128]{};if(!read(r.record,&binding,8)||binding!=r.binding||!read(binding,&vt,8)||vt!=r.vtable||!read(binding+0x24,&id,4)||id!=r.id||!name(r.record+8,read,key)||strcmp(key,r.key))return fail("parameter_descriptor_changed_during_snapshot");}
 p.complete=true;return p;
}
// Exact name+ID+type uniqueness; record ordinal is never a parameter ID.
template<class Capture>bool resolve(const char*key,Capture capture,Descriptor&out,const char*&error){unsigned offset=0,hits=0;Page first{};
 for(;;){Page p=capture(offset,16);if(!p.complete){error=p.error;return false;}if(!offset)first=p;else if(p.controller!=first.controller||p.begin!=first.begin||p.end!=first.end||p.total!=first.total){error="parameter_source_changed_between_pages";return false;}
  for(unsigned i=0;i<p.count;++i)if(!strcmp(p.rows[i].key,key)){out=p.rows[i];++hits;}
  offset+=p.count;if(offset==p.total)break;if(!p.count){error="parameter_page_did_not_advance";return false;}}
 if(hits!=1){error=hits?"parameter_key_ambiguous":"parameter_key_absent";return false;}error=nullptr;return true;}
struct Roundtrip{bool ok=false,setAttempted=false,changedReadback=false,restoreAttempted=false,restored=false;int32_t before=0,requested=0,after=0;const char*error=nullptr;};
// Reusable native UI-state roundtrip. Live caller authorizes only Repeat count/virtual, never momentary actions.
template<class Resolve,class Set>Roundtrip roundtrip(const char*family,const char*key,int32_t target,Resolve resolveFresh,Set set,bool restore=true){
 Roundtrip r;r.requested=target;Descriptor d;const char*e=nullptr;
 if(strcmp(family,"repeat")||(strcmp(key,"count")&&strcmp(key,"virtual"))){r.error="ordinary_value_semantics_not_proven_for_this_key";return r;}
 if(!resolveFresh(key,d,e)){r.error=e;return r;}r.before=d.integer;
 if(!d.valueKnown||!d.rangeKnown||d.type!=(strcmp(key,"virtual")==0?Type::Bool:Type::Integer)||target<d.minimum||target>d.maximum){r.error="typed_value_or_range_not_verified";return r;}
 const auto identity=[&](const Descriptor&x){return x.binding==d.binding&&x.id==d.id&&x.type==d.type&&!strcmp(x.key,d.key);};
 r.setAttempted=true;set(d.id,target);
 Descriptor a;if(resolveFresh(key,a,e)&&identity(a)&&a.valueKnown){r.after=a.integer;r.changedReadback=a.integer==target;}else{r.error=e?e:"parameter_identity_changed_after_set";return r;}
 if(!restore){if(r.changedReadback)r.ok=true;else r.error="requested_value_not_confirmed";return r;}
 r.restoreAttempted=true;set(d.id,r.before);
 Descriptor z;if(resolveFresh(key,z,e)&&identity(z)&&z.valueKnown&&z.integer==r.before)r.restored=true;
 if(!r.restored){r.error=e?e:"restore_value_not_confirmed";return r;}if(!r.changedReadback){r.error="requested_value_not_confirmed_before_restore";return r;}r.ok=true;return r;
}
}
