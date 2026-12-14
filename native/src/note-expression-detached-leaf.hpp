#pragma once
#include <cmath>
// ISOLATED CANDIDATE: not included/registered/dispatched. No host operation.
// The caller must independently qualify an existing exact Note/stream and its
// parameter mode. This helper neither decides OneShot semantics nor adds events.
namespace ne_detached_leaf_candidate {
struct Leaf {
 BridgeUnknown* generic = nullptr;
 BridgeUnknown* typed = nullptr;
 // Both references remain caller-owned. Add may transfer typed only on success.
 void release() { if(typed)typed->release(); if(generic)generic->release(); typed=nullptr;generic=nullptr; }
};
static bool binary(unsigned char* host) {
 { static constexpr const auto& expected = ::compat_pins::tokens.k593; if(!readableNative(host+0x1bbcf80,sizeof(expected)) ||  compat_pins::compare(host+0x1bbcf80,expected,sizeof(expected))) return false; }
 { static constexpr const auto& expected = ::compat_pins::tokens.k594; if(!readableNative(host+0x1bb9200,sizeof(expected)) ||  compat_pins::compare(host+0x1bb9200,expected,sizeof(expected))) return false; }
 { static constexpr const auto& expected = ::compat_pins::tokens.k595; if(!readableNative(host+0x1bb9210,sizeof(expected)) ||  compat_pins::compare(host+0x1bb9210,expected,sizeof(expected))) return false; }
 { static constexpr const auto& expected = ::compat_pins::tokens.k596; if(!readableNative(host+0x1bb9386,sizeof(expected)) ||  compat_pins::compare(host+0x1bb9386,expected,sizeof(expected))) return false; }
 return true;
}
static const char* initialize(unsigned char* host, unsigned nativeParameter,
                              double normalized, Leaf& out) {
 if(out.generic || out.typed) return "empty_detached_output_required";
 if(!std::isfinite(normalized)||normalized<0||normalized>1) return "finite_normalized_value_0_to_1_required";
 if(!binary(host)) return "exact_registered_NE_factory_and_setter_binary_required";
 using Factory=BridgeUnknown*(*)();
 BridgeUnknown* primary=((Factory)(host+0x1bbcf80))();
 if(!primary) return "registered_MNoteChangeEvent_factory_failed";
 void* vt=nullptr;
 if(!nativePointerAt(primary,0,&vt)||vt!=host+0x5f3e810)
  return "factory_profile_contradiction_preserved_unknown"; // No arbitrary release.
 unsigned char iid[16];memcpy(iid,host+0x75f8c78,16);
 bool queried=primary->query(genericEventID,(void**)&out.generic)==OK && out.generic
           && primary->query(iid,(void**)&out.typed)==OK && out.typed;
 primary->release();
 if(!queried){out.release();return "detached_NE_formal_interfaces_required";}
 void* setter=nullptr;
 if(!nativePointerAt(out.generic,0,&vt)||vt!=host+0x5f3ebe0
    ||!nativePointerAt(vt,20*8,&setter)||setter!=host+0x31a8d80
    ||!nativePointerAt(vt,21*8,&setter)||setter!=host+0x31a8e30
    ||(uintptr_t)out.typed!=(uintptr_t)out.generic+0x78
    ||!nativePointerAt(out.typed,0,&vt)||vt!=host+0x5f3ed78
    ||!nativePointerAt(vt,3*8,&setter)||setter!=host+0x1bb9200
    ||!nativePointerAt(vt,4*8,&setter)||setter!=host+0x1bbd380
    ||!nativePointerAt(vt,5*8,&setter)||setter!=host+0x1bbd660
    ||!nativePointerAt(vt,6*8,&setter)||setter!=host+0x1bb9210){out.release();return "detached_NE_typed_profile_required";}
 using SetParameter=Result(*)(void*,unsigned);
 using GetParameter=unsigned(*)(void*);
 using SetValue=Result(*)(void*,double,void*,void*);
 using GetValue=double(*)(void*);
 if(slot<SetParameter>(out.typed,3)(out.typed,nativeParameter)!=OK
    ||slot<SetValue>(out.typed,6)(out.typed,normalized,nullptr,nullptr)!=OK
    ||slot<GetParameter>(out.typed,4)(out.typed)!=nativeParameter
    ||slot<GetValue>(out.typed,5)(out.typed)!=normalized){out.release();return "detached_NE_formal_init_readback_failed";}
 return nullptr;
}
} // No Add/Remove, no history change, no submit, no public capability claim.
