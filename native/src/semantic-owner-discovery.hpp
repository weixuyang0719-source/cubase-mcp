#pragma once
// Exact UStandardDialog derives through 46bb4e0 -> 46a6ad0 (UWindow constructor).
// Decode only this proven additional role. Stack modal scope tokens never persist across requests.
namespace semantic_owner_discovery {
struct Diagnostic {bool decoded=false,fieldLayoutDecoded=false,ownerPresenceKnown=false,platformRead=false,hwndBound=false,ownerSupported=false;bool formalTypeKnown=false,formalIsUWindow=false,formalStable=false,formalHwndVerified=false;uintptr_t formalHwnd=0;const char*reason="unsupported_native_window_profile";};
template<class Read>bool profile(uintptr_t b,Read read){unsigned char v[16];
 {static constexpr const auto& e = ::compat_pins::tokens.k1216;if(!read(b+0x4771cad,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1217;if(!read(b+0x4771cfb,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1218;if(!read(b+0x475d1d8,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1219;if(!read(b+0x475d209,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1188;if(!read(b+0x475d4e0,v,16)|| compat_pins::compare(v,e,16))return false;}
return true;}
template<class Read>Diagnostic decodeStatic(uintptr_t b,native_window_context::Row&row,Read read){
 Diagnostic d;
 if(row.windowVt==b+0x65cc6c0){
  if(!profile(b,read)){d.reason="UStandardDialog_inheritance_binary_mismatch";return d;}
  uintptr_t back=0;
  if(!read(row.window+0x80,&row.state,8)||!row.state||!read(row.state,&back,8)||back!=row.window||!read(row.state+0x80,&row.platform,8)||!read(row.window+0x78,&row.owner,8)){d.reason="UStandardDialog_base_state_owner_unreadable_or_backreference_mismatch";return d;}
  if(row.owner&&!read(row.owner,&row.ownerVt,8)){d.reason="UStandardDialog_owner_vtable_unreadable";return d;}
  d.decoded=true;
 }else d.decoded=row.windowVt==b+0x5eeec20||row.windowVt==b+0x5fb6f60;
 if(!d.decoded)return d;d.ownerPresenceKnown=true;
 if(!row.owner){d.reason="decoded_owner_slot_null_not_controller_absence_claim";return d;}
 for(const auto&r:semantic_binding::roles)if(row.ownerVt==b+r.ownerVT)d.ownerSupported=true;
 d.reason=d.ownerSupported?"owner_role_supported_HWND_and_QI_pending":"decoded_owner_role_not_in_typed_catalog";
 return d;
}
// Pure read-callback compatibility for existing static-layout fixtures. Production native read overload is in the formal adapter.
template<class Read>Diagnostic decode(uintptr_t b,native_window_context::Row&row,Read read){return decodeStatic(b,row,read);}

}
