#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
namespace quantize_group_extended {
struct Model{uintptr_t identity=0;int16_t grid=0,type=0,tuplet=0;uint64_t swingBits=0;int displayedSwing=0;uint32_t swingFlags=0;};
inline uint64_t bits(double value){uint64_t out;memcpy(&out,&value,8);return out;}
inline double value(uint64_t raw){double out;memcpy(&out,&raw,8);return out;}
inline uint64_t storedForPercent(int percent){float normalized=float(percent)/float(100);return bits(double(normalized));}
inline int exactRestorablePercent(uint64_t original){int result=-1;for(int p=0;p<=100;++p)if(storedForPercent(p)==original){if(result!=-1)return -1;result=p;}return result;}
inline bool available(const Model&s){return s.tuplet==1&&s.type==0&&s.grid!=0;}
inline int combined(const Model&s){if(s.type<0||s.type>2||s.grid<0||s.grid>7)return -1;return s.grid==0?0:int(s.grid)+7*int(s.type);}
inline bool matches(const Model&a,const Model&z){return a.identity==z.identity&&a.grid==z.grid&&a.type==z.type&&a.tuplet==z.tuplet&&a.swingBits==z.swingBits&&a.displayedSwing==z.displayedSwing&&a.swingFlags==z.swingFlags;}
// Read-only prototype, caller must already retain/revalidate the exact semantic owner and descriptors.
// No virtual methods or setters are invoked. No production integration/public exposure in this successor.
template<class Read>bool capture(uintptr_t b,uintptr_t gridBinding,uintptr_t swingBinding,Read read,Model&out,const char**reason=nullptr){
 auto fail=[&](const char*why){if(reason)*reason=why;return false;};
 auto once=[&](Model&s){uintptr_t gv=0,sv=0,gm=0,sm=0,mv=0,fn=0;if(!read(gridBinding,&gv,8)||!read(swingBinding,&sv,8))return fail("quantize_grid_or_Swing_binding_role_unreadable");if(gv!=b+0x5f44b68||sv!=b+0x5f44f70)return fail("quantize_grid_or_Swing_binding_class_mismatch");if(!read(gridBinding+0x98,&gm,8)||!read(swingBinding+0x68,&sm,8))return fail("quantize_hidden_model_join_unreadable");if(!gm||gm!=sm)return fail("quantize_grid_and_Swing_model_identity_disagree");if(!read(gm,&mv,8)||!read(mv+0x30,&fn,8))return fail("quantize_hidden_model_class_unreadable");if(mv!=b+0x5f43208||fn!=b+0x1bfb480)return fail("quantize_hidden_model_exact_class_mismatch");s.identity=gm;if(!read(gm+0x10,&s.grid,2)||!read(gm+0x12,&s.type,2)||!read(gm+0x20,&s.tuplet,2)||!read(gm+0x18,&s.swingBits,8)||!read(swingBinding+0x40,&s.displayedSwing,4)||!read(swingBinding+0x20,&s.swingFlags,4))return fail("quantize_hidden_model_or_display_payload_unreadable");return true;};
 Model first,second;if(!once(first)||!once(second))return false;if(!matches(first,second))return fail("quantize_hidden_model_changed_during_double_read");if(combined(first)<0||first.tuplet<1||first.tuplet>127||first.displayedSwing<0||first.displayedSwing>100||!std::isfinite(value(first.swingBits)))return fail("quantize_hidden_model_value_outside_verified_native_domain");out=first;if(reason)*reason=nullptr;return true;
}
}
