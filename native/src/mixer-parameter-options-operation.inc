#pragma once
#include "mixer-parameter-options-core.hpp"
struct MixerParameterOptionsRequest{MixerAutomationBindingRequest binding;int offset=0,limit=16;};
static bool mixerParameterOptionsParse(const char*op,MixerParameterOptionsRequest&out){
 const char*prefix="inspect_mixer_parameter_options:";
 if(!op||strncmp(op,prefix,strlen(prefix))||strlen(op)>768)return false;
 const char*body=op+strlen(prefix);const char*split=strstr(body,":option_offset=");if(!split||split==body)return false;
 std::string head(body,split);std::string wire="inspect_mixer_automation_parameter_bindings:"+head+":offset=0:limit=1";
 if(!mixerAutomationBindingParse(wire.c_str(),out.binding,true)||!out.binding.observeIdentity)return false;
 const char*at=split+strlen(":option_offset=");const char*end=strstr(at,":option_limit=");if(!end)return false;
 unsigned long long offset=0,limit=0;
 if(!pluginWireUInt(at,end,10,256,&offset)||!pluginWireUInt(end+strlen(":option_limit="),op+strlen(op),10,16,&limit)||!limit)return false;
 out.offset=(int)offset;out.limit=(int)limit;auto&r=out.binding;
 char canonical[384];snprintf(canonical,sizeof(canonical),"%llx-%u:section=%s:slot=%d:child=%d:parameter_id=%u:option_offset=%d:option_limit=%d",r.target.epoch,r.target.serial,mixerParameterSection(r),r.target.slot,r.target.child,r.parameterID,out.offset,out.limit);
 return !strcmp(body,canonical);
}
static void mixerParameterOptionsOperation(FILE*f,void*channels,const char*op,bool profileVerified,bool guiLease){
 MixerParameterOptionsRequest request;
 if(!mixerParameterOptionsParse(op,request)){controlError(f,"invalid_canonical_mixer_parameter_options_request");return;}
 if(!profileVerified||!guiLease){controlError(f,"mixer_parameter_options_require_GUI_verified_profile");return;}
 StripStandardTarget target;const char*error=nullptr;auto&r=request.binding;
 if(!mixerAutomationBindingAcquire(channels,r,target,&error)){controlError(f,error);return;}
 struct Cleanup{StripStandardTarget&t;~Cleanup(){stripStandardRelease(t);}}cleanup{target};
 ControllerParameterInfo info={};
 if(!stripStandardFindInfo(target.controller,r.parameterID,info,&error)){controlError(f,error);return;}
 if(info.stepCount<=0||info.stepCount>255){controlError(f,info.stepCount==0?"continuous_parameter_has_no_discrete_options":info.stepCount<0?"invalid_SDK_parameter_step_count":"discrete_option_count_exceeds_256_budget");return;}
 int total=info.stepCount+1;
 if(request.offset>=total){controlError(f,"option_offset_out_of_range");return;}
 int end=request.offset+request.limit;if(end>total)end=total;
 using Value=double(*)(void*,uint32_t);using Plain=double(*)(void*,uint32_t,double);using Format=Result(*)(void*,uint32_t,double,char16_t*);
 auto read=[&](int index){return mixer_parameter_options::read(r.parameterID,index,info.stepCount,
  [&](uint32_t id,double v){return slot<Plain>(target.controller,12)(target.controller,id,v);},
  [&](uint32_t id,double v,char16_t*out){return slot<Format>(target.controller,10)(target.controller,id,v,out);});};
 double before=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 std::vector<mixer_parameter_options::Row>rows;bool valid=true,repeat=true;
 for(int index=request.offset;index<end;++index){rows.push_back(read(index));valid=valid&&rows.back().ok;}
 for(size_t i=0;i<rows.size();++i)repeat=repeat&&mixer_parameter_options::same(rows[i],read(request.offset+(int)i));
 ControllerParameterInfo afterInfo={};bool metadata=stripStandardFindInfo(target.controller,r.parameterID,afterInfo,&error)&&stripStandardInfoEqual(info,afterInfo);
 double after=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 bool current=std::isfinite(before)&&std::isfinite(after)&&before>=0&&before<=1&&before==after;
 bool targetSame=mixerAutomationBindingSame(channels,r,target);bool ok=valid&&repeat&&metadata&&current&&targetSame;
 bool duplicates=false;for(size_t i=0;i<rows.size();++i)for(size_t j=0;j<i;++j)if(rows[i].ok&&rows[j].ok&&rows[i].display==rows[j].display)duplicates=true;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"parameter_id\":%u,\"title\":",ok?"true":"false",r.parameterID);controllerText(f,info.title);fputs(",\"units\":",f);controllerText(f,info.units);
 fprintf(f,",\"step_count\":%d,\"flags\":%d,\"option_count\":%d,\"offset\":%d,\"has_more\":%s,\"complete_option_table\":%s,\"section\":\"%s\",\"slot\":%d,\"child\":%d,\"options\":[",info.stepCount,info.flags,total,request.offset,end<total?"true":"false",ok&&request.offset==0&&end==total?"true":"false",mixerParameterSection(r),r.target.slot,r.target.child);
 for(size_t i=0;i<rows.size();++i){if(i)fputc(',',f);auto&row=rows[i];fprintf(f,"{\"ok\":%s,\"option_index\":%d,\"normalized\":",row.ok?"true":"false",row.index);controllerNumber(f,row.normalized);fputs(",\"plugin_defined_plain\":",f);controllerNumber(f,row.plain);fprintf(f,",\"display_result\":%d,\"display_value\":",row.formatResult);if(row.formatResult==OK)controllerText(f,row.display.data());else fputs("null",f);fputs(",\"error\":",f);jsonString(f,row.error);fputc('}',f);}
 fprintf(f,"],\"duplicate_labels_in_page\":%s,\"duplicate_check_scope\":\"current_page_only\",\"unique_selection_proven\":false,\"target_unchanged\":%s,\"metadata_unchanged\":%s,\"current_value_unchanged\":%s,\"two_formatter_passes_identical\":%s,\"current_normalized_before\":",duplicates?"true":"false",targetSame?"true":"false",metadata?"true":"false",current?"true":"false",repeat?"true":"false");controllerNumber(f,before);fputs(",\"current_normalized_after\":",f);controllerNumber(f,after);
 fputs(",\"normalization_source\":\"official_discrete_index_divided_by_stepCount\",\"format_source\":\"IEditController.getParamStringByValue\",\"plain_domain\":\"plugin_defined\",\"setter_called\":false,\"lane_created\":false,\"physical_meaning_inferred\":false,\"native_atomic_snapshot\":false,\"error\":",f);
 jsonString(f,ok?nullptr:!valid?"SDK_option_observation_failed":!repeat?"option_formatter_changed":!metadata?"parameter_metadata_changed":!current?"parameter_current_value_changed":"loaded_instance_changed");fputc('}',f);
}
