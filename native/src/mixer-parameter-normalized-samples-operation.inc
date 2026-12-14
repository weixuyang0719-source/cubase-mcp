#pragma once
#include <chrono>
// Include after mixer_automation_binding_operation_candidate.inc.
#include "mixer-parameter-normalized-samples-core.hpp"
struct MixerNormalizedSamplesRequest{MixerAutomationBindingRequest binding;std::vector<double>values;};
static bool mixerNormalizedSamplesParse(const char*op,MixerNormalizedSamplesRequest&out){
 const char*prefix="inspect_mixer_parameter_normalized_samples:";
 if(!op||strncmp(op,prefix,strlen(prefix))||strlen(op)>1024)return false;
 const char*body=op+strlen(prefix);const char*split=strstr(body,":normalized_values=");
 if(!split||split==body||strstr(split+1,":normalized_values="))return false;
 std::string head(body,split);std::string wire="inspect_mixer_automation_parameter_bindings:"+head+":offset=0:limit=1";
 if(!mixerAutomationBindingParse(wire.c_str(),out.binding,true)||!out.binding.observeIdentity)return false;
 auto&r=out.binding;char canonical[256];snprintf(canonical,sizeof(canonical),"%llx-%u:section=%s:slot=%d:child=%d:parameter_id=%u",r.target.epoch,r.target.serial,mixerParameterSection(r),r.target.slot,r.target.child,r.parameterID);
 if(head!=canonical)return false;
 const char*at=split+strlen(":normalized_values=");
 while(*at){
  const char*end=strchr(at,',');if(!end)end=at+strlen(at);
  if(end-at!=16||out.values.size()>=4)return false;
  for(const char*p=at;p<end;++p)if(!(*p>='0'&&*p<='9')&&!(*p>='a'&&*p<='f'))return false;
  unsigned long long bits=0;if(!pluginWireUInt(at,end,16,~0ull,&bits))return false;
  double value=0;memcpy(&value,&bits,8);if(!std::isfinite(value)||value<0||value>1)return false;out.values.push_back(value);
  if(!*end)break;at=end+1;if(!*at)return false;
 }
 return !out.values.empty();
}

static bool mixerNormalizedSamplesFindInfo(void*ctrl,uint32_t id,ControllerParameterInfo&out,const char**error,unsigned*callbacks){++*callbacks;int count=slot<int32_t(*)(void*)>(ctrl,8)(ctrl);if(count<0||count>65536){if(error)*error="strip_parameter_count_invalid";return false;}int matches=0;for(int i=0;i<count;++i){ControllerParameterInfo info={};++*callbacks;if(slot<Result(*)(void*,int32_t,ControllerParameterInfo*)>(ctrl,9)(ctrl,i,&info)!=OK){if(error)*error="strip_parameter_info_unavailable";return false;}if(info.id==id){out=info;++matches;}}if(matches!=1){if(error)*error=matches?"strip_parameter_id_ambiguous":"strip_parameter_id_unknown";return false;}return true;}

static void mixerNormalizedSamplesFingerprint(FILE*f,const ControllerParameterInfo&info){
 fputc('"',f);auto bytes=[&](const void*address,size_t n){auto p=(const unsigned char*)address;for(size_t i=0;i<n;++i)fprintf(f,"%02x",p[i]);};
 bytes(&info.id,sizeof(info.id));bytes(info.title,sizeof(info.title));bytes(info.shortTitle,sizeof(info.shortTitle));bytes(info.units,sizeof(info.units));bytes(&info.stepCount,sizeof(info.stepCount));bytes(&info.defaultNormalizedValue,sizeof(info.defaultNormalizedValue));bytes(&info.unitId,sizeof(info.unitId));bytes(&info.flags,sizeof(info.flags));fputc('"',f);
}
static void mixerNormalizedSamplesOperation(FILE*f,void*channels,const char*op,bool profileVerified,bool guiLease){
 auto started=std::chrono::steady_clock::now();unsigned formatterCallbacks=0,plainCallbacks=0,metadataCallbacks=0,currentCallbacks=0;
 auto elapsed=[&](){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();};
 auto counts=[&](){fprintf(f,",\"formatter_callback_count\":%u,\"plain_callback_count\":%u,\"metadata_callback_count\":%u,\"current_value_callback_count\":%u,\"controller_sdk_callback_count\":%u,\"elapsed_ms\":%.6f",formatterCallbacks,plainCallbacks,metadataCallbacks,currentCallbacks,formatterCallbacks+plainCallbacks+metadataCallbacks+currentCallbacks,elapsed());};
 auto reject=[&](const char*e){fputs("\"ok\":false,\"error\":",f);jsonString(f,e);counts();fputc('}',f);};
 MixerNormalizedSamplesRequest request;
 if(!mixerNormalizedSamplesParse(op,request)){reject("invalid_canonical_mixer_normalized_samples_request");return;}
 if(!profileVerified||!guiLease){reject("mixer_normalized_samples_require_GUI_verified_profile");return;}
 auto root=currentProjectOwned();
 struct RootCleanup{BridgeUnknown*p;~RootCleanup(){if(p)p->release();}}rootCleanup{root};
 if(!root){reject("current_project_root_unavailable");return;}
 StripStandardTarget target;
 struct Cleanup{StripStandardTarget&t;~Cleanup(){stripStandardRelease(t);}}cleanup{target};
 const char*error=nullptr;auto&r=request.binding;
 if(!mixerAutomationBindingAcquire(channels,r,target,&error)){reject(error);return;}
 ControllerParameterInfo info={};
 if(!mixerNormalizedSamplesFindInfo(target.controller,r.parameterID,info,&error,&metadataCallbacks)){reject(error);return;}
 if(info.stepCount<0){reject("invalid_SDK_parameter_step_count");return;}
 using Value=double(*)(void*,uint32_t);using Plain=double(*)(void*,uint32_t,double);using Format=Result(*)(void*,uint32_t,double,char16_t*);
 auto read=[&](double value){return mixer_normalized_samples::read(r.parameterID,value,
  [&](uint32_t id,double n){++plainCallbacks;return slot<Plain>(target.controller,12)(target.controller,id,n);},
  [&](uint32_t id,double n,char16_t*out){++formatterCallbacks;return slot<Format>(target.controller,10)(target.controller,id,n,out);});};
 ++currentCallbacks;double before=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 std::vector<mixer_normalized_samples::Row>rows;bool valid=true,repeat=true;
 for(double n:request.values){rows.push_back(read(n));valid=valid&&rows.back().ok;}
 for(size_t i=0;i<rows.size();++i){auto again=read(request.values[i]);repeat=mixer_normalized_samples::same(rows[i],again)&&repeat;}
 ControllerParameterInfo afterInfo={};bool metadata=mixerNormalizedSamplesFindInfo(target.controller,r.parameterID,afterInfo,&error,&metadataCallbacks)&&stripStandardInfoEqual(info,afterInfo);
 ++currentCallbacks;double after=slot<Value>(target.controller,14)(target.controller,r.parameterID);
 bool current=std::isfinite(before)&&std::isfinite(after)&&before>=0&&before<=1&&before==after;
 bool targetSame=mixerAutomationBindingSame(channels,r,target);
 auto afterRoot=currentProjectOwned();bool rootSame=afterRoot&&afterRoot==root;if(afterRoot)afterRoot->release();
 bool ok=valid&&repeat&&metadata&&current&&targetSame&&rootSame;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"sample_count\":%zu,\"parameter_id\":%u,\"title\":",ok?"true":"false",rows.size(),r.parameterID);controllerText(f,info.title);fputs(",\"units\":",f);controllerText(f,info.units);
 fprintf(f,",\"step_count\":%d,\"flags\":%d,\"target_unchanged\":%s,\"metadata_unchanged\":%s,\"current_value_unchanged\":%s,\"two_sample_passes_identical\":%s,\"project_root_unchanged\":%s,\"values\":[",info.stepCount,info.flags,targetSame?"true":"false",metadata?"true":"false",current?"true":"false",repeat?"true":"false",rootSame?"true":"false");
 for(size_t i=0;i<rows.size();++i){if(i)fputc(',',f);auto&row=rows[i];fprintf(f,"{\"ok\":%s,\"requested_normalized\":%.17g,\"plugin_defined_plain\":",row.ok?"true":"false",row.requested);controllerNumber(f,row.plain);fprintf(f,",\"display_result\":%d,\"display_value\":",row.formatResult);if(row.formatResult==OK)controllerText(f,row.display.data());else fputs("null",f);fputs(",\"error\":",f);jsonString(f,row.error);fputc('}',f);}
 fprintf(f,"],\"context\":{\"pid\":%u,\"project_root_token\":\"%llx\",\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"child\":%d,\"parameter_id\":%u,\"controller_identity_token\":\"%llx\",\"node_identity_token\":\"%llx\",\"controller_source\":",GetCurrentProcessId(),(unsigned long long)(uintptr_t)root,r.target.epoch,r.target.serial,mixerParameterSection(r),r.target.slot,r.target.child,r.parameterID,(unsigned long long)(uintptr_t)target.controllerIdentity,(unsigned long long)(uintptr_t)target.nodeIdentity);jsonString(f,target.controllerSource);
 fputs(",\"metadata_fingerprint\":",f);mixerNormalizedSamplesFingerprint(f,info);fputs(",\"current_normalized\":",f);controllerNumber(f,before);fputc('}',f);counts();
 fputs(",\"callback_count_scope\":\"controller_SDK_only_excludes_QI_and_target_acquisition\",\"metadata_fingerprint_encoding\":\"meaningful_ParameterInfo_fields_bytehex_no_padding\",\"setter_called\":false,\"lane_created\":false,\"physical_meaning_inferred\":false,\"native_atomic_snapshot\":false,\"cross_RPC_lease\":false,\"error\":",f);
 jsonString(f,ok?nullptr:!valid?"SDK_sample_observation_failed":!repeat?"sample_formatter_or_plain_changed":!metadata?"parameter_metadata_changed":!current?"parameter_current_value_changed":!rootSame?"project_root_changed":"loaded_instance_changed");fputc('}',f);
}
