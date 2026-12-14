#pragma once
#include <cstdint>
#include <cstring>
namespace semantic_owner_class {
struct Name {uintptr_t vtable=0,getter=0;char ascii[128]{};bool known=false;const char*error="unassessed";};
template<class Read>Name read(uintptr_t base,uintptr_t imageSize,uintptr_t verifiedPrimary,Read copy){
 Name n;auto fail=[&](const char*e){n.error=e;return n;};auto inside=[&](uintptr_t a,size_t z){return a>=base&&a-base<imageSize&&z<=imageSize-(a-base);};
 if(!verifiedPrimary||!copy(verifiedPrimary,&n.vtable,8)||!inside(n.vtable,0x38)||!copy(n.vtable+0x30,&n.getter,8)||!inside(n.getter,8))return fail("primary_class_getter_outside_profile_image");
 unsigned char code[8];if(!copy(n.getter,code,8)||code[0]!=0x48||code[1]!=0x8d||code[2]!=0x05||code[7]!=0xc3)return fail("primary_class_getter_not_exact_literal_leaf");
 int32_t displacement=0;memcpy(&displacement,code+3,4);uintptr_t text=n.getter+7+displacement;if(!inside(text,1))return fail("primary_class_literal_outside_image");
 for(unsigned i=0;i<128;++i){char c=0;if(!inside(text+i,1)||!copy(text+i,&c,1))return fail("primary_class_literal_unreadable");if(!c){if(!i)return fail("primary_class_literal_empty");n.known=true;n.error=nullptr;return n;}if((unsigned char)c<32||(unsigned char)c>126)return fail("primary_class_literal_not_ASCII");n.ascii[i]=c;}
 return fail("primary_class_literal_exceeds_explicit_capacity");
}
}
