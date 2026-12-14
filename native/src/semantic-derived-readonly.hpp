#pragma once
#include <cstdint>
#include <cstring>
namespace semantic_binding_derived {
struct Role{uintptr_t vt,classFn,isType;const char*name;bool boolean;};
static const Role roles[]={
 {0x5f43680,0x1bfb640,0x1bfc180,"PLengthSnapValue",false},
 {0x5f08858,0x1aa6290,0x1aa62b0,"PTicksValue",false},
 {0x5f1e340,0x1b134a0,0x1b13590,"Binding::IntDefValue",false},
 {0x5f1e6d0,0x1b134c0,0x1b13650,"Binding::StringListValue",false},
 {0x5f43d80,0x1bfb540,0x1bfbb30,"MQuantizeGridValue",false},
 {0x5f44b68,0x1bfb4e0,0x1bfb8e0,"MQGridTypeValue",false},
 {0x5f44f70,0x1bfb5e0,0x1bfbf10,"MQuantizeSwingValue",false},
 {0x5f45300,0x1bfb560,0x1bfbc20,"MQuantizeMagneticValue",false},
 {0x5f45698,0x1bfb500,0x1bfb9d0,"MQIterativeModeValue",true},
 {0x5f45db8,0x1bfb4c0,0x1bfb830,"MQAudioWarpModeValue",true},
 {0x5fc4048,0x1fcbaf0,0x1fcbda0,"RecentStringListValue",false},
 {0x5fc6d30,0x19fefc0,0x19dd9c0,"UMenuValue",false},
 {0x5fc9228,0x1fef590,0x1fef5d0,"CycleMarkerListValue",false},
 {0x5fca600,0x1ff8730,0x1ff8750,"MarkerTrackListValue",false},
 {0x5fcb780,0x2000b00,0x2000b40,"PlayOrderListValue",false},
 {0x62c9370,0x37ba7c0,0x37ba900,"MQuantizeTypeValue2",false},
 {0x62c9780,0x37ba7e0,0x37ba9f0,"MTupletValue2",false},
};
inline const Role*find(uintptr_t vt){for(const auto&r:roles)if(r.vt==vt)return &r;return nullptr;}
// Only existing GParamController GetInteger is invoked by the caller. No new virtual calls.
template<class Read>bool verify(uintptr_t b,uintptr_t vt,const Role&r,Read read){
 uintptr_t f=0;auto slot=[&](uintptr_t off,uintptr_t expected){return read(vt+off,&f,8)&&f==b+expected;};
 if(!slot(0x30,r.classFn)||!slot(0x38,r.isType)||!slot(0xe0,r.boolean?0x4559080:0x455bb30))return false;
 if(!r.boolean&&(!slot(0xe8,0x455bb80)||!slot(0xf8,0x455bbc0)))return false;
 // Actual original getter machine code, not a guessed field type on arbitrary Value.
 static constexpr const auto& intCode = ::compat_pins::tokens.k923;
 unsigned char bytes[4]{};if(!r.boolean&&(!read(b+0x455bb30,bytes,4)|| compat_pins::compare(bytes,intCode,4)))return false;
 return true;
}
}
