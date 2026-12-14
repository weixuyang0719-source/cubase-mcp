#pragma once
#include <cstdint>
#include <cstring>
struct NativePlatformDescriptor {uintptr_t wrapper=0,wrapperVt=0,backend=0,backendVt=0,handleGetter=0,delegate=0,delegateVt=0,delegateGetter=0,holder=0,holderVt=0,holderGetter=0,delegatePrimary=0,delegatePrimaryVt=0,hwnd=0;uint32_t hwndThread=0,hwndProcess=0;const char*error=nullptr;bool hwndBindingVerified=false;};
template<class Read>static bool readNativePlatformDescriptor(uintptr_t image,uintptr_t platform,Read read,NativePlatformDescriptor&out){
 out={};out.wrapper=platform;auto word=[&](uintptr_t a,uintptr_t&v){return a&&a<=UINTPTR_MAX-0x70&&read(a,&v,8);};
 auto fail=[&](const char*e){out.error=e;return false;};
 static constexpr const auto& forward = ::compat_pins::tokens.k975;
 static constexpr const auto& nested = ::compat_pins::tokens.k976;
 static constexpr const auto& leaf = ::compat_pins::tokens.k164;unsigned char bytes[11]{};
 if(!read(image+0x46849d0,bytes,11)|| compat_pins::compare(bytes,forward,11)||!read(image+0x4b36940,bytes,11)|| compat_pins::compare(bytes,nested,11)||!read(image+0x4b2bde0,bytes,5)|| compat_pins::compare(bytes,leaf,5))return fail("platform_getter_binary_mismatch");
 uintptr_t f=0;if(!word(platform,out.wrapperVt)||out.wrapperVt!=image+0x65b9de0||!word(out.wrapperVt+0x68,f)||f!=image+0x46849d0)return fail("unsupported_platform_wrapper");
 if(!word(platform+8,out.backend)||!word(out.backend,out.backendVt)||!word(out.backendVt+0x68,out.handleGetter))return fail("platform_backend_unreadable");
 if(out.backendVt!=image+0x6659e98||out.handleGetter!=image+0x4b36940)return fail("unsupported_platform_backend");
 // +38 contains another native interface, never a HWND for this backend type.
 if(!word(out.backend+0x38,out.delegate)||!word(out.delegate,out.delegateVt)||!word(out.delegateVt+0x68,out.delegateGetter))return fail("platform_delegate_unreadable");
 uintptr_t holderSource=0,hwndSource=0,primary=0,primaryVt=0;
 if(out.delegateVt==image+0x6659720&&out.delegateGetter==image+0x4b2bde0){hwndSource=out.delegate+0x38;}
 else if(out.delegateVt==image+0x665bc20&&out.delegateGetter==image+0x4b410c0){
  static constexpr const auto& bridge = ::compat_pins::tokens.k977;
  static constexpr const auto& direct = ::compat_pins::tokens.k22;unsigned char code[18]{};
  if(!read(image+0x4b410c0,code,18)|| compat_pins::compare(code,bridge,18)||!read(image+0x4b2f670,code,5)|| compat_pins::compare(code,direct,5))return fail("platform_holder_getter_binary_mismatch");
  if(out.delegate<0x58)return fail("platform_delegate_underflow");primary=out.delegate-0x58;out.delegatePrimary=primary;
  if(!word(primary,primaryVt)||(out.delegatePrimaryVt=primaryVt)!=image+0x665bab0)return fail("platform_delegate_primary_role_mismatch");
  holderSource=out.delegate-0x50;
  if(!word(holderSource,out.holder)||!word(out.holder,out.holderVt)||!word(out.holderVt,out.holderGetter))return fail("platform_handle_holder_unreadable");
  if(out.holderVt!=image+0x6658f68||out.holderGetter!=image+0x4b2f670)return fail("unsupported_platform_handle_holder");
  hwndSource=out.holder+0x28;
 }else return fail("unsupported_platform_delegate");
 if(!word(hwndSource,out.hwnd)||!out.hwnd)return fail("platform_hwnd_unavailable");
 uintptr_t x=0;const uintptr_t addresses[]={platform,platform+8,out.backend,out.backendVt+0x68,out.backend+0x38,out.delegate,out.delegateVt+0x68,hwndSource,out.wrapperVt+0x68};const uintptr_t values[]={out.wrapperVt,out.backend,out.backendVt,out.handleGetter,out.delegate,out.delegateVt,out.delegateGetter,out.hwnd,image+0x46849d0};
 for(unsigned i=0;i<9;++i)if(!word(addresses[i],x)||x!=values[i])return fail("platform_binding_changed");
 if(holderSource){uintptr_t x=0;if(!word(primary,x)||x!=primaryVt||!word(holderSource,x)||x!=out.holder||!word(out.holder,x)||x!=out.holderVt||!word(out.holderVt,x)||x!=out.holderGetter)return fail("platform_handle_holder_changed");}
 return true;
}
template<class Validate>static bool validateNativePlatformHwnd(NativePlatformDescriptor&d,uint32_t currentPid,Validate validate){
 d.hwndBindingVerified=false;if(d.error||!d.hwnd)return false;uint32_t pid=0,tid=0;if(!validate(d.hwnd,pid,tid)||!tid){d.error="platform_hwnd_invalid";return false;}d.hwndProcess=pid;d.hwndThread=tid;if(!currentPid||pid!=currentPid){d.error="platform_hwnd_foreign_process";return false;}d.hwndBindingVerified=true;return true;
}
