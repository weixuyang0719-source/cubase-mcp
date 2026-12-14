// Host UI thread. Include after window_context_operation.inc and command service declarations.
#include "repeat-receiver-identity.hpp"
static void inspectNativeRepeatReceiverIdentity(FILE*f){
 const uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);
 if(!repeat_receiver::profile(b,nativeWindowContextRead)){fputs("\"ok\":false,\"read_only\":true,\"error\":\"unsupported_formal_repeat_receiver_binary\"}",f);return;}
 if(!liveBroker){fputs("\"ok\":false,\"read_only\":true,\"error\":\"broker_unavailable\"}",f);return;}
 using Lookup=Result(*)(void*,const unsigned char*,void**);
 BridgeUnknown*service=nullptr;
 Result lookup=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
 if(lookup!=OK||!service){if(service)service->release();fputs("\"ok\":false,\"read_only\":true,\"error\":\"command_service_unavailable\"}",f);return;}
 const auto r=repeat_receiver::inspect(b,(uintptr_t)service,nativeWindowContextRead);
 // The returned service reference is the only owned pin. The receiver is a freshly checked sibling subobject.
 // No receiver calls, CanInterpret calls, cached pointers, pending dispatch, or cross-request receipt.
 service->release();service=nullptr;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"profile_verified\":true,\"formal_receiver_role_verified\":%s,\"receiver_plus8_equals_command_service\":%s,\"owned_service_reference_released\":true,\"action_dispatched\":false,\"CanInterpret_called\":false,\"project_mutation_attempted\":false,\"receiver_token\":\"%llx\",\"command_service_token\":\"%llx\",\"receiver_vtable_rva\":\"%llx\",\"receiver_slot0_rva\":\"%llx\",\"service_vtable_rva\":\"%llx\",\"scope_verified\":false,\"project_selection_verified\":false,\"undo_kind\":\"NA_read_only_identity\",\"error\":",r.ok?"true":"false",r.ok?"true":"false",r.receiver&&r.receiver+8==r.service?"true":"false",(unsigned long long)r.receiver,(unsigned long long)r.service,(unsigned long long)(r.receiverVT>=b?r.receiverVT-b:0),(unsigned long long)(r.receiverMethod>=b?r.receiverMethod-b:0),(unsigned long long)(r.serviceVT>=b?r.serviceVT-b:0));
 if(r.error)fprintf(f,"\"%s\"",r.error);else fputs("null",f);
 fputs(",\"identity_source\":\"same_native_command_manager_ctor_receiver_this10_service_this18\",\"routing_boundary\":\"native_handler_tries_current_and_other_UWindow_then_registered_recipients; identity_does_not_select_Project_or_Part\"}",f);
}
