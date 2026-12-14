#include "repeat-recipient-scope.hpp"
// Read only: exact formal native Interpret router's priority windows, not selection or command acceptance.
static void inspectNativeRepeatRecipientScope(FILE*f){
 const uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);
 if(!nativeWindowContextBinary(b)||!repeat_recipient::profile(b,nativeWindowContextRead)){fputs("\"ok\":false,\"read_only\":true,\"error\":\"unsupported_repeat_recipient_binary\"}",f);return;}
 native_window_context::Result windows;
 if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){fprintf(f,"\"ok\":false,\"read_only\":true,\"error\":\"%s\"}",windows.error);return;}
 auto r=repeat_recipient::inspect(b,nativeWindowContextRead,windows.rows,windows.count);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"source\":\"formal_Interpret_router_native_getter_leaf_read_equivalent\",\"window_count\":%u,\"duplicate_priority_window\":%s,\"commands_executed\":false,\"CanInterpret_called\":false,\"selection_acquired\":false,\"Project_scope_verified\":false,\"registered_recipient_fallback_not_enumerated\":true,\"priority_windows\":[",r.ok?"true":"false",windows.count,r.duplicate?"true":"false");
 for(unsigned i=0;i<2;++i){if(i)fputc(',',f);fprintf(f,"{\"priority\":%u,\"native_handler_slot\":%u,\"window_token\":\"%llx\",\"fresh_list_index\":%d",i+1,i==0?10:9,(unsigned long long)r.windows[i],r.rows[i]);
  if(r.rows[i]>=0){const auto&w=windows.rows[r.rows[i]];fprintf(f,",\"window_vtable_rva\":\"%llx\",\"owner_token\":\"%llx\",\"owner_vtable_rva\":\"%llx\",\"key_controller\":%s,\"document_token\":\"%llx\",\"field_layout_decoded\":%s,\"owner_role\":\"%s\"",(unsigned long long)(w.windowVt-b),(unsigned long long)w.owner,(unsigned long long)(w.ownerVt>=b?w.ownerVt-b:0),w.keyController?"true":"false",(unsigned long long)w.document,w.state?"true":"false",w.keyController?"proven_key_controller":"unclassified_do_not_infer_Project");if(w.platform)emitNativePlatformDescriptor(f,b,w.platform);}
  fputc('}',f);
 }
 fputs("],\"error\":",f);if(r.error)fprintf(f,"\"%s\"",r.error);else fputs("null",f);fputs(",\"undo_kind\":\"NA_read_only_recipient_snapshot\"}",f);
}
