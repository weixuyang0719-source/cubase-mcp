#include "bridge-collection-ceiling.hpp"
// Includes after control_operations.inc, channel_parameters.inc, controller_readonly.inc,
// mixer_scope_tree.inc and section-controller-readonly-candidate.inc. No owner ref acquired here.
struct MixerSectionRequest{unsigned long long epoch,serial;int slot,offset,limit,child;};
static bool mixerSectionParse(const char* op,MixerSectionRequest* r){
 const char*prefix="inspect_mixer_section_parameters:";if(!op||!r||strlen(op)>=8192||strncmp(op,prefix,strlen(prefix)))return false;
 r->epoch=r->serial=0;r->slot=-1;r->offset=-1;r->limit=-1;r->child=-1;
 const char*p=op+strlen(prefix);const char*dash=strchr(p,'-');const char*colon=dash?strchr(dash+1,':'):nullptr;
 if(!dash||!colon||!pluginWireUInt(p,dash,16,~0ull,&r->epoch)||!r->epoch||!pluginWireUInt(dash+1,colon,10,0xffffffffull,&r->serial)||!r->serial)return false;
 unsigned seen=0;p=colon+1;
 while(*p){const char*end=strchr(p,':');if(!end)end=p+strlen(p);const char*eq=(const char*)memchr(p,'=',end-p);if(!eq)return false;unsigned flag=0;unsigned long long v=0;
  if(eq-p==7&&!strncmp(p,"section",7)){flag=1;if(end-eq-1!=6||strncmp(eq+1,"Strips",6))return false;}
  else if(eq-p==4&&!strncmp(p,"slot",4)){flag=2;if(!pluginWireUInt(eq+1,end,10,5,&v))return false;r->slot=(int)v;}
  else if(eq-p==6&&!strncmp(p,"offset",6)){flag=4;if(!pluginWireUInt(eq+1,end,10,65536,&v))return false;r->offset=(int)v;}
  else if(eq-p==5&&!strncmp(p,"limit",5)){flag=8;if(!pluginWireUInt(eq+1,end,10,32,&v)||(v!=16&&v!=32))return false;r->limit=(int)v;}
  else if(eq-p==5&&!strncmp(p,"child",5)){flag=16;if(!pluginWireUInt(eq+1,end,10,7,&v))return false;r->child=(int)v;}
  else return false;
  if(seen&flag)return false;seen|=flag;if(!*end)break;p=end+1;if(!*p)return false;
 }
 return (seen&15)==15;
}
static void inspectMixerSectionParameters(FILE*f,void*channels,const char*op){
 MixerSectionRequest r={};if(!mixerSectionParse(op,&r)){controlError(f,"invalid_mixer_section_request");return;}
 if(!controlEpoch||r.epoch!=controlEpoch){controlError(f,"stale_session_epoch");return;}
 using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
 if(!channels){controlError(f,"channels_unavailable");return;}int count=slot<Count>(channels,10)(channels);if(count<0||count>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
 void*target=nullptr;int matches=0;
 for(int i=0;i<count;++i){void*node=slot<Child>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h>=0&&channelHandles[h].serial==r.serial){target=node;++matches;}}
 if(matches!=1){controlError(f,matches?"channel_identity_ambiguous":"track_no_longer_present");return;}
 fprintf(f,"\"channel_id\":\"%llx-%llu\",\"parameters_status_rule\":\"controller_unavailable_is_named_gap_not_zero_parameters\",",r.epoch,r.serial);
 inspectMixerSectionParameterPage(f,target,"Strips",r.slot,r.offset,r.limit,r.child);
}