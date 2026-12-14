#pragma once
// Existing typed selection getter only. No module load, menu preparation, or float selector setter.
#ifndef STRIP_MODULE_PARAMETER
#define STRIP_MODULE_PARAMETER parameter
#endif
#ifndef STRIP_MODULE_SUPPORTED
#define STRIP_MODULE_SUPPORTED effectTypeParameterSupported
#endif
#ifndef STRIP_MODULE_SERVICE
#define STRIP_MODULE_SERVICE pluginSelectionService
#endif
#ifndef STRIP_MODULE_GET
#define STRIP_MODULE_GET readPluginSelection
#endif
struct StripModuleSelectionRead{bool contextVerified=false,available=false,parameterFound=false,typeSupported=false,serviceAvailable=false;int childCount=-1;Result getResult=-1;NativePluginUID selected={};float raw=NAN;wchar_t actualName[128]={};bool actualNameAvailable=false;const char*status="unassessed";};
static bool stripModuleParent(void*channels,const StripStandardSelector&s,void**channel,void**module,const char**error){
 *channel=*module=nullptr;auto fail=[&](const char*e){if(error)*error=e;return false;};if(!controlEpoch||s.epoch!=controlEpoch)return fail("stale_session_epoch");if(!s.serial||s.slot<0||s.slot>5)return fail("strip_slot_out_of_bounds");
 void*ch=pluginResolveChannel(channels,s.serial);if(!ch)return fail("strip_channel_unavailable");using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);int n=slot<Count>(ch,10)(ch);if(n<0||n>512)return fail("channel_child_count_invalid");void*group=nullptr;int matches=0;
 for(int i=0;i<n;++i){void*g=slot<Child>(ch,11)(ch,i);const char*name=g?slot<Name>(g,3)(g):nullptr;if(name&&!strcmp(name,"Strips")){group=g;++matches;}}if(matches!=1)return fail("strip_group_missing_or_ambiguous");int count=slot<Count>(group,10)(group);if(count<0||count>256||s.slot>=count)return fail("strip_slot_out_of_bounds");void*m=slot<Child>(group,11)(group,s.slot);if(!m)return fail("strip_slot_unavailable");*channel=ch;*module=m;if(error)*error=nullptr;return true;
}
static StripModuleSelectionRead stripReadModuleSelection(void*channels,const StripStandardSelector&s){
 StripModuleSelectionRead out;void*channel=nullptr,*module=nullptr;const char*error=nullptr;BridgeUnknown*project=pluginCurrentProjectIdentity();if(!project){out.status="no_current_project_identity";return out;}if(!stripModuleParent(channels,s,&channel,&module,&error)){project->release();out.status=error;return out;}
 BridgeUnknown*identity=pluginStandardIdentity((BridgeUnknown*)module);if(!identity){project->release();out.status="strip_module_parent_identity_unavailable";return out;}
 out.childCount=slot<int32_t(*)(void*)>(module,10)(module);if(out.childCount<0||out.childCount>512){out.status="strip_module_child_count_invalid";identity->release();project->release();return out;}
 BridgeUnknown*name=STRIP_MODULE_PARAMETER(module,"actualName");if(name){int32_t length=128;slot<void(*)(void*,wchar_t*,int32_t*)>(name,17)(name,out.actualName,&length);out.actualName[127]=0;out.actualNameAvailable=true;name->release();}
 BridgeUnknown*p=STRIP_MODULE_PARAMETER(module,"effectType");out.parameterFound=p!=nullptr;if(p){out.raw=slot<float(*)(void*)>(p,28)(p);out.typeSupported=STRIP_MODULE_SUPPORTED(p);if(out.typeSupported){BridgeUnknown*service=STRIP_MODULE_SERVICE();out.serviceAvailable=service!=nullptr;if(service){out.getResult=STRIP_MODULE_GET(service,p,&out.selected);service->release();}}p->release();}
 void*freshChannel=nullptr,*freshModule=nullptr;bool same=pluginSameProject(project)&&stripModuleParent(channels,s,&freshChannel,&freshModule,&error)&&freshChannel==channel;BridgeUnknown*fresh=same?pluginStandardIdentity((BridgeUnknown*)freshModule):nullptr;same=same&&fresh==identity;if(fresh)fresh->release();identity->release();project->release();
 if(!same){out.status="strip_module_changed_during_read";return out;}out.contextVerified=true;out.available=out.getResult==OK&&!pluginUIDZero(out.selected);out.status=out.available?"current_selection_read_only_options_pending":!out.parameterFound?"effect_type_parameter_unavailable":!out.typeSupported?"effect_type_abi_unsupported":!out.serviceAvailable?"selection_service_unavailable":out.getResult==1&&pluginUIDZero(out.selected)?"empty_selection_confirmed_options_pending":"current_selection_unverified";return out;
}
static void inspectStripModuleSelection(FILE*f,void*channels,const StripStandardSelector&s){auto r=stripReadModuleSelection(channels,s);fprintf(f,"\"ok\":%s,\"read_only\":true,\"section\":\"Strips\",\"slot\":%d,\"child_count\":%d,\"current_selection_available\":%s,\"effect_type_parameter_found\":%s,\"effect_type_abi_supported\":%s,\"selection_service_available\":%s,\"get_result\":%d,\"effect_type_raw_diagnostic\":",r.contextVerified?"true":"false",s.slot,r.childCount,r.available?"true":"false",r.parameterFound?"true":"false",r.typeSupported?"true":"false",r.serviceAvailable?"true":"false",r.getResult);controllerNumber(f,r.raw);fputs(",\"actual_name\":",f);if(r.actualNameAvailable){fputc('"',f);for(int i=0;i<127&&r.actualName[i];++i)fprintf(f,"\\u%04x",(unsigned)r.actualName[i]);fputc('"',f);}else fputs("null",f);fputs(",\"selected_class_id\":",f);if(r.available){static const int order[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};fputc('"',f);for(int i=0;i<16;++i)fprintf(f,"%02X",r.selected.bytes[order[i]]);fputc('"',f);}else fputs("null",f);fputs(",\"status\":",f);jsonString(f,r.status);fputs(",\"legal_options_available\":false,\"module_load_available\":false,\"undo_kind\":\"not_applicable\"}",f);}

static void stripModuleSelectionOperation(FILE*f,void*channels,const char*op){static const char prefix[]="inspect_strip_module_selection:";if(!op||strncmp(op,prefix,sizeof(prefix)-1)||strlen(op)>768){controlError(f,"invalid_strip_module_selection_request");return;}char translated[1024];sprintf_s(translated,"inspect_strip_standard_parameters:%s:child=0:offset=0:limit=1",op+sizeof(prefix)-1);StripStandardRequest request;if(!stripStandardParse(translated,request)||request.operation!=0){controlError(f,"invalid_strip_module_selection_request");return;}inspectStripModuleSelection(f,channels,request.target);}
