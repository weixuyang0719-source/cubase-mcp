#include "semantic-stringlist-readonly-core.hpp"
namespace semantic_stringlist_native {
struct Role{uintptr_t vt,qi;const char*name;};static const Role roles[]={
 {0x5f1e6d0,0x1b13a60,"Binding::StringListValue"},
 {0x5f43d80,0x1b13a60,"MQuantizeGridValue"},
 {0x5f44b68,0x1b13a60,"MQGridTypeValue"},
 {0x5fc4048,0x1b13a60,"RecentStringListValue"},
 {0x5fc9228,0x1fef710,"CycleMarkerListValue"},
 {0x5fcb780,0x2000c80,"PlayOrderListValue"},
 {0x62c9370,0x1b13a60,"MQuantizeTypeValue2"},
};
static const Role*find(uintptr_t vt){for(const auto&r:roles)if(r.vt==vt)return &r;return nullptr;}
struct Pin{uintptr_t rva;const char*bytes;unsigned n;};static const Pin pins[]={
 {0x1b13a60,::compat_pins::tokens.k1220,78},
 {0x1b13450,::compat_pins::tokens.k1221,15},
 {0x455cfb0,::compat_pins::tokens.k1222,44},
 {0x455cce0,::compat_pins::tokens.k1223,32},
 {0x455a5f0,::compat_pins::tokens.k1209,109},
};
static bool profile(uintptr_t b){unsigned char bytes[112]{};for(auto&p:pins)if(!nativeWindowContextRead(b+p.rva,bytes,p.n)|| compat_pins::compare(bytes,p.bytes,p.n))return false;return true;}
static bool identity(uintptr_t b,const semantic_binding::Descriptor&d){uintptr_t live=0,vt=0,q=0,fmt=0;int32_t id=0;const Role*r=find(d.vtable-b);return r&&d.valueKnown&&d.rangeKnown&&nativeWindowContextRead(d.record,&live,8)&&live==d.binding&&nativeWindowContextRead(d.binding,&vt,8)&&vt==d.vtable&&nativeWindowContextRead(vt,&q,8)&&q==b+r->qi&&nativeWindowContextRead(vt+0x208,&fmt,8)&&fmt==b+0x455cce0&&nativeWindowContextRead(d.binding+0x24,&id,4)&&id==d.id;}
struct Ops{uintptr_t b;const semantic_binding::Descriptor&d;
 bool identity(int32_t&current,int32_t&minimum,int32_t&maximum){if(!semantic_stringlist_native::identity(b,d))return false;return nativeWindowContextRead(d.binding+0x40,&current,4)&&nativeWindowContextRead(d.binding+0x44,&minimum,4)&&nativeWindowContextRead(d.binding+0x48,&maximum,4)&&minimum<=maximum&&current==d.integer&&minimum==d.minimum&&maximum==d.maximum;}
 bool acquire(uintptr_t&pin){unsigned char iid[16]{};if(!profile(b)||!nativeWindowContextRead(b+0x7605f00,iid,16))return false;return ((BridgeUnknown*)d.binding)->query(iid,(void**)&pin)==OK;}
 bool role(uintptr_t pin){uintptr_t vt=0,countFn=0,labelFn=0;return pin==d.binding+0x58&&nativeWindowContextRead(pin,&vt,8)&&nativeWindowContextRead(vt+0x48,&countFn,8)&&countFn==b+0x1b13450&&nativeWindowContextRead(vt+0x30,&labelFn,8)&&labelFn==b+0x455cfb0;}
 int count(uintptr_t pin){using Fn=int(*)(void*);return ((Fn)(b+0x1b13450))((void*)pin);}
 bool label(uintptr_t pin,int index,std::u16string&text){using Fn=const wchar_t*(*)(void*,int);const wchar_t*s=((Fn)(b+0x455cfb0))((void*)pin,index);if(!s)return false;for(unsigned i=0;i<1024;++i){wchar_t c=0;if(!nativeWindowContextRead((uintptr_t)(s+i),&c,2))return false;if(!c)return true;text.push_back((char16_t)c);}return false;}
 void release(uintptr_t pin){((BridgeUnknown*)pin)->release();}
};
static semantic_stringlist::Snapshot capture(uintptr_t b,const semantic_binding::Descriptor&d){Ops o{b,d};return semantic_stringlist::capture(o);}
// Original native getDisplay() writes at most127 UTF16 units + NUL; exactly127 cannot prove no truncation.
static bool text(uintptr_t b,const semantic_binding::Descriptor&d,wchar_t*out,unsigned capacity){if(capacity<128||!profile(b)||!identity(b,d))return false;uintptr_t sv=0,get=0;if(!nativeWindowContextRead(d.binding+0x10,&sv,8)||!nativeWindowContextRead(sv+0x18,&get,8)||get!=b+0x455a5f0)return false;int32_t before=0;if(!nativeWindowContextRead(d.binding+0x40,&before,4)||before!=d.integer)return false;wchar_t value[128]{};using Fn=void(*)(void*,wchar_t*);((Fn)(b+0x455a5f0))((void*)(d.binding+0x10),value);int32_t after=0;if(!identity(b,d)||!nativeWindowContextRead(d.binding+0x40,&after,4)||after!=before)return false;unsigned n=0;while(n<128&&value[n])++n;if(n>=127)return false;memcpy(out,value,(n+1)*2);return true;}
static void wide(FILE*f,const std::u16string&s){fputc(34,f);for(auto c:s){if(c==34||c==92){fputc(92,f);fputc((char)c,f);}else if(c>=32&&c<127)fputc((char)c,f);else{fputc(92,f);fprintf(f,"u%04x",unsigned(c));}}fputc(34,f);}
}
