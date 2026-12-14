#include "bridge-collection-ceiling.hpp"
// Fresh mixer-owned channel resolution; no implicit first channel or name lookup.
static void inspectChannelOwnedAutomation(FILE*f,void*channels,const char*arg){
 if(!channels||!arg||strncmp(arg,"track_id=",9)){controlError(f,"explicit_channel_automation_handle_required");return;}
 const char*start=arg+9;const char*dash=strchr(start,'-');const char*symbol=dash?strstr(dash+1,":symbol="):nullptr;
 unsigned long long epoch=0,serial=0;
 if(!dash||!symbol||!pluginWireUInt(start,dash,16,~0ull,&epoch)||!epoch||!pluginWireUInt(dash+1,symbol,10,0xffffffffull,&serial)||!serial){controlError(f,"invalid_channel_automation_handle");return;}
 const char*formal=symbol+8;if(strcmp(formal,"Volume")&&strcmp(formal,"Level")){controlError(f,"unsupported_formal_automation_symbol");return;}
 if(epoch!=(controlEpoch?controlEpoch:(controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId()))){controlError(f,"stale_session_epoch");return;}
 using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
 int n=slot<Count>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
 BridgeUnknown*target=nullptr;
 for(int i=0;i<n;++i){auto node=(BridgeUnknown*)slot<Child>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h>=0&&channelHandles[h].serial==serial)target=node;}
 if(!target){controlError(f,"track_no_longer_present");return;}
 BridgeUnknown*owner=nullptr;if(target->query(automationOwnerAccessIID,(void**)&owner)!=OK||!owner){if(owner)owner->release();controlError(f,"channel_automation_owner_interface_unavailable");return;}
 inspectAutomationNativeOwnerExistingV3(f,owner,formal);owner->release();
}
