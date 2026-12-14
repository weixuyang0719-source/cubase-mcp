#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
#include <cmath>
namespace note_native_attributes {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Item{uintptr_t id=0,vt=0;uint32_t key=0;uint16_t type=0;uint64_t raw=0;int kind=0;bool header=false,complete=false;const char*error=nullptr;};
struct Snapshot{uintptr_t owner=0,vt=0,storage=0;int capacity=0,count=-1;bool enumerated=false,valuesComplete=false;std::vector<Item>items;const char*error=nullptr;};
// Original MMidiNote serialization stages fields into attributes, then removes
// those temporary keys. This correlation proves a native consumer, not an NE role.
static const char* noteFieldSource(uint32_t key){switch(key){case 0x506c6572:return "MMidiNote serialization 0x1bb51f4 reads float64 primary+0xd8";case 0x6164636e:return "MMidiNote serialization 0x1bb5224 reads float64 primary+0xe8";case 0x5666664f:return "MMidiNote serialization 0x1bb5234 packs uint16 primary+0xe0,+0xe2,+0xe4";case 0x6f725050:return "MMidiNote serialization 0x1bb5275 reads float64 primary+0xa8";case 0x6f725056:return "MMidiNote serialization 0x1bb529a reads float64 primary+0xb0";default:return nullptr;}}
template<class T>static bool field(Read read,void*ctx,uintptr_t p,size_t off,T&out){return p&&p<=UINTPTR_MAX-off&&read(ctx,p+off,&out,sizeof(out));}
// Mirror the pinned original list count/getAt and FAttribute typed getters.
// No virtual invocation, key conversion/interning, native allocation or mutation.
static Snapshot capture(Read read,void*ctx,uintptr_t owner,uintptr_t image){Snapshot s;s.owner=owner;if(!owner){s.count=0;s.enumerated=s.valuesComplete=true;return s;}
 if(!read||!image||image>UINTPTR_MAX-0x64b0250||!field(read,ctx,owner,0,s.vt)||s.vt!=image+0x6595ce0){s.error="unsupported_native_attribute_list_class";return s;}
 if(!field(read,ctx,owner,0x10,s.capacity)||!field(read,ctx,owner,0x1c,s.count)||!field(read,ctx,owner,0x20,s.storage)||s.count<0||s.count>128||s.capacity<s.count||s.capacity>4096||(s.count&&!s.storage)){s.error="attribute_list_header_or_bound";return s;}
 bool headers=true,values=true;
 for(int i=0;i<s.count;++i){Item x;if(!field(read,ctx,s.storage,(size_t)i*8,x.id)||!x.id||!field(read,ctx,x.id,0,x.vt)){x.error="attribute_item_unreadable";headers=values=false;}
  else if(x.vt!=image+0x5ed2bc0){x.error="unsupported_native_attribute_item_class";headers=values=false;}
  else if(!field(read,ctx,x.id,0x20,x.key)||!field(read,ctx,x.id,0x18,x.type)||!field(read,ctx,x.id,0x10,x.raw)){x.error="attribute_typed_header_unreadable";headers=values=false;}
  else{x.header=true;unsigned type=x.type&0x30f;
   if(type==1){x.kind=1;x.complete=true;}
   else if(type==4){double value=0;memcpy(&value,&x.raw,8);x.kind=2;x.complete=std::isfinite(value);if(!x.complete)x.error="attribute_float_nonfinite";}
   else{x.error="attribute_string_object_or_other_payload_unassessed";}
   values=values&&x.complete;
  }s.items.push_back(x);
 }
 uintptr_t vt=0,storage=0;int count=-1,capacity=-1;
 if(!field(read,ctx,owner,0,vt)||vt!=s.vt||!field(read,ctx,owner,0x10,capacity)||capacity!=s.capacity||!field(read,ctx,owner,0x1c,count)||count!=s.count||!field(read,ctx,owner,0x20,storage)||storage!=s.storage){s.error="attribute_list_changed_during_read";return s;}
 s.enumerated=headers;s.valuesComplete=headers&&values;if(!s.valuesComplete)s.error="one_or_more_native_attribute_values_unassessed";return s;
}
static bool same(const Snapshot&a,const Snapshot&b){if(a.owner!=b.owner||a.vt!=b.vt||a.storage!=b.storage||a.capacity!=b.capacity||a.count!=b.count||a.enumerated!=b.enumerated||a.valuesComplete!=b.valuesComplete||a.items.size()!=b.items.size())return false;for(size_t i=0;i<a.items.size();++i){auto&x=a.items[i];auto&y=b.items[i];if(x.id!=y.id||x.vt!=y.vt||x.key!=y.key||x.type!=y.type||x.raw!=y.raw||x.kind!=y.kind||x.header!=y.header||x.complete!=y.complete)return false;}return true;}
static void emit(FILE*f,const Snapshot&s,uintptr_t image){fprintf(f,"{\"owner_class_rva\":\"%llx\",\"enumeration_complete\":%s,\"values_complete\":%s,\"count\":",(unsigned long long)(s.vt>=image?s.vt-image:0),s.enumerated?"true":"false",s.valuesComplete?"true":"false");if(s.count>=0)fprintf(f,"%d",s.count);else fputs("null",f);fputs(",\"items\":[",f);
 for(size_t i=0;i<s.items.size();++i){auto&x=s.items[i];if(i)fputc(',',f);fprintf(f,"{\"index\":%zu,\"item_id\":\"%llx\",\"class_rva\":\"%llx\",\"complete\":%s,\"key_u32\":",i,(unsigned long long)x.id,(unsigned long long)(x.vt>=image?x.vt-image:0),x.complete?"true":"false");if(x.header)fprintf(f,"%u",x.key);else fputs("null",f);fputs(",\"native_type_flags_u16\":",f);if(x.header)fprintf(f,"%u",(unsigned)x.type);else fputs("null",f);fputs(",\"raw_payload_bits_hex\":",f);if(x.header)fprintf(f,"\"%016llx\"",(unsigned long long)x.raw);else fputs("null",f);fputs(",\"value_kind\":",f);jsonString(f,x.kind==1?"signed_int64":x.kind==2?"float64":"unassessed");fputs(",\"value\":",f);if(x.complete&&x.kind==1)fprintf(f,"%lld",(long long)x.raw);else if(x.complete&&x.kind==2){double v=0;memcpy(&v,&x.raw,8);fprintf(f,"%.17g",v);}else fputs("null",f);fputs(",\"native_note_field_source\":",f);auto source=x.header?noteFieldSource(x.key):nullptr;if(source)jsonString(f,source);else fputs("null",f);fputs(",\"semantic_role\":null,\"error\":",f);if(x.error)jsonString(f,x.error);else fputs("null",f);fputc('}',f);}
 fputs("],\"key_source\":\"original_FAttribute_u32_key_not_assigned_a_VST3_type_ID_or_name\",\"NE_membership_assessed\":false,\"error\":",f);if(s.error)jsonString(f,s.error);else fputs("null",f);fputc('}',f);
}
}
