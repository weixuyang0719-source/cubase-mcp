#include "cc_curve_shape.hpp"
// Definition is supplied later by the existing command provider. Read-only byte/profile checks.
static bool ccCurveCommandBinary(const unsigned char* host);

static bool ccShapeDiagnosticRead(void*,uintptr_t address,void* output,size_t bytes){
 if(!address||bytes>UINTPTR_MAX-address)return false;uintptr_t end=address+bytes,cursor=address;
 while(cursor<end){MEMORY_BASIC_INFORMATION region={};if(!VirtualQuery((void*)cursor,&region,sizeof(region))||region.State!=MEM_COMMIT||(region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
  DWORD p=region.Protect&0xff;if(p!=PAGE_READONLY&&p!=PAGE_READWRITE&&p!=PAGE_WRITECOPY&&p!=PAGE_EXECUTE_READ&&p!=PAGE_EXECUTE_READWRITE&&p!=PAGE_EXECUTE_WRITECOPY)return false;
  uintptr_t next=(uintptr_t)region.BaseAddress+region.RegionSize;if(next<=cursor)return false;cursor=next<end?next:end;
 }memcpy(output,(void*)address,bytes);return true;
}
static void ccShapeDiagnosticHex(FILE* f,const unsigned char* bytes,size_t size){fputc('"',f);for(size_t i=0;i<size;++i)fprintf(f,"%02x",bytes[i]);fputc('"',f);}
static MidiUnifiedSnapshot ccShapeDiagnosticSnapshot; // request UI serialization; no large stack snapshot
static void inspectCcCurveShapeDiagnostic(FILE* f,const char* argument){
 CcCurveDiagnosticRequest req;if(!parseCcCurveDiagnosticRequest(argument,req)){controlError(f,req.error);return;}
 MidiNoteReadArgument options;if(!midiNoteReadArgument(req.partSelector,&options)){controlError(f,options.error);return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);if(!midiControllerRawLayout(host)){controlError(f,"unsupported_controller_binary");return;}
 BridgeUnknown* project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}MidiCensusFind find;
 auto cleanup=[&](){releaseMidiCensusFind(find);project->release();};
 if(!midiNoteTimeResolve(project,options,find)){controlError(f,find.targetError?find.targetError:"part_resolution_failed");cleanup();return;}
 ccShapeDiagnosticSnapshot=MidiUnifiedSnapshot();if(!midiUnifiedPartSnapshot(project,(uintptr_t)find.event,host,ccShapeDiagnosticSnapshot)){controlError(f,"part_snapshot_incomplete");cleanup();return;}
 auto row=midiNoteTimeRow(ccShapeDiagnosticSnapshot.read,req.eventId);if(!row){controlError(f,"cc_event_not_in_fresh_part");cleanup();return;}
 auto extra=midiUnifiedExtra(ccShapeDiagnosticSnapshot,req.eventId);if(!extra||extra->kind!=req.family||(extra->kind!=2&&extra->kind!=4&&extra->kind!=5&&extra->kind!=6)||req.eventId<0x20){controlError(f,"selected_event_is_not_verified_stored_cc");cleanup();return;}
 int number=0,value=0;double normalized=0;const char* error=nullptr;
 if(extra->kind==2){if(!midiControllerRawFields((void*)req.eventId,host,true,&number,&value,&normalized,&error)){controlError(f,error);cleanup();return;}}else{number=-1;value=-1;normalized=extra->typedNorm;}
 uintptr_t primary=req.eventId-0x20;auto store=ccReadOpaqueStore(nullptr,ccShapeDiagnosticRead,primary,(uintptr_t)host);
 if(!store.available){controlError(f,store.error);cleanup();return;}
 unsigned char header[0xa8]={};if(!ccShapeDiagnosticRead(nullptr,primary,header,sizeof(header))){controlError(f,"cc_native_header_unreadable");cleanup();return;}
 // Concrete default owner was proved by constructor/registry, not inferred from byte differences.
 bool simple=store.payload&&store.payloadVtable==(uintptr_t)host+0x61cfdc0;unsigned char owner[0x18]={};uintptr_t shapeObject=0,shapeVtable=0;bool ownerRead=false,shapeRead=false;
 if(simple){ownerRead=ccShapeDiagnosticRead(nullptr,store.payload,owner,sizeof(owner));if(ownerRead){memcpy(&shapeObject,owner+0x10,8);if(shapeObject)shapeRead=ccShapeDiagnosticRead(nullptr,shapeObject,&shapeVtable,8);}}
 auto typedShape=ccReadCurveShape(nullptr,ccShapeDiagnosticRead,store.payload,(uintptr_t)host);
 unsigned char finalHeader[0xa8]={};
 if(!ccShapeDiagnosticRead(nullptr,primary,finalHeader,sizeof(finalHeader))|| compat_pins::compare(header,finalHeader,sizeof(header))){controlError(f,"cc_native_header_changed_during_capture");cleanup();return;}
 if(ownerRead){unsigned char finalOwner[0x18]={};if(!ccShapeDiagnosticRead(nullptr,store.payload,finalOwner,sizeof(finalOwner))|| compat_pins::compare(owner,finalOwner,sizeof(owner))){controlError(f,"cc_curve_owner_changed_during_capture");cleanup();return;}}
 fprintf(f,"\"family\":\"%s\",\"value_domain\":\"%s\",\"native_normalized_payload\":%.17g,\"ordinary_cc_payload_applicable\":%s,",extra->kind==2?"cc":extra->kind==4?"channel_pressure":extra->kind==5?"pitch_bend14":"poly_pressure",extra->kind==5?"pitch_bend14_native_normalized_not_7bit_or_semitones":"native_normalized_7bit_projection",normalized,extra->kind==2?"true":"false");
 fprintf(f,"\"ok\":true,\"read_only\":true,\"scope\":\"one_fresh_part_stored_family_native_curve_diagnostic\",\"part_id\":\"%llx\",\"event_id\":\"%llx\",\"controller\":%d,\"value\":%d,\"position_seconds\":%.17g,\"primary_hex\":",(unsigned long long)(uintptr_t)find.event,(unsigned long long)req.eventId,number,value,row->start);ccShapeDiagnosticHex(f,header,sizeof(header));
 fprintf(f,",\"embedded_vtable_rva\":\"%llx\",\"curve_owner\":\"%llx\",\"curve_owner_vtable\":\"%llx\",\"owner_is_MEventCurveSimple\":%s,\"owner_bytes_available\":%s,\"owner_hex\":",(unsigned long long)(store.embeddedVtable-(uintptr_t)host),(unsigned long long)store.payload,(unsigned long long)store.payloadVtable,simple?"true":"false",ownerRead?"true":"false");if(ownerRead)ccShapeDiagnosticHex(f,owner,sizeof(owner));else fputs("null",f);
 fprintf(f,",\"typed_owner_available\":%s,\"typed_owner_class\":\"%s\",\"shape_parameter_names_verified\":%s,\"shape_parameters\":",typedShape.available?"true":"false",typedShape.ownerClass,typedShape.parameterNamesVerified?"true":"false");
 if(typedShape.available&&typedShape.parameterNamesVerified)fprintf(f,"{\"x\":%.9g,\"y\":%.9g,\"w\":%.9g}",typedShape.x,typedShape.y,typedShape.w);else fputs("null",f);
 bool profile=ccCurveCommandBinary(host);
 const char* model=nullptr;const char* formula=nullptr;
 if(profile&&typedShape.available){
  if(typedShape.interpolatorVtable==(uintptr_t)host+0x6668380){model="mathematical_linear";formula="left+(right-left)*(t-left_time)/(right_time-left_time); equal times return left";}
  else if(typedShape.interpolatorVtable==(uintptr_t)host+0x66683c0){model="endpoint_hold";formula="t<right_time ? left : right";}
  else if(typedShape.parameterNamesVerified&&!strcmp(typedShape.ownerClass,"MParamEventCurveRationalBezier")){model="rational_bezier_owner";}
 }
 fprintf(f,",\"native_curve_binary_profile_verified\":%s,\"native_interpolation_model_known\":%s,\"native_interpolation_model\":",profile?"true":"false",model?"true":"false");
 if(model)fprintf(f,"\"%s\"",model);else fputs("null",f);
 fputs(",\"native_interpolation_formula\":",f);if(formula)fprintf(f,"\"%s\"",formula);else fputs("null",f);
 fputs(",\"native_model_is_editor_menu_enum\":false,\"bezier_editor_coordinate_units_known\":false",f);
 fprintf(f,",\"curve_type\":null,\"editor_curve_type_verified\":false,\"aggregate_setter_verified\":false,\"native_undo_verified\":false}");cleanup();
}
