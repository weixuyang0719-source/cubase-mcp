#include "window_context.hpp"
static bool nativeWindowContextSpan(uintptr_t p,size_t n){
 if(!p||n>~uintptr_t(0)-p)return false;uintptr_t end=p+n;
 while(p<end){MEMORY_BASIC_INFORMATION m={};if(!countedVirtualQuery((void*)p,&m)||m.State!=MEM_COMMIT||(m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
 DWORD q=m.Protect&255;if(q!=PAGE_READONLY&&q!=PAGE_READWRITE&&q!=PAGE_WRITECOPY&&q!=PAGE_EXECUTE_READ&&q!=PAGE_EXECUTE_READWRITE&&q!=PAGE_EXECUTE_WRITECOPY)return false;
 uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;if(next<=p)return false;p=next<end?next:end;}return true;
}
// Deploy 24: the copy is fault-tolerant (an access violation after the span check reads as "unreadable").
static bool nativeGuardedCopy(void* dst,const void* src,size_t n){__try{memcpy(dst,src,n);return true;}__except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return false;}}
static bool nativeWindowContextRead(uintptr_t p,void* dst,size_t n){if(!nativeWindowContextSpan(p,n))return false;return nativeGuardedCopy(dst,(void*)p,n);}
static bool nativeWindowContextBinary(uintptr_t b){
 static constexpr const auto& owner = ::compat_pins::tokens.k82;
 static constexpr const auto& iterator = ::compat_pins::tokens.k1396;
 unsigned char bytes[8]={};uintptr_t slot=0;
 static constexpr const auto& derivedCtor = ::compat_pins::tokens.k1397;   // 15.0.30: call -> 0x475d190 (was 0x46a6ad0 in 15.0.6; same 0xb66c0 section shift as the owner 0x46a6e20->0x475d4e0, relative distance 0x350 preserved in both)
 return nativeWindowContextRead(b+0x475d4e0,bytes,5)&&! compat_pins::compare(bytes,owner,5)&&nativeWindowContextRead(b+0x455495b,bytes,8)&&! compat_pins::compare(bytes,iterator,8)&&nativeWindowContextRead(b+0x5ede808+0x138,&slot,8)&&slot==b+0x4554930&&nativeWindowContextRead(b+0x4886f18,bytes,5)&&! compat_pins::compare(bytes,derivedCtor,5);
}
// Adapter inclusion: Windows + stdint/cstdio/cstring already included; main UI thread only.
// Envelope is supplied by existing bridge; deliberately no top-level pid.
#include "modern_time_context_operation.inc"
#include "platform_descriptor_operation.inc"
static void inspectNativeWindowControllers(FILE* f){
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);native_window_context::Result result;
 if(!nativeWindowContextBinary(image)){fprintf(f,"\"ok\":false,\"error\":\"unsupported_native_window_binary\"}");return;}
 if(!native_window_context::acquire(image,nativeWindowContextRead,result)){fprintf(f,"\"ok\":false,\"error\":\"%s\"}",result.error);return;}
 fprintf(f,"\"ok\":true,\"source\":\"native_uwindow_manager\",\"hwnd_binding_verified\":false,\"selection_acquired\":false,\"windows\":[");
 for(unsigned i=0;i<result.count;++i){auto& r=result.rows[i];if(i)fputc(',',f);fprintf(f,"{\"native_window_token\":\"0x%llx\",\"window_vtable_rva\":\"0x%llx\",\"state_token\":\"0x%llx\",\"platform_token\":\"0x%llx\",\"owner_token\":\"0x%llx\",\"owner_vtable_rva\":\"0x%llx\",\"key_controller\":%s,\"document_token\":\"0x%llx\"",(unsigned long long)r.window,(unsigned long long)(r.windowVt-image),(unsigned long long)r.state,(unsigned long long)r.platform,(unsigned long long)r.owner,(unsigned long long)(r.ownerVt?r.ownerVt-image:0),r.keyController?"true":"false",(unsigned long long)r.document);emitModernTimeContextFields(f,image,r.owner);emitNativePlatformDescriptor(f,image,r.platform);fputc('}',f);}
 fprintf(f,"]}");
}
