#pragma once
#include <cstdint>
#include <cstring>
namespace piano_length_snap_read {
struct State{uintptr_t binding=0,model=0,modelVT=0;uint16_t raw=0;bool available=false;const char*error="unread";};
template<class Read>State capture(uintptr_t image,uintptr_t binding,Read read){State s;s.binding=binding;auto fail=[&](const char*e){s.error=e;return s;};uintptr_t v=0,f=0;
 if(!binding||!read(binding,&v,8)||v!=image+0x5f43680)return fail("exact_PLengthSnapValue_required");
 {static constexpr const auto& code = ::compat_pins::tokens.k921;unsigned char bytes[sizeof(code)];if(!read(image+0x1bf8640,bytes,sizeof(bytes))|| compat_pins::compare(bytes,code,sizeof(code)))return fail("original_lengthSnap_storage_formula_profile_mismatch");}
 {static constexpr const auto& code = ::compat_pins::tokens.k922;unsigned char bytes[sizeof(code)];if(!read(image+0x1bf86c0,bytes,sizeof(bytes))|| compat_pins::compare(bytes,code,sizeof(code)))return fail("original_lengthSnap_storage_formula_profile_mismatch");}
 {static constexpr const auto& code = ::compat_pins::tokens.k923;unsigned char bytes[sizeof(code)];if(!read(image+0x455bb30,bytes,sizeof(bytes))|| compat_pins::compare(bytes,code,sizeof(code)))return fail("original_lengthSnap_storage_formula_profile_mismatch");}
 if(!read(v+0xe0,&f,8)||f!=image+0x455bb30||!read(v+0xd8,&f,8)||f!=image+0x1bf86c0||!read(binding+0x50,&s.model,8)||!s.model||!read(s.model,&s.modelVT,8)||s.modelVT!=image+0x5f434e0||!read(s.modelVT+0x30,&f,8)||f!=image+0x1bfb660||!read(s.model+0x10,&s.raw,2))return fail("lengthSnap_owned_model_or_raw_word_unreadable");
 uintptr_t again=0;if(!read(binding+0x50,&again,8)||again!=s.model)return fail("lengthSnap_model_changed_during_read");s.available=true;s.error=nullptr;return s;
}
inline bool same(const State&a,const State&b){return a.available&&b.available&&a.binding==b.binding&&a.model==b.model&&a.modelVT==b.modelVT&&a.raw==b.raw;}
}
