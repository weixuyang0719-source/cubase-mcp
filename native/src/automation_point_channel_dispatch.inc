#include "bridge-collection-ceiling.hpp"
// Include after exact point writer and existing channel handle/wire helpers.
// arg is track_id=<fresh epoch>-<serial>[:wire=<strict edit wire>].
static void automationPointChannelOperation(FILE*f,uint64_t requestId,void*channels,const char*arg,bool edit){
 if(!channels||!arg||strncmp(arg,"track_id=",9)){controlError(f,"explicit_fresh_automation_channel_required");return;}
 const char*start=arg+9;const char*dash=strchr(start,'-');const char*wire=edit?strstr(start,":wire="):nullptr;const char*end=edit?wire:start+strlen(start);unsigned long long epoch=0,serial=0;
 if(!dash||!end||dash>=end||!pluginWireUInt(start,dash,16,~0ull,&epoch)||!epoch||!pluginWireUInt(dash+1,end,10,0xffffffffull,&serial)||!serial){controlError(f,"invalid_automation_channel_handle");return;}
 if(edit){ApxRequest parsed;if(auto error=apxParseWire(wire+6,parsed)){controlError(f,error);return;}if(parsed.expectedPid!=GetCurrentProcessId()){controlError(f,"automation_point_process_id_mismatch");return;}}
 if(epoch!=(controlEpoch?controlEpoch:(controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId()))){controlError(f,"stale_session_epoch");return;}
 int n=slot<int32_t(*)(void*)>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
 BridgeUnknown*target=nullptr;int matches=0;for(int i=0;i<n;++i){auto node=(BridgeUnknown*)slot<void*(*)(void*,int32_t)>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h>=0&&channelHandles[h].serial==serial){target=node;++matches;}}
 if(matches!=1){controlError(f,matches?"ambiguous_channel_handle":"track_no_longer_present");return;}
 BridgeUnknown*owner=nullptr;Result q=target->query(automationOwnerAccessIID,(void**)&owner);if(q!=OK||!owner){if(owner)owner->release();controlError(f,"channel_automation_owner_interface_unavailable");return;}
 if(edit)editExistingAutomationPoints(f,requestId,owner,wire+6);else inspectExistingAutomationPointIdentities(f,owner);owner->release();
}
