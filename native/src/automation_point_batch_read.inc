#include "bridge-collection-ceiling.hpp"
#include <new>
#include <unordered_map>
#include <unordered_set>
// One serialized read request, explicit fresh handles, existing V11 point reader.
// No new ABI. Include after writer and channel handle/wire helpers.
// Build 59: lifted 16-track / 1024-byte wire cap to bridge_ceiling::kMixerChannels / kWireBytes with O(1) lookup and bad_alloc guard.
struct ApbRequestV12{uint32_t pid=0;uint64_t epoch=0;std::vector<unsigned> serials;std::vector<std::string> handles;unsigned count=0;};
static const char*apbParseV12(const char*wire,ApbRequestV12&out){
 out=ApbRequestV12{};if(!wire||strlen(wire)>=bridge_ceiling::kWireBytes||strncmp(wire,"pid=",4))return "invalid_automation_batch_wire";
 auto marker=strstr(wire,":track_ids=");unsigned long long pid=0;if(!marker||marker-(wire+4)<1||marker-(wire+4)>10||!pluginWireUInt(wire+4,marker,10,UINT32_MAX,&pid)||!pid)return "invalid_automation_batch_pid";out.pid=(uint32_t)pid;
 auto start=marker+11; // length of :track_ids=
 // Correct exact marker length is 11 characters including colon.
 try{
  std::unordered_set<unsigned> seen;
  while(*start){if(out.count>=static_cast<unsigned>(bridge_ceiling::kMixerChannels))return "automation_batch_owner_capacity_exceeded";auto end=strchr(start,',');if(!end)end=start+strlen(start);auto dash=(const char*)memchr(start,'-',end-start);unsigned long long epoch=0,serial=0;
   if(!dash||dash-start<1||dash-start>16||end-(dash+1)<1||end-(dash+1)>10||!pluginWireUInt(start,dash,16,UINT64_MAX,&epoch)||!epoch||!pluginWireUInt(dash+1,end,10,UINT32_MAX,&serial)||!serial)return "invalid_automation_batch_track_id";
   if(out.count&&out.epoch!=epoch)return "automation_batch_mixed_epochs";if(!seen.insert((unsigned)serial).second)return "automation_batch_duplicate_track_id";
   out.epoch=epoch;out.serials.push_back((unsigned)serial);{char handle[40];sprintf_s(handle,"%llx-%u",epoch,(unsigned)serial);out.handles.push_back(handle);}++out.count;if(!*end)break;start=end+1;if(!*start)return "automation_batch_trailing_separator";
  }
 }catch(const std::bad_alloc&){out=ApbRequestV12{};return "automation_batch_out_of_memory";}
 return out.count?nullptr:"automation_batch_track_ids_required";
}
#ifndef APB_CURRENT_PROJECT
#define APB_CURRENT_PROJECT currentProjectOwned
#define APB_CAPTURE apxCapture
#define APB_GAIN_CONVERTER automationResolveGainConverterV5
#endif
struct ApbRowV12{ApxFrame frame;std::vector<BridgeUnknown*>held;BridgeUnknown*owner=nullptr,*target=nullptr;unsigned matches=0;bool attempted=false,contextStable=false;const char*error=nullptr;};
struct ApbLifetimeV12{BridgeUnknown*project=nullptr,*channels=nullptr;std::vector<ApbRowV12>rows;~ApbLifetimeV12(){for(auto&r:rows){apxReleaseRefs(r.held);if(r.owner)r.owner->release();}if(channels)channels->release();if(project)project->release();}};
static bool apbSameContextV12(BridgeUnknown*project,uint32_t pid){auto fresh=APB_CURRENT_PROJECT();bool same=fresh&&fresh==project&&GetCurrentProcessId()==pid;if(fresh)fresh->release();return same;}
static void inspectExistingAutomationPointsBatchV12(FILE*f,void*channels,const char*wire){
 ApbRequestV12 request;if(auto error=apbParseV12(wire,request)){controlError(f,error);return;}
 uint32_t firstPid=GetCurrentProcessId();if(request.pid!=firstPid){controlError(f,"automation_batch_expected_pid_mismatch");return;}
 if(request.epoch!=(controlEpoch?controlEpoch:(controlEpoch=(GetTickCount64()<<16)^firstPid))){controlError(f,"stale_session_epoch");return;}
 ApbLifetimeV12 held;std::unordered_map<unsigned,size_t> serialToRow;
 try{held.rows.resize(request.count);serialToRow.reserve(request.count);for(unsigned i=0;i<request.count;++i)serialToRow.emplace(request.serials[i],(size_t)i);}
 catch(const std::bad_alloc&){controlError(f,"automation_batch_out_of_memory");return;}
 held.project=APB_CURRENT_PROJECT();if(channels){held.channels=(BridgeUnknown*)channels;held.channels->addRef();}
 uintptr_t firstProject=(uintptr_t)held.project,base=(uintptr_t)GetModuleHandleW(nullptr);const char*scopeError=nullptr;int channelCount=-1;
 if(!held.project)scopeError="no_current_project";else if(!channels)scopeError="automation_batch_channels_unavailable";
 else {channelCount=slot<int32_t(*)(void*)>(channels,10)(channels);if(channelCount<0||channelCount>bridge_ceiling::kMixerChannels)scopeError="channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT;}
 if(!scopeError)for(int index=0;index<channelCount;++index){auto target=(BridgeUnknown*)slot<void*(*)(void*,int32_t)>(channels,11)(channels,index);if(!target)continue;int handle=handleFor(target);if(handle<0)continue;auto it=serialToRow.find(channelHandles[handle].serial);if(it!=serialToRow.end()){held.rows[it->second].target=target;++held.rows[it->second].matches;}}
 AutomationGainConverterV5 converter;const char*converterError=scopeError?scopeError:APB_GAIN_CONVERTER(liveBroker,base,converter);bool allComplete=!scopeError;
 for(auto&r:held.rows){if(scopeError){r.error=scopeError;allComplete=false;continue;}if(r.matches!=1){r.error=r.matches?"ambiguous_channel_handle":"track_no_longer_present";allComplete=false;continue;}
  Result q=r.target->query(automationOwnerAccessIID,(void**)&r.owner);if(q!=OK||!r.owner){if(r.owner){r.owner->release();r.owner=nullptr;}r.error="channel_automation_owner_interface_unavailable";allComplete=false;continue;}
  if(!apbSameContextV12(held.project,firstPid)){r.error="automation_batch_active_context_changed_before_owner";allComplete=false;continue;}
  r.attempted=true;bool read=APB_CAPTURE(held.project,r.owner,base,r.frame,&r.held,&r.error);r.contextStable=apbSameContextV12(held.project,firstPid);
  if(!read&&!r.error)r.error="automation_batch_owner_capture_failed";if(!r.contextStable)r.error="automation_batch_active_context_changed_during_owner";if(!r.error&&converterError)r.error=converterError;
  if(!read||!r.frame.complete||!r.contextStable||r.error)allComplete=false;
 }
 uint32_t lastPid=GetCurrentProcessId();auto after=APB_CURRENT_PROJECT();uintptr_t lastProject=(uintptr_t)after;bool same=held.project&&after==held.project&&firstPid==lastPid;if(after)after->release();
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"expected_pid\":%u,\"first_pid\":%u,\"last_pid\":%u,\"first_active_project_root\":\"%llx\",\"last_active_project_root\":\"%llx\",\"active_context_stable\":%s,\"shared_channels_token\":\"%llx\",\"channels_enumerated_once\":%s,\"channel_count\":%d,\"requested_owner_count\":%u,\"all_owners_complete\":%s,\"snapshots\":[",allComplete&&same?"true":"false",request.pid,firstPid,lastPid,(unsigned long long)firstProject,(unsigned long long)lastProject,same?"true":"false",(unsigned long long)(uintptr_t)channels,scopeError?"false":"true",channelCount,request.count,allComplete?"true":"false");
 for(unsigned i=0;i<request.count;++i){auto&r=held.rows[i];if(i)fputc(',',f);fputs("{\"track_id\":",f);jsonString(f,request.handles[i].c_str());fprintf(f,",\"ok\":%s,\"capture_attempted\":%s,\"complete\":%s,\"owner_context_stable\":%s,\"matching_channels\":%u,\"process_id\":%u,\"project_root_token\":\"%llx\",\"owner_identity_token\":\"%llx\",\"lane_generic_token\":\"%llx\",\"native_parameter_key\":%d,\"points\":",!r.error&&r.frame.complete&&r.contextStable?"true":"false",r.attempted?"true":"false",r.frame.complete?"true":"false",r.contextStable?"true":"false",r.matches,firstPid,(unsigned long long)r.frame.project,(unsigned long long)r.frame.owner,(unsigned long long)r.frame.lane,r.frame.nativeKey);apxEmitRows(f,r.frame,converterError?nullptr:&converter);fputs(",\"error\":",f);jsonString(f,r.error);fputc('}',f);}
 fputs("],\"error\":",f);jsonString(f,scopeError?scopeError:!same?"automation_batch_active_context_changed":!allComplete?"automation_batch_one_or_more_owner_snapshots_failed":nullptr);
 fputs(",\"time_unit\":\"context_scalar_unqualified\",\"global_atomic_snapshot_claimed\":false,\"native_mutation_called\":false,\"automatic_retry\":false}",f);
}
