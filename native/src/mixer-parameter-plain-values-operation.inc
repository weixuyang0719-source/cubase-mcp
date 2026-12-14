#pragma once
// Include after mixer_automation_binding_operation_candidate.inc.
#include "mixer-parameter-plain-values-core.hpp"
struct MixerPlainValuesRequest{MixerAutomationBindingRequest binding;std::vector<double>values;};
static bool mixerPlainValuesParse(const char*op,MixerPlainValuesRequest&out){
 const char*prefix="inspect_mixer_parameter_plain_values:";
 if(!op||strncmp(op,prefix,strlen(prefix))||strlen(op)>1024)return false;
 const char*body=op+strlen(prefix);const char*split=strstr(body,":plain_values=");
 if(!split||split==body||strstr(split+1,":plain_values="))return false;
 std::string head(body,split);std::string wire="inspect_mixer_automation_parameter_bindings:"+head+":offset=0:limit=1";
 if(!mixerAutomationBindingParse(wire.c_str(),out.binding,true)||!out.binding.observeIdentity)return false;
 auto&r=out.binding;char canonical[256];snprintf(canonical,sizeof(canonical),"%llx-%u:section=%s:slot=%d:child=%d:parameter_id=%u",r.target.epoch,r.target.serial,mixerParameterSection(r),r.target.slot,r.target.child,r.parameterID);
 if(head!=canonical)return false;
 const char*at=split+strlen(":plain_values=");
 while(*at){
  const char*end=strchr(at,',');if(!end)end=at+strlen(at);
  if(end-at!=16||out.values.size()>=16)return false;
  for(const char*p=at;p<end;++p)if(!(*p>='0'&&*p<='9')&&!(*p>='a'&&*p<='f'))return false;
  unsigned long long bits=0;if(!pluginWireUInt(at,end,16,~0ull,&bits))return false;
  double value=0;memcpy(&value,&bits,8);if(!std::isfinite(value))return false;out.values.push_back(value);
  if(!*end)break;at=end+1;if(!*at)return false;
 }
 return !out.values.empty();
}
static void mixerPlainValuesOperation(FILE*f,void*channels,const char*op,bool profileVerified,bool guiLease){
 MixerPlainValuesRequest request;
 if(!mixerPlainValuesParse(op,request)){controlError(f,"invalid_canonical_mixer_plain_values_request");return;}
 if(!profileVerified||!guiLease){controlError(f,"mixer_plain_values_require_GUI_verified_profile");return;}
 StripStandardTarget target;const char*error=nullptr;auto&r=request.binding;
 if(!mixerAutomationBindingAcquire(channels,r,target,&error)){controlError(f,error);return;}
 struct Cleanup{StripStandardTarget&t;~Cleanup(){stripStandardRelease(t);}}cleanup{target};
 ControllerParameterInfo info={};
 if(!stripStandardFindInfo(target.controller,r.parameterID,info,&error)){controlError(f,error);return;}
 if(info.stepCount<0){controlError(f,"invalid_SDK_parameter_step_count");return;}
 using Value=double(*)(void*,uint32_t);using Convert=double(*)(void*,uint32_t,double);using Format=Result(*)(void*,uint32_t,double,char16_t*);
 auto convert=[&](double value){return mixer_plain_values::convert(r.parameterID,value,
  [&](uint32_t id,double v){return slot<Convert>(target.controller,13)(target.controller,id,v);},
  [&](uint32_t id,double v){return slot<Convert>(target.controller,12)(target.controller,id,v);},
  [&](uint32_t id,double v,char16_t*out){return slot<Format>(target.controller,10)(target.controller,id,v,out);});};
 double before=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 std::vector<mixer_plain_values::Row>rows;bool valid=true,repeat=true;
 for(double value:request.values){rows.push_back(convert(value));valid=valid&&rows.back().ok;}
 for(size_t i=0;i<rows.size();++i)repeat=repeat&&mixer_plain_values::same(rows[i],convert(request.values[i]));
 ControllerParameterInfo afterInfo={};bool metadata=stripStandardFindInfo(target.controller,r.parameterID,afterInfo,&error)&&stripStandardInfoEqual(info,afterInfo);
 double after=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 bool current=std::isfinite(before)&&std::isfinite(after)&&before>=0&&before<=1&&before==after;
 bool targetSame=mixerAutomationBindingSame(channels,r,target);bool ok=valid&&repeat&&metadata&&current&&targetSame;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"conversion_only\":true,\"parameter_id\":%u,\"title\":",ok?"true":"false",r.parameterID);controllerText(f,info.title);
 fputs(",\"units\":",f);controllerText(f,info.units);
 fprintf(f,",\"step_count\":%d,\"flags\":%d,\"section\":\"%s\",\"slot\":%d,\"child\":%d,\"controller_source\":",info.stepCount,info.flags,mixerParameterSection(r),r.target.slot,r.target.child);jsonString(f,target.controllerSource);
 fputs(",\"current_normalized_before\":",f);controllerNumber(f,before);fputs(",\"current_normalized_after\":",f);controllerNumber(f,after);
 fprintf(f,",\"target_unchanged\":%s,\"metadata_unchanged\":%s,\"current_value_unchanged\":%s,\"two_conversion_passes_identical\":%s,\"values\":[",targetSame?"true":"false",metadata?"true":"false",current?"true":"false",repeat?"true":"false");
 for(size_t i=0;i<rows.size();++i){if(i)fputc(',',f);auto&row=rows[i];fprintf(f,"{\"ok\":%s,\"requested_plain\":%.17g,\"mapped_normalized\":",row.ok?"true":"false",row.requested);controllerNumber(f,row.normalized);fputs(",\"roundtrip_plain\":",f);controllerNumber(f,row.roundtrip);fputs(",\"roundtrip_plain_delta\":",f);controllerNumber(f,row.roundtrip-row.requested);fprintf(f,",\"display_result\":%d,\"display_value\":",row.formatResult);if(row.formatResult==OK)controllerText(f,row.display.data());else fputs("null",f);fputs(",\"error\":",f);jsonString(f,row.error);fputc('}',f);}
 fputs("],\"normalization_source\":\"IEditController.plainParamToNormalized\",\"reverse_source\":\"IEditController.normalizedParamToPlain\",\"format_source\":\"IEditController.getParamStringByValue\",\"plain_domain\":\"plugin_defined_not_inferred_from_parameter_name\",\"step_quantization_added\":false,\"roundtrip_tolerance_assumed\":false,\"setter_called\":false,\"lane_created\":false,\"writer_acceptance_verified\":false,\"native_atomic_snapshot\":false,\"error\":",f);
 jsonString(f,ok?nullptr:!valid?"SDK_conversion_or_format_unavailable":!repeat?"conversion_changed_during_observation":!metadata?"parameter_metadata_changed":!current?"parameter_current_value_changed":"loaded_instance_changed");fputc('}',f);
}
