#include "semantic-bound-value-core.hpp"
namespace semantic_bound_value_native {
struct Pin{uintptr_t rva;const char*bytes;unsigned n;};static const Pin pins[]={
 {0x4584d00,::compat_pins::tokens.k1207,5},
 {0x4585300,::compat_pins::tokens.k1208,20},
 {0x455a5f0,::compat_pins::tokens.k1209,109},
 {0x47dc4b0,::compat_pins::tokens.k1210,4},
 {0x1bfd130,::compat_pins::tokens.k1211,32},
 {0x46ce150,::compat_pins::tokens.k1212,78},
 {0x4584d26,::compat_pins::tokens.k1213,51},
 {0x4584b90,::compat_pins::tokens.k1214,35},
};
static bool profile(uintptr_t b){unsigned char code[112]{};for(auto&p:pins)if(!nativeWindowContextRead(b+p.rva,code,p.n)|| compat_pins::compare(code,p.bytes,p.n))return false;return true;}
static bool role(uintptr_t b,const semantic_binding::Descriptor&d){return d.vtable==b+0x65998b8||d.vtable==b+0x5f447b0;}
static bool identity(uintptr_t b,const semantic_binding::Descriptor&d){uintptr_t obj=0,vt=0,fmt=0;int32_t id=0;return role(b,d)&&profile(b)&&nativeWindowContextRead(d.record,&obj,8)&&obj==d.binding&&nativeWindowContextRead(obj,&vt,8)&&vt==d.vtable&&nativeWindowContextRead(obj+0x24,&id,4)&&id==d.id&&nativeWindowContextRead(vt+0x208,&fmt,8)&&fmt==b+(d.vtable==b+0x65998b8?0x4585300:0x1bfd130);}
struct ProxyOps{uintptr_t b;const semantic_binding::Descriptor&d;uintptr_t expectedVT=0;
 bool valid(){uintptr_t fn=0;return d.vtable==b+0x65998b8&&identity(b,d)&&nativeWindowContextRead(d.vtable+0x240,&fn,8)&&fn==b+0x4584d00;}
 uintptr_t target(){using Get=uintptr_t(*)(void*);return ((Get)(b+0x4584d00))((void*)d.binding);}
 bool method(uintptr_t vt,uintptr_t slot,uintptr_t&fn){auto dos=(const IMAGE_DOS_HEADER*)b;auto nt=(const IMAGE_NT_HEADERS*)(b+dos->e_lfanew);uintptr_t end=b+nt->OptionalHeader.SizeOfImage;return vt>=b&&vt<end&&nativeWindowContextRead(vt+slot,&fn,8)&&fn>=b&&fn<end;}
 bool pin(uintptr_t p){uintptr_t vt=0,fn=0;if(!nativeWindowContextRead(p,&vt,8)||!method(vt,8,fn))return false;return ((BridgeUnknown*)p)->addRef()!=0;}
 bool stable(uintptr_t p,uintptr_t&vt){if(!valid()||target()!=p||!nativeWindowContextRead(p,&vt,8)||vt<b)return false;if(!expectedVT)expectedVT=vt;return vt==expectedVT;}
 // Exact common native isType contract: original proxy44cef90 and GParam46184a0 use this protocol.
 bool isFloat(uintptr_t p,bool&result){uintptr_t vt=0,fn=0;if(!nativeWindowContextRead(p,&vt,8)||!method(vt,0x38,fn))return false;using Is=bool(*)(void*,const char*,bool);result=((Is)fn)((void*)p,"Binding::FloatValue",true);return true;}
 bool getFloat(uintptr_t p,float&out){uintptr_t vt=0,fn=0;if(!nativeWindowContextRead(p,&vt,8)||vt!=expectedVT||!method(vt,0x230,fn))return false;using Get=float(*)(void*);out=((Get)fn)((void*)p);return true;}
 void release(uintptr_t p){((BridgeUnknown*)p)->release();}
};
struct PresetOps{uintptr_t b;const semantic_binding::Descriptor&d;
 bool valid(){uintptr_t fn=0;return d.vtable==b+0x5f447b0&&identity(b,d)&&nativeWindowContextRead(d.vtable+0xe0,&fn,8)&&fn==b+0x47dc4b0;}
 bool read(int32_t&out){using Get=int32_t(*)(void*);out=((Get)(b+0x47dc4b0))((void*)d.binding);return true;}
};
static bool text(uintptr_t b,const semantic_binding::Descriptor&d,wchar_t*out,unsigned cap){if(cap<128||!identity(b,d))return false;uintptr_t secondary=0,fn=0;if(!nativeWindowContextRead(d.binding+0x10,&secondary,8)||!nativeWindowContextRead(secondary+0x18,&fn,8)||fn!=b+0x455a5f0)return false;
 ProxyOps proxy{b,d};uintptr_t target=0,vt=0;bool held=false;int32_t before=0,after=0;
 if(d.vtable==b+0x65998b8){target=proxy.target();if(!target||!proxy.pin(target))return false;held=true;if(!proxy.stable(target,vt)){proxy.release(target);return false;}}
 else{PresetOps preset{b,d};if(!preset.valid()||!preset.read(before))return false;}
 wchar_t tmp[128]{};using Get=void(*)(void*,wchar_t*);((Get)(b+0x455a5f0))((void*)(d.binding+0x10),tmp);bool unchanged=identity(b,d);
 if(held){unchanged=unchanged&&proxy.stable(target,vt);proxy.release(target);}else{PresetOps preset{b,d};unchanged=unchanged&&preset.valid()&&preset.read(after)&&before==after;}
 if(!unchanged)return false;unsigned n=0;while(n<128&&tmp[n])++n;if(n>=127)return false;memcpy(out,tmp,(n+1)*2);return true;}
static void className(uintptr_t b,uintptr_t vt,char*out,size_t cap){if(cap)out[0]=0;uintptr_t fn=0;unsigned char code[8]{};if(!nativeWindowContextRead(vt+0x30,&fn,8)||!nativeWindowContextRead(fn,code,8)||code[0]!=0x48||code[1]!=0x8d||code[2]!=0x5||code[7]!=0xc3)return;int32_t displacement=0;memcpy(&displacement,code+3,4);uintptr_t literal=fn+7+displacement;for(size_t i=0;i<cap;++i){char c=0;if(!nativeWindowContextRead(literal+i,&c,1)||c<0){out[0]=0;return;}out[i]=c;if(!c)return;}if(cap)out[0]=0;(void)b;}
static void emit(FILE*f,uintptr_t b,const semantic_binding::Descriptor&d){if(!role(b,d))return;
 if(d.vtable==b+0x5f447b0){PresetOps o{b,d};auto r=semantic_bound_value::preset(o);fprintf(f,",\"native_selection_index_known\":%s,\"native_selection_index\":",r.known?"true":"false");if(r.known)fprintf(f,"%d",r.index);else fputs("null",f);fputs(",\"selection_semantics\":\"native_preset_index_minus1_custom_not_parameter_value\",\"selection_range_known\":false,\"bound_value_error\":",f);if(r.error)jsonString(f,r.error);else fputs("null",f);return;}
 ProxyOps o{b,d};auto r=semantic_bound_value::proxy(o);char name[128]{};if(r.vtable)className(b,r.vtable,name,sizeof(name));fprintf(f,",\"proxy_target_present\":%s,\"proxy_target_token\":\"%llx\",\"proxy_target_vtable_rva\":\"%llx\",\"proxy_target_class\":",r.targetPresent?"true":"false",(unsigned long long)r.target,(unsigned long long)(r.vtable>=b?r.vtable-b:0));if(name[0])jsonString(f,name);else fputs("null",f);fprintf(f,",\"proxy_target_formal_FloatValue_known\":%s,\"proxy_target_formal_FloatValue\":%s,\"proxy_target_pinned\":%s,\"proxy_target_released\":%s,\"scalar_value_known\":%s,\"scalar_value\":",r.floatTypeKnown?"true":"false",r.floatType?"true":"false",r.pinned?"true":"false",r.released?"true":"false",r.known?"true":"false");if(r.known)fprintf(f,"%.17g",(double)r.value);else fputs("null",f);fputs(",\"scalar_return_type\":\"float32\",\"scalar_storage_type\":\"unassessed\",\"scalar_units_known\":false,\"scalar_units\":null,\"bound_value_error\":",f);if(r.error)jsonString(f,r.error);else fputs("null",f);
}
}
