#pragma once
#include <cstdint>
namespace repeat_action {
struct Route {bool available=false;uintptr_t interfacePointer=0,vtable=0,executeMethod=0;const char* error=nullptr;};
template<class Read> Route readCommandProcessor(uintptr_t image,Read read){
 Route r;
 if(!read(image+commandProcessorHolder,&r.interfacePointer,8)||!r.interfacePointer){r.error="existing_native_command_processor_holder_unavailable";return r;}
 if(!read(r.interfacePointer,&r.vtable,8)||!r.vtable||r.vtable<image||r.vtable>=image+imageSize){r.error="processor_vtable_not_in_pinned_image";return r;}
 if(!read(r.vtable+0x28,&r.executeMethod,8)||r.executeMethod<image||r.executeMethod>=image+imageSize){r.error="processor_execute_slot5_not_in_pinned_image";return r;}
 r.available=true;return r;
}
}
