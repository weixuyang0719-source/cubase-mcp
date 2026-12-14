#pragma once
#include "note-expression-sdk-values-core.hpp"
#include "bridge-collection-ceiling.hpp"
#include <string>
#include <unordered_set>
#include "plugin-interface-code-lease.hpp"
namespace note_expression_sdk_values {
struct Target{
 bridge_lifetime::InterfaceCodeLease controllerCode,neCode;StripStandardTarget sdk;BridgeUnknown*project=nullptr,*ne=nullptr;StripStandardSelector selector;const char*error=nullptr;uintptr_t root=0;
 ~Target(){if(ne)ne->release();ne=nullptr;stripStandardRelease(sdk);if(project)project->release();project=nullptr;}
 bool acquire(void*channels,unsigned pid,uintptr_t expected,unsigned long long epoch,unsigned serial){
  if(pid!=GetCurrentProcessId()||!expected){error="fresh_PID_root_required";return false;}root=expected;project=currentProjectOwned();if(!project||(uintptr_t)project!=root){error="current_project_root_mismatch";return false;}
  selector.epoch=epoch;selector.serial=serial;selector.slot=0;selector.child=0;if(!mixerInstrumentParameterAcquire(channels,selector,sdk,&error))return false;
  if(!controllerCode.acquire(sdk.controller)){error="controller_code_lease_unavailable";return false;}
  Result qi=sdk.controller->query(note_expression_sdk::iid,(void**)&ne);if(qi!=OK||!ne){error="official_INoteExpressionController_unsupported";return false;}
  if(!neCode.acquire(ne)){error="NE_controller_code_lease_unavailable";return false;}
  auto*identity=pluginStandardIdentity(ne);bool owner=identity&&identity==sdk.controllerIdentity;if(identity)identity->release();if(!owner){error="official_NE_and_EditController_owner_identity_mismatch";return false;}return true;
 }
 bool current(void*channels){StripStandardTarget fresh;const char*why=nullptr;bool same=mixerInstrumentParameterAcquire(channels,selector,fresh,&why)&&fresh.project==sdk.project&&fresh.nodeIdentity==sdk.nodeIdentity&&fresh.controllerIdentity==sdk.controllerIdentity;stripStandardRelease(fresh);auto*p=currentProjectOwned();bool match=p==project&&(uintptr_t)p==root;if(p)p->release();return same&&match;}
};
static bool decodeText(const char*s,std::array<char16_t,128>&out){size_t n=strlen(s);if(!n||n%4||n>127*4)return false;for(size_t i=0;i<n/4;++i){unsigned v=0;for(int j=0;j<4;++j){char c=s[i*4+j];int d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;if(d<0)return false;v=v*16+(unsigned)d;}if(!v)return false;out[i]=(char16_t)v;}for(size_t i=0;i<n/4;++i){auto c=out[i];if(c>=0xd800&&c<=0xdbff){if(++i>=n/4||out[i]<0xdc00||out[i]>0xdfff)return false;}else if(c>=0xdc00&&c<=0xdfff)return false;}return true;}
static bool parseRequest(const char*op,unsigned&pid,uintptr_t&root,unsigned long long&epoch,unsigned&serial,int&bus,int&channel,bool&parse,std::vector<Request>&rows){
 // Build 46 (caps): was 2600 characters, a 2200-byte body and 4 rows. The value list is now walked by pointer and
 // held in std::string; any row count up to kRequestItems (refused by name above that, see run()).
 unsigned long long project=0;char action[8]{};int used=0;
 if(!op||sscanf(op,"inspect_instrument_note_expression_values:expected_pid=%u:expected_root=%llx:epoch=%llx:serial=%u:bus_index=%d:channel=%d:action=%7[^:]:values=%n",&pid,&project,&epoch,&serial,&bus,&channel,action,&used)!=7||!used||!op[used]||strchr(op+used,':')||!project||!epoch||!serial||bus<0||bus>63||channel<0||channel>15)return false;
 parse=!strcmp(action,"parse");if(!parse&&strcmp(action,"format"))return false;root=(uintptr_t)project;char prefix[300]{};sprintf_s(prefix,"inspect_instrument_note_expression_values:expected_pid=%u:expected_root=%llx:epoch=%llx:serial=%u:bus_index=%d:channel=%d:action=%s:values=",pid,project,epoch,serial,bus,channel,action);std::string canonical=prefix;
 std::string body(op+used);size_t at=0;
 while(at<body.size()){if(rows.size()>=bridge_ceiling::kRequestItems)return false;size_t next=body.find(';',at);const bool last=next==std::string::npos;std::string item=body.substr(at,last?std::string::npos:next-at);
  if(item.empty()||item.size()>520)return false;   // one row: index,type,value (value <= 509 characters, the per-row form below)
  Request r;char value[510]{};int n=0;if(sscanf(item.c_str(),"%d,%u,%509s%n",&r.index,&r.type,value,&n)!=3||!n||item[n]||r.index<0||r.index>=4096||r.type==0xffffffffu)return false;
  if(parse){if(!decodeText(value,r.text))return false;}else{if(strlen(value)!=16)return false;for(char c:std::string(value))if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;unsigned long long bits=0;sscanf(value,"%llx",&bits);memcpy(&r.normalized,&bits,8);if(!std::isfinite(r.normalized)||r.normalized<0||r.normalized>1)return false;}
  char fixed[550]{};sprintf_s(fixed,"%d,%u,%s",r.index,r.type,value);if(!rows.empty())canonical+=';';canonical+=fixed;rows.push_back(r);
  if(last)break;if(next+1>=body.size())return false;at=next+1;
 }return !rows.empty()&&canonical==op;
}
static void run(FILE*f,void*channels,const char*op,bool profile,bool gui){unsigned pid=0,serial=0;uintptr_t root=0;unsigned long long epoch=0;int bus=0,channel=0;bool parse=false;std::vector<Request>requests;
 if(!parseRequest(op,pid,root,epoch,serial,bus,channel,parse,requests)||!profile||!gui){controlError(f,"canonical_bounded_Instrument_NE_value_UI_request_required");return;}
 Target target;if(!target.acquire(channels,pid,root,epoch,serial)){controlError(f,target.error);return;}
 using Count=int32_t(*)(void*,int32_t,int16_t);using Info=Result(*)(void*,int32_t,int16_t,int32_t,note_expression_sdk::TypeInfo&);using Parse=Result(*)(void*,int32_t,int16_t,uint32_t,const char16_t*,double&);using Format=Result(*)(void*,int32_t,int16_t,uint32_t,double,char16_t*);
 std::vector<note_expression_sdk::TypeInfo>infos;std::vector<Value>values;unsigned callbacks=0;bool complete=true,repeated=true;const char*error=nullptr;ULONGLONG started=GetTickCount64();
 for(auto&r:requests){auto page=note_expression_sdk::read(bus,channel,r.index,1,[&](int b,int16_t c){return slot<Count>(target.ne,3)(target.ne,b,c);},[&](int b,int16_t c,int i,auto&info){return slot<Info>(target.ne,4)(target.ne,b,c,i,info);});callbacks+=page.callbacks;if(!page.complete||page.rows.size()!=1||page.rows[0].info.typeId!=r.type){complete=false;error="exact_current_sdk_index_type_descriptor_required";break;}infos.push_back(page.rows[0].info);}
 auto convert=[&](const Request&r,const note_expression_sdk::TypeInfo&i){return note_expression_sdk_values::convert(parse,r,i,[&](uint32_t id,const char16_t*s,double&v){return slot<Parse>(target.ne,6)(target.ne,bus,(int16_t)channel,id,s,v);},[&](uint32_t id,double v,char16_t*s){return slot<Format>(target.ne,5)(target.ne,bus,(int16_t)channel,id,v,s);},callbacks);};
 if(complete){for(size_t i=0;i<requests.size();++i)values.push_back(convert(requests[i],infos[i]));for(size_t i=0;i<requests.size();++i)repeated=repeated&&same(values[i],convert(requests[i],infos[i]));}
 // Re-read selected metadata after conversion; do not claim an unchanged descriptor from a pre-read only.
 if(complete)for(size_t i=0;i<requests.size();++i){note_expression_sdk::TypeInfo after{};++callbacks;if(slot<Info>(target.ne,4)(target.ne,bus,(int16_t)channel,requests[i].index,after)!=OK||!note_expression_sdk::equal(after,infos[i])){complete=false;error="SDK_type_descriptor_changed_after_conversion";}}
 bool current=target.current(channels);bool all=complete&&repeated&&current;for(auto&v:values)all=all&&v.ok;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"action\":\"%s\",\"project_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"bus_index\":%d,\"channel\":%d,\"controller_identity\":\"%llx\",\"instance_identity\":\"%llx\",\"SDK_callback_count\":%u,\"elapsed_ms\":%llu,\"values\":[",all?"true":"false",parse?"parse":"format",(unsigned long long)root,epoch,serial,bus,channel,(unsigned long long)(uintptr_t)target.sdk.controllerIdentity,(unsigned long long)(uintptr_t)target.sdk.nodeIdentity,callbacks,GetTickCount64()-started);
 for(size_t j=0;j<values.size();++j){auto&r=requests[j];auto&v=values[j];auto&i=infos[j];if(j)fputc(',',f);fprintf(f,"{\"sdk_index\":%d,\"sdk_type_id\":%u,\"title\":",r.index,r.type);controllerText(f,i.title);fputs(",\"units\":",f);controllerText(f,i.units);fprintf(f,",\"step_count\":%d,\"flags_raw\":%d,\"minimum_normalized\":%.17g,\"maximum_normalized\":%.17g,\"requested_display\":",i.valueDesc.stepCount,i.flags,i.valueDesc.minimum,i.valueDesc.maximum);if(parse)controllerText(f,r.text.data());else fputs("null",f);fputs(",\"requested_normalized\":",f);if(!parse)controllerNumber(f,r.normalized);else fputs("null",f);fprintf(f,",\"parse_result\":%d,\"format_result\":%d,\"parser_called\":%s,\"formatter_called\":%s,\"parser_accepted\":%s,\"within_declared_range\":%s,\"normalized\":",v.parseResult,v.formatResult,v.parseCalled?"true":"false",v.formatCalled?"true":"false",parse?v.accepted?"true":"false":"null",v.accepted&&std::isfinite(v.normalized)?v.within?"true":"false":"null");if(v.accepted&&std::isfinite(v.normalized))controllerNumber(f,v.normalized);else fputs("null",f);fputs(",\"display_value\":",f);if(v.formatResult==OK&&note_expression_sdk::text(v.display.data()))controllerText(f,v.display.data());else fputs("null",f);fprintf(f,",\"canonical_display_matches_requested\":%s,\"ok\":%s,\"error\":",parse&&v.formatCalled&&v.formatResult==OK?textSame(r.text.data(),v.display.data())?"true":"false":"null",v.ok?"true":"false");jsonString(f,v.error);fputc('}',f);}
 fprintf(f,"],\"metadata_stable\":%s,\"repeated_conversion_identical\":%s,\"target_and_root_unchanged\":%s,\"native_storage_type_join_proven\":false,\"ordinary_ParamID_getter_called\":false,\"setter_called\":false,\"physical_meaning_inferred\":false,\"error\":",complete?"true":"false",repeated?"true":"false",current?"true":"false");jsonString(f,all?nullptr:error?error:!repeated?"SDK_conversion_changed":!current?"Instrument_instance_or_project_changed":"one_or_more_SDK_values_refused_or_out_of_range");fputc('}',f);
}
}
