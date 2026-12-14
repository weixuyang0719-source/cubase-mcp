#include "selection_registry.hpp"
#include "selection_registry_binary.inc"
static bool selectionRegistryNativeRead(void*,uintptr_t a,void*out,size_t n){if(!a||n>UINTPTR_MAX-a||!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;}
static SelectionRegistryResult selectionRegistryCapture;
// No caller-provided pointer. Acquires the native registry shared by existing
// PSizeExecutor view registrations, never constructs a list or calls a factory.
static void inspectSelectionContextRegistry(FILE*f){
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);if(!selectionRegistryBinary(host)){controlError(f,"unsupported_selection_registry_binary");return;}
 if(!readSelectionRegistry(nullptr,selectionRegistryNativeRead,(uintptr_t)host,selectionRegistryCapture)){controlError(f,selectionRegistryCapture.error);return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"buckets\":%d,\"registrations\":%d,\"current_editor_binding_verified\":false,\"selected_typed_objects_verified\":false,\"contexts\":[",selectionRegistryCapture.buckets,selectionRegistryCapture.count);
 for(int i=0;i<selectionRegistryCapture.count;++i){if(i)fputc(',',f);const auto&r=selectionRegistryCapture.rows[i];fprintf(f,"{\"view_root_token\":\"%llx\",\"observer_token\":\"%llx\",\"selection_context_token\":\"%llx\",\"view_token\":\"%llx\",\"selection_model_token\":\"%llx\",\"selection_list_token\":\"%llx\",\"registered_context_view_root_association_verified\":%s}",(unsigned long long)r.root,(unsigned long long)r.observer,(unsigned long long)r.context,(unsigned long long)r.view,(unsigned long long)r.model,(unsigned long long)r.list,r.contextVerified?"true":"false");}
 fputs("]}",f);
}
