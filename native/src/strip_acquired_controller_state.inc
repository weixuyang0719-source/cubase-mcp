#pragma once
// Include after state_stream, standard target/request, options query and state probe RVA helper.
// target.controller is the result of successful official controllerIID QI, including access fallback.
struct StripAcquiredState{StripSdkStateBlob blob;Result componentQI=-1;bool componentPresent=false;};
static StripAcquiredState stripCaptureAcquiredState(BridgeUnknown*officialController){
 StripAcquiredState out;if(!officialController)return out;BridgeUnknown*component=nullptr;
 out.componentQI=officialController->query(stripComponentIID,(void**)&component);
 out.componentPresent=out.componentQI==OK&&component;
 out.blob=captureStripSdkState(out.componentPresent?component:nullptr,officialController,out.componentPresent,true);
 // Only successful QI grants ownership. Failed QI output is not released or called.
 if(out.componentPresent)component->release();return out;
}
// Core-only macro is for offline fixture; production includes the operation.
#ifndef STRIP_ACQUIRED_STATE_CORE_ONLY
static void stripAcquiredControllerStateOperation(FILE*f,void*channels,const char*op,bool guiLease){
 static const char prefix[]="inspect_strip_acquired_controller_state:";
 if(!guiLease){controlError(f,"strip_state_gui_lease_required");return;}
 if(!op||strncmp(op,prefix,sizeof(prefix)-1)||strlen(op)>768){controlError(f,"invalid_strip_acquired_state_request");return;}
 char translated[1024];sprintf_s(translated,"inspect_strip_standard_parameters:%s:offset=0:limit=1",op+sizeof(prefix)-1);
 StripStandardRequest request;if(!stripStandardParse(translated,request)||request.operation!=0){controlError(f,"invalid_strip_acquired_state_request");return;}
 StripStandardTarget target;const char*error=nullptr;if(!stripStandardAcquire(channels,request.target,target,false,&error)){controlError(f,error);return;}
 StripMenuOwnerState before,after;if(!captureStripMenuOwner(channels,request.target,before,&error)){stripStandardRelease(target);controlError(f,error);return;}
 auto result=stripCaptureAcquiredState(target.controller);
 bool unchanged=stripStandardSame(channels,request.target,target)&&captureStripMenuOwner(channels,request.target,after,&error)&&stripMenuOwnerEqual(before,after);
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"controlled_project_state_unchanged\":%s,\"controller_source\":",unchanged?"true":"false",unchanged?"true":"false");jsonString(f,target.controllerSource);
 fprintf(f,",\"official_controller_confirmed\":true,\"controller_get_state_result\":%d,\"controller_state_capture_complete\":%s,\"controller_state_bytes\":%zu,\"component_qi_on_controller_result\":%d,\"component_present\":%s,\"component_get_state_result\":%d,\"component_state_capture_complete\":%s,\"component_state_bytes\":%zu",result.blob.controllerResult,result.blob.controllerComplete?"true":"false",result.blob.controller.size(),result.componentQI,result.componentPresent?"true":"false",result.blob.componentResult,result.blob.componentComplete?"true":"false",result.blob.component.size());
 fputs(",\"controller_vtable_rva\":",f);stripStateProbeRVA(f,(uintptr_t)*(void***)target.controller);
 fputs(",\"controller_get_state_rva\":",f);stripStateProbeRVA(f,(uintptr_t)(*(void***)target.controller)[7]);
 fputs(",\"controller_set_state_rva\":",f);stripStateProbeRVA(f,(uintptr_t)(*(void***)target.controller)[6]);
 fputs(",\"controller_set_component_state_rva\":",f);stripStateProbeRVA(f,(uintptr_t)(*(void***)target.controller)[5]);
 fputs(",\"state_setters_executed\":false,\"nonempty_restore_verified\":false,\"undo_kind\":\"not_applicable\"}",f);
 releaseStripMenuOwner(before);releaseStripMenuOwner(after);stripStandardRelease(target);
}

#endif
