#include "cc_opaque_store.hpp"
#include "cc_curve_diagnostic_request.inc"
static bool ccDiagnosticRead(void*,uintptr_t address,void* output,size_t bytes){
 if(!address||bytes>UINTPTR_MAX-address)return false;uintptr_t end=address+bytes,cursor=address;
 while(cursor<end){MEMORY_BASIC_INFORMATION region={};if(!VirtualQuery((void*)cursor,&region,sizeof(region))||region.State!=MEM_COMMIT||(region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
  DWORD p=region.Protect&0xff;if(p!=PAGE_READONLY&&p!=PAGE_READWRITE&&p!=PAGE_WRITECOPY&&p!=PAGE_EXECUTE_READ&&p!=PAGE_EXECUTE_READWRITE&&p!=PAGE_EXECUTE_WRITECOPY)return false;
  uintptr_t next=(uintptr_t)region.BaseAddress+region.RegionSize;if(next<=cursor)return false;cursor=next<end?next:end;
 }memcpy(output,(void*)address,bytes);return true;
}
static void ccDiagnosticHex(FILE* f,const unsigned char* bytes,size_t size){fputc('"',f);for(size_t i=0;i<size;++i)fprintf(f,"%02x",bytes[i]);fputc('"',f);}
static MidiNoteRead ccDiagnosticSnapshot; // request UI serialization; no large stack snapshot
static void inspectCcCurveDiagnostic(FILE* f,const char* argument){
 CcCurveDiagnosticRequest req;if(!parseCcCurveDiagnosticRequest(argument,req)){controlError(f,req.error);return;}
 MidiNoteReadArgument options;if(!midiNoteReadArgument(req.partSelector,&options)){controlError(f,options.error);return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);if(!midiControllerRawLayout(host)){controlError(f,"unsupported_controller_binary");return;}
 BridgeUnknown* project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}MidiCensusFind find;
 auto cleanup=[&](){releaseMidiCensusFind(find);project->release();};
 if(!midiNoteTimeResolve(project,options,find)){controlError(f,find.targetError?find.targetError:"part_resolution_failed");cleanup();return;}
 ccDiagnosticSnapshot=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,ccDiagnosticSnapshot)){controlError(f,"part_snapshot_incomplete");cleanup();return;}
 auto row=midiNoteTimeRow(ccDiagnosticSnapshot,req.eventId);if(!row){controlError(f,"cc_event_not_in_fresh_part");cleanup();return;}
 if(!row->isController||!row->controllerValuesRead||req.eventId<0x20){controlError(f,"selected_event_is_not_verified_stored_cc");cleanup();return;}
 int number=0,value=0;double normalized=0;const char* error=nullptr;
 if(!midiControllerRawFields((void*)req.eventId,host,true,&number,&value,&normalized,&error)){controlError(f,error);cleanup();return;}
 uintptr_t primary=req.eventId-0x20;auto store=ccReadOpaqueStore(nullptr,ccDiagnosticRead,primary,(uintptr_t)host);
 if(!store.available){controlError(f,store.error);cleanup();return;}
 unsigned char header[0xa8]={};if(!ccDiagnosticRead(nullptr,primary,header,sizeof(header))){controlError(f,"cc_native_header_unreadable");cleanup();return;}
 // Concrete default owner was proved by constructor/registry, not inferred from byte differences.
 bool simple=store.payload&&store.payloadVtable==(uintptr_t)host+0x61cfdc0;unsigned char owner[0x18]={};uintptr_t shapeObject=0,shapeVtable=0;bool ownerRead=false,shapeRead=false;
 if(simple){ownerRead=ccDiagnosticRead(nullptr,store.payload,owner,sizeof(owner));if(ownerRead){memcpy(&shapeObject,owner+0x10,8);if(shapeObject)shapeRead=ccDiagnosticRead(nullptr,shapeObject,&shapeVtable,8);}}
 unsigned char finalHeader[0xa8]={};
 if(!ccDiagnosticRead(nullptr,primary,finalHeader,sizeof(finalHeader))|| compat_pins::compare(header,finalHeader,sizeof(header))){controlError(f,"cc_native_header_changed_during_capture");cleanup();return;}
 if(ownerRead){unsigned char finalOwner[0x18]={};if(!ccDiagnosticRead(nullptr,store.payload,finalOwner,sizeof(finalOwner))|| compat_pins::compare(owner,finalOwner,sizeof(owner))){controlError(f,"cc_curve_owner_changed_during_capture");cleanup();return;}}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"scope\":\"one_fresh_part_stored_cc_native_curve_diagnostic\",\"part_id\":\"%llx\",\"event_id\":\"%llx\",\"controller\":%d,\"value\":%d,\"position_seconds\":%.17g,\"primary_hex\":",(unsigned long long)(uintptr_t)find.event,(unsigned long long)req.eventId,number,value,row->start);ccDiagnosticHex(f,header,sizeof(header));
 fprintf(f,",\"embedded_vtable_rva\":\"%llx\",\"curve_owner\":\"%llx\",\"curve_owner_vtable\":\"%llx\",\"owner_is_MEventCurveSimple\":%s,\"owner_bytes_available\":%s,\"owner_hex\":",(unsigned long long)(store.embeddedVtable-(uintptr_t)host),(unsigned long long)store.payload,(unsigned long long)store.payloadVtable,simple?"true":"false",ownerRead?"true":"false");if(ownerRead)ccDiagnosticHex(f,owner,sizeof(owner));else fputs("null",f);
 fprintf(f,",\"owner_pointer_at_10\":\"%llx\",\"owner_pointer_vtable_available\":%s,\"owner_pointer_vtable\":\"%llx\",\"curve_type\":null,\"shape\":null,\"curve_semantics_verified\":false,\"native_undo_verified\":false,\"undo_na_reason\":\"read_only_diagnostic_no_native_edit\"}",(unsigned long long)shapeObject,shapeRead?"true":"false",(unsigned long long)shapeVtable);cleanup();
}
