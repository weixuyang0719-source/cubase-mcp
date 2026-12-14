#pragma once
// Original MIDI Legato worker 1b8ae90 reads preference75d5fc0+34 (signed ticks)
// and +38 (Between Selected Notes Only). No PPQ or scalar-seconds conversion.
namespace piano_legato_configuration {
struct State{uintptr_t owner=0;int overlap=0;unsigned char selectedOnly=0;bool available=false;const char*error="Legato_preferences_unobserved";};
inline bool same(const State&a,const State&b){return a.available==b.available&&a.owner==b.owner&&a.overlap==b.overlap&&a.selectedOnly==b.selectedOnly;}
template<class Read>bool pins(uintptr_t b,Read read){
static constexpr const auto& p0 = ::compat_pins::tokens.k909;unsigned char z0[sizeof(p0)]{};if(!read(b+0x1b81d5d,z0,sizeof(z0))|| compat_pins::compare(p0,z0,sizeof(z0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k910;unsigned char z1[sizeof(p1)]{};if(!read(b+0x1b886e0,z1,sizeof(z1))|| compat_pins::compare(p1,z1,sizeof(z1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k911;unsigned char z2[sizeof(p2)]{};if(!read(b+0x1b88795,z2,sizeof(z2))|| compat_pins::compare(p2,z2,sizeof(z2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k912;unsigned char z3[sizeof(p3)]{};if(!read(b+0x1b88ac7,z3,sizeof(z3))|| compat_pins::compare(p3,z3,sizeof(z3)))return false;
return true;}
template<class Read>State capture(uintptr_t b,Read read){State a,z;if(!pins(b,read)){a.error="original_Legato_dispatch_worker_preference_pins_mismatch";return a;}auto one=[&](State&s){return read(b+0x76e2ac0,&s.owner,8)&&s.owner&&read(s.owner+0x34,&s.overlap,4)&&read(s.owner+0x38,&s.selectedOnly,1)&&s.selectedOnly<=1;};if(!one(a)||!one(z)||!same(a,z)){a.error="Legato_preferences_not_stable_complete";return a;}a.available=true;a.error=nullptr;return a;}
inline void emit(FILE*f,const State&s){fprintf(f,"{\"available\":%s,\"preference_owner\":\"%llx\",\"overlap_signed_native_ticks\":%d,\"between_selected_notes_only\":%s,\"unit\":\"original_native_tick_preference_no_assumed_PPQ\",\"preference_write_called\":false}",s.available?"true":"false",(unsigned long long)s.owner,s.overlap,s.selectedOnly?"true":"false");}
}
