#include "modern_time_context.hpp"
// Include after window_context_operation.inc. Called for a fresh row obtained by that reader.
static void emitModernTimeContextFields(FILE* f,uintptr_t image,uintptr_t discoveredOwner){
 modern_time_context::Result r;
 static constexpr const auto& queryThunk = ::compat_pins::tokens.k533;
 unsigned char bytes[9]={};
 fprintf(f,",\"modern_time_context\":{");
 if(!nativeWindowContextRead(image+0x3790bf8,bytes,9)|| compat_pins::compare(bytes,queryThunk,9)){fprintf(f,"\"available\":false,\"error\":\"unsupported_modern_mtime_binary\"}");return;}
 if(!modern_time_context::acquire(image,discoveredOwner,nativeWindowContextRead,r)){fprintf(f,"\"available\":false,\"error\":\"%s\"}",r.error);return;}
 fprintf(f,"\"available\":true,\"selection_acquired\":false,\"primary_token\":\"0x%llx\",\"part_adapters\":[",(unsigned long long)r.primary);
 for(int i=0;i<r.count;++i){auto&a=r.adapters[i];if(i)fputc(',',f);fprintf(f,"{\"adapter_token\":\"0x%llx\",\"vtable_rva\":\"0x%llx\",\"c8_method_rva\":\"0x%llx\",\"d0_method_rva\":\"0x%llx\",\"d8_method_rva\":\"0x%llx\"}",(unsigned long long)a.identity,(unsigned long long)(a.vtable-image),(unsigned long long)(a.c8Method-image),(unsigned long long)(a.d0Method-image),(unsigned long long)(a.d8Method-image));}
 fprintf(f,"]}");
}
