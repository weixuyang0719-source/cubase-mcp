#include "bridge-collection-ceiling.hpp"
#include "automation-key-name-json.hpp"
// Original read-only explicit fresh-channel key index. Requires V3 owner IID/profile helpers.
static bool automationKeyReadWideV8(const wchar_t*source,char*out,size_t capacity){
 static_assert(sizeof(wchar_t)==2,"formal names are UTF16");if(!source||!out||capacity<2)return false;
 wchar_t copy[128]={};bool ended=false;for(unsigned i=0;i<128;++i){if(!readableNative(source+i,2))return false;memcpy(copy+i,source+i,2);if(!copy[i]){ended=true;break;}}
 return ended&&WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,copy,-1,out,(int)capacity,nullptr,nullptr)>0;
}
static bool automationKeyReadIdentifierV8(const char*source,char*out,size_t capacity){
 if(!source||!out||capacity<2)return false;for(size_t i=0;i<capacity;++i){if(!readableNative(source+i,1))return false;memcpy(out+i,source+i,1);if(!out[i])return true;}return false;
}
struct AutomationKeyRowV8{int key=-1;bool nameRead=false;char name[512]={};};
static void inspectFreshChannelAutomationKeysV8(FILE*f,BridgeUnknown*owner){
 if(!owner||!automationLaneProfileVerified()){controlError(f,"unsupported_channel_automation_key_context");return;}
 uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr),vt=0,methods[4]={};const int slots[]={5,6,7,12};const uintptr_t expected[]={0x33154b0,0x3563fa0,0x3319600,0x33197e0};
 if(readableNative(owner,8))memcpy(&vt,(const void*)owner/* vtable word */,8);bool match[4]={};for(int i=0;i<4;++i){if(vt&&readableNative((void*)(vt+slots[i]*8),8))memcpy(methods+i,(void*)(vt+slots[i]*8),8);match[i]=methods[i]==base+expected[i];}
 BridgeUnknown*canonical=nullptr;Result identityResult=owner->query(unknownID,(void**)&canonical);
 bool profile=match[0]&&match[1]&&match[2];int count=-1;if(match[0])count=slot<int(*)(void*)>(owner,5)(owner);
 bool bounded=count>=0&&count<=4096,enumerated=profile&&bounded;constexpr int cap=256;AutomationKeyRowV8 rows[cap];int emitted=enumerated?(count<cap?count:cap):0;
 int invalidKeys=0,nameFailures=0,duplicateKeys=0,duplicateNames=0,volume=0,level=0;
 for(int i=0;i<emitted;++i){auto&r=rows[i];r.key=slot<int(*)(void*,int)>(owner,6)(owner,i);if(r.key<0){++invalidKeys;continue;}
  // Copy borrowed UTF16 result before invoking the next native name getter.
  r.nameRead=automationKeyReadWideV8(slot<const wchar_t*(*)(void*,int)>(owner,7)(owner,r.key),r.name,sizeof(r.name));if(!r.nameRead)++nameFailures;
  if(r.nameRead&&!strcmp(r.name,"Volume"))++volume;if(r.nameRead&&!strcmp(r.name,"Level"))++level;
  for(int j=0;j<i;++j){if(rows[j].key==r.key)++duplicateKeys;if(r.nameRead&&rows[j].nameRead&&!strcmp(rows[j].name,r.name))++duplicateNames;}
 }
 char identifier[1024]={};bool identifierRead=false;if(match[3])identifierRead=automationKeyReadIdentifierV8(slot<const char*(*)(void*)>(owner,12)(owner),identifier,sizeof(identifier));
 bool truncated=enumerated&&count>cap,complete=enumerated&&!truncated&&!invalidKeys&&!nameFailures;
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"owner_interface_token\":\"%llx\",\"owner_identity_token\":\"%llx\",\"owner_identity_query_result\":%ld,\"owner_vtable_rva\":\"%llx\",\"method_profiles\":[",profile&&bounded?"true":"false",(unsigned long long)(uintptr_t)owner,(unsigned long long)(uintptr_t)canonical,(long)identityResult,(unsigned long long)(vt>=base?vt-base:0));
 for(int i=0;i<4;++i){if(i)fputc(',',f);fprintf(f,"{\"slot\":%d,\"actual_rva\":\"%llx\",\"expected_rva\":\"%llx\",\"matched\":%s}",slots[i],(unsigned long long)(methods[i]>=base?methods[i]-base:0),(unsigned long long)expected[i],match[i]?"true":"false");}
 fprintf(f,"],\"observed_parameter_count\":%d,\"count_bounded\":%s,\"enumeration_invoked\":%s,\"keys\":[",count,bounded?"true":"false",enumerated?"true":"false");
 for(int i=0;i<emitted;++i){if(i)fputc(',',f);fprintf(f,"{\"index_observation_only\":%d,\"native_key\":%d,\"name_read\":%s,\"native_name\":",i,rows[i].key,rows[i].nameRead?"true":"false");if(rows[i].nameRead)automationKeyUtf8Json(f,rows[i].name);else fputs("null",f);fputc('}',f);}
 fprintf(f,"],\"keys_emitted\":%d,\"truncated\":%s,\"keys_complete\":%s,\"invalid_key_count\":%d,\"name_read_failure_count\":%d,\"duplicate_key_pairs_in_emitted\":%d,\"duplicate_name_pairs_in_emitted\":%d,\"exact_Volume_matches_in_emitted\":%d,\"exact_Level_matches_in_emitted\":%d,\"identifier_profile_matched\":%s,\"identifier_read\":%s,\"identifier_nonempty\":%s,\"identifier\":",emitted,truncated?"true":"false",complete?"true":"false",invalidKeys,nameFailures,duplicateKeys,duplicateNames,volume,level,match[3]?"true":"false",identifierRead?"true":"false",identifierRead&&identifier[0]?"true":"false");
 if(identifierRead)jsonString(f,identifier);else fputs("null",f);fputs(",\"native_name_encoding\":\"UTF16_copied_then_UTF8\",\"identifier_encoding\":\"native_narrow\",\"unknown_profile_invoked\":false,\"lane_lookup_invoked\":false,\"create_invoked\":false,\"SDK_ParamID_join_verified\":false}",f);if(canonical)canonical->release();
}
// Wire suffix: track_id=<fresh epoch hex>-<decimal serial>. No ordinal or name addressing.
static void inspectChannelAutomationKeysV8(FILE*f,void*channels,const char*arg){
 if(!channels||!arg||strncmp(arg,"track_id=",9)){controlError(f,"explicit_channel_automation_handle_required");return;}
 const char*start=arg+9;const char*dash=strchr(start,'-');const char*end=start+strlen(start);unsigned long long epoch=0,serial=0;
 if(!dash||!pluginWireUInt(start,dash,16,~0ull,&epoch)||!epoch||!pluginWireUInt(dash+1,end,10,0xffffffffull,&serial)||!serial){controlError(f,"invalid_channel_automation_handle");return;}
 if(epoch!=(controlEpoch?controlEpoch:(controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId()))){controlError(f,"stale_session_epoch");return;}
 int n=slot<int32_t(*)(void*)>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
 BridgeUnknown*target=nullptr;int matches=0;for(int i=0;i<n;++i){auto node=(BridgeUnknown*)slot<void*(*)(void*,int32_t)>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h>=0&&channelHandles[h].serial==serial){target=node;++matches;}}
 if(matches!=1){controlError(f,matches?"ambiguous_channel_handle":"track_no_longer_present");return;}
 BridgeUnknown*owner=nullptr;Result q=target->query(automationOwnerAccessIID,(void**)&owner);if(q!=OK||!owner){if(owner)owner->release();controlError(f,"channel_automation_owner_interface_unavailable");return;}
 inspectFreshChannelAutomationKeysV8(f,owner);owner->release();
}
