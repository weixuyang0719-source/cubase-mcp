#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// Offline-qualified Part class/native Lock handler evidence only.
// No getter/command invocation, memory write or GUI checkbox equivalence claim.
namespace part_native_lock_state {
struct State {
 bool complete=false,anyLocked=false;
 uintptr_t primary=0;
 uint32_t rawFlags=0;
 unsigned nativeAttributeMask=0;
 const char*error="unobserved";
};
inline unsigned attributeMask(uint32_t flags){
 return ((flags>>3)&1u)|(((flags>>6)&1u)<<1)|(((flags>>14)&1u)<<2);
}
template<class Read>State capture(uintptr_t base,uintptr_t generic,Read read){
 State s;
 if(!base||generic<0x20){s.error="explicit_host_base_and_concrete_Part_required";return s;}
 uintptr_t genericVT=0,primaryVT=0,getter=0;
 s.primary=generic-0x20;
 if(!read(generic,&genericVT,sizeof(genericVT))||genericVT!=base+0x5f3fd10||
    !read(s.primary,&primaryVT,sizeof(primaryVT))||primaryVT!=base+0x5f3f960){s.error="exact_MIDI_Part_primary_and_generic_class_required";return s;}
 if(!read(primaryVT+60*sizeof(uintptr_t),&getter,sizeof(getter))||getter!=base+0x31a5ff0){s.error="qualified_Part_native_lock_getter_identity_required";return s;}
 static constexpr const auto& expected = ::compat_pins::tokens.k860;
 unsigned char bytes[sizeof(expected)]{};
 if(!read(getter,bytes,sizeof(bytes))|| compat_pins::compare(bytes,expected,sizeof(bytes))){s.error="qualified_Part_lock_mask_getter_bytes_required";return s;}
 if(!read(s.primary+0x30,&s.rawFlags,sizeof(s.rawFlags))){s.error="current_Part_lock_flags_unreadable_not_unlocked";return s;}
 s.nativeAttributeMask=attributeMask(s.rawFlags);
 s.anyLocked=(s.rawFlags&0x4048u)!=0;s.complete=true;s.error=nullptr;return s;
}
inline bool same(const State&a,const State&b){
 return a.complete&&b.complete&&a.primary==b.primary&&a.rawFlags==b.rawFlags&&
  a.nativeAttributeMask==b.nativeAttributeMask&&a.anyLocked==b.anyLocked;
}
}
