#include "semantic-time-readonly-core.hpp"
namespace semantic_time_native {
struct Pin{uintptr_t rva;const char*bytes;unsigned count;};
static const Pin pins[]={
 {0x2ce7ef0,::compat_pins::tokens.k1224,78},
 {0x2ce8060,::compat_pins::tokens.k1225,16},
 {0x2ce8070,::compat_pins::tokens.k1226,16},
 {0x2ce8470,::compat_pins::tokens.k1227,8},
 {0x2ce847c,::compat_pins::tokens.k1228,8},
 {0x2ce8488,::compat_pins::tokens.k1229,8},
 {0x343b510,::compat_pins::tokens.k1230,16},
 {0x3435720,::compat_pins::tokens.k1231,17},
 {0x34349b0,::compat_pins::tokens.k1232,32},
};
struct Ops{uintptr_t b;const semantic_binding::Descriptor&d;
 bool profile(){unsigned char bytes[96]{};for(auto&p:pins)if(!nativeWindowContextRead(b+p.rva,bytes,p.count)|| compat_pins::compare(bytes,p.bytes,p.count))return false;uint32_t kind=0;double scale=0;return nativeWindowContextRead(b+0x75eefc8,&kind,4)&&kind==1&&nativeWindowContextRead(b+0x75eefd0,&scale,8)&&scale==1.0;}
 bool identity(uintptr_t binding){uintptr_t live=0,vt=0,method=0;int32_t id=0;return binding==d.binding&&nativeWindowContextRead(d.record,&live,8)&&live==binding&&nativeWindowContextRead(binding,&vt,8)&&vt==b+0x624c230&&nativeWindowContextRead(vt,&method,8)&&method==b+0x2ce7ef0&&nativeWindowContextRead(binding+0x24,&id,4)&&id==d.id;}
 bool acquire(uintptr_t binding,uintptr_t&time){unsigned char iid[16]{};if(!nativeWindowContextRead(b+0x75f9200,iid,16))return false;return ((BridgeUnknown*)binding)->query(iid,(void**)&time)==OK;}
 bool interfaceRole(uintptr_t time){uintptr_t vt=0,f=0;return nativeWindowContextRead(time,&vt,8)&&vt==b+0x624c5d0&&nativeWindowContextRead(vt+0x20,&f,8)&&f==b+0x343b510;}
 double seconds(uintptr_t time){using Get=double(*)(void*);return ((Get)(b+0x343b510))((void*)time);}
 void release(uintptr_t time){((BridgeUnknown*)time)->release();}
};
static void emit(FILE*f,uintptr_t b,const semantic_binding::Descriptor&d){
 if(d.vtable!=b+0x624c230)return;
 Ops ops{b,d};auto r=semantic_time_readonly::query(d.binding,ops);
 fprintf(f,",\"scalar_value_known\":%s,\"scalar_value\":",r.known?"true":"false");if(r.known)fprintf(f,"%.17g",r.seconds);else fputs("null",f);
 fputs(",\"scalar_units\":\"canonical_seconds\",\"scalar_storage_type\":\"float64\",\"time_query_source\":\"formal_TTimeValue_QI_time_interface_getCanonicalTime\",\"time_query_error\":",f);if(r.error)jsonString(f,r.error);else fputs("null",f);
 fprintf(f,",\"time_interface_acquired\":%s,\"time_interface_released\":%s",r.queryPinned?"true":"false",r.released?"true":"false");
}
}
