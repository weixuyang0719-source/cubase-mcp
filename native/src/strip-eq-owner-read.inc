#pragma once
// Build 46 (item 1a/1c): who owns the Channel Strip EQ's parameters, read only.
//
// Static evidence (Cubase 15 exe, read only):
// - Strip modules are hosted by the normal plug-in wrapper class (vtable rva 0x6175660). The built-in Channel Strip
//   EQ uses a SUBCLASS (vtable rva 0x62603f8, right after the "EqBand%d:*" strings). It overrides about 40 slots.
//   Slot 177 (+0x588, the state-sync notification) is 0x34b11d0: it calls the base 0x2c1ff40, then only refreshes
//   the EQ display ([this+0xb30]->vt+0x50(1), then 0x34b1260 walks four band tags through vt+0x1d8 and
//   [this+0xb70]->vt+0xd8).
// - 0x34b1300 (called from slot 169, 0x34aee60) builds the display tag list at [this+0xc00]: it QIs the plug-in's
//   component [[this+0x5b0]+0x28] for IID 0x75fa470, resolves each "EqBand%d:{On,Type,Frequency,Q,Gain,Inverse}"
//   name to a parameter id through that interface's vt+0x18, and stores id+0x1069. These tags drive the EQ curve
//   display; they are not a setter.
// - perform_result:-1 in the alias reply is the StripStandardEditResult default: the alias gesture never calls
//   IComponentHandler::performEdit (component_handler_used:false). The standard strip route (set_strip_parameter)
//   does call it; deploy 19/20 measured that route inaudible too on an EQ that had already processed audio.
// This op reports, for one strip slot, every object on the path, so a live run can see which one differs between
// an inaudible write and the audible activation cycle.
#include <unordered_set>
static unsigned long long stripEqFnv(const std::vector<unsigned char>&b){unsigned long long v=14695981039346656037ULL;for(unsigned char c:b){v^=c;v*=1099511628211ULL;}return v;}
// Processor-side read-back used by set_strip_parameter (declared in strip_standard_write_wrapper.inc).
static bool stripProcessorStateHash(void*node,unsigned long long&hash,size_t&size){
 hash=0;size=0;if(!node)return false;auto r=stripCaptureProcessingComponent((BridgeUnknown*)node,true);
 if(!r.layoutVerified||!r.componentPresent||!r.blob.componentComplete)return false;hash=stripEqFnv(r.blob.component);size=r.blob.component.size();return true;
}
static void stripEqEmitRva(FILE*f,uintptr_t p){uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);if(p>=base&&p<base+0x10000000)fprintf(f,"\"%llx\"",(unsigned long long)(p-base));else if(p)fputs("\"outside_Cubase_image\"",f);else fputs("null",f);}
static void inspectStripEqOwner(FILE*f,void*channels,const char*op){
 const char*colon=op?strchr(op,':'):nullptr;if(!colon){controlError(f,"invalid_strip_eq_owner_request");return;}
 std::string wire=std::string("inspect_strip_standard_parameters")+colon;StripStandardRequest request;
 if(!stripStandardParse(wire.c_str(),request)||request.operation!=0){controlError(f,"invalid_strip_eq_owner_request");return;}
 StripStandardTarget t;const char*error=nullptr;if(!stripStandardAcquire(channels,request.target,t,false,&error)){controlError(f,error?error:"strip_target_unavailable");return;}
 uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);
 fprintf(f,"\"ok\":true,\"read_only\":true,\"section\":\"Strips\",\"slot\":%d,\"child\":%d,\"node\":\"%llx\",\"controller\":\"%llx\",\"controller_source\":",request.target.slot,request.target.child,(unsigned long long)(uintptr_t)t.node,(unsigned long long)(uintptr_t)t.controller);
 jsonString(f,t.controllerSource);
 // Component handler of the node (the IComponentHandler set_strip_parameter uses).
 BridgeUnknown*handler=nullptr;Result hq=((BridgeUnknown*)t.node)->query(componentHandlerIID,(void**)&handler);
 fprintf(f,",\"component_handler\":{\"qi_result\":%d,\"object\":",hq);if(hq==OK&&handler){fprintf(f,"\"%llx\",\"vtable_rva\":",(unsigned long long)(uintptr_t)handler);uintptr_t vt=0;stripOwnerRead((uintptr_t)handler,&vt,8);stripEqEmitRva(f,vt);uintptr_t perform=0;if(vt)stripOwnerRead(vt+4*8,&perform,8);fputs(",\"performEdit_rva\":",f);stripEqEmitRva(f,perform);}else fputs("null",f);fputc('}',f);if(handler)handler->release();
 // Processing access layout (same reads as the native state route).
 BridgeUnknown*access=nullptr;Result aq=((BridgeUnknown*)t.node)->query(controllerAccessIID,(void**)&access);uintptr_t complete=0,primary=0,processing=0,wrapper=0,borrowed=0,notification=0;bool layout=false;
 if(aq==OK&&access){layout=stripProcessingAccessLayout(access,complete);if(layout){stripOwnerRead((uintptr_t)access+0xc8,&processing,8);stripOwnerRead((uintptr_t)access+0xd0,&wrapper,8);if(processing)stripOwnerRead(processing+0x28,&borrowed,8);stripOwnerRead(complete,&primary,8);if(primary)stripOwnerRead(primary+0x588,&notification,8);}access->release();}
 const bool eqWrapper=primary==base+0x62603f8,normalWrapper=primary==base+0x6175660;
 fprintf(f,",\"plugin_wrapper\":{\"access_qi_result\":%d,\"layout_verified\":%s,\"object\":",aq,layout?"true":"false");if(complete)fprintf(f,"\"%llx\"",(unsigned long long)complete);else fputs("null",f);
 fputs(",\"vtable_rva\":",f);stripEqEmitRva(f,primary);fprintf(f,",\"class\":\"%s\",\"state_notification_rva\":",eqWrapper?"channel_strip_EQ_wrapper_0x62603f8":normalWrapper?"plugin_wrapper_0x6175660":"unknown");stripEqEmitRva(f,notification);
 fputs(",\"processing\":",f);if(processing)fprintf(f,"\"%llx\"",(unsigned long long)processing);else fputs("null",f);fputs(",\"controller_wrapper\":",f);if(wrapper)fprintf(f,"\"%llx\"",(unsigned long long)wrapper);else fputs("null",f);fputs(",\"component\":",f);if(borrowed)fprintf(f,"\"%llx\"",(unsigned long long)borrowed);else fputs("null",f);
 uintptr_t plugin=0,component5b0=0;if(eqWrapper&&complete){stripOwnerRead(complete+0x5b0,&plugin,8);if(plugin)stripOwnerRead(plugin+0x28,&component5b0,8);}
 fputs(",\"eq_plugin_at_0x5b0\":",f);if(plugin)fprintf(f,"\"%llx\"",(unsigned long long)plugin);else fputs("null",f);fputs(",\"eq_name_resolver_component\":",f);if(component5b0)fprintf(f,"\"%llx\"",(unsigned long long)component5b0);else fputs("null",f);fputc('}',f);
 // Processor state (read only: IComponent::getState into a memory stream).
 unsigned long long hash=0;size_t size=0;bool state=stripProcessorStateHash(t.node,hash,size);
 fprintf(f,",\"processor_state\":{\"captured\":%s,\"bytes\":%zu,\"fnv1a64\":\"%016llx\"}",state?"true":"false",size,hash);
 // Host channel keys (the alias route) next to the controller value of the same parameter.
 fputs(",\"host_channel_parameters\":[",f);bool first=true;const uint32_t ids[]={3,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42};
 for(uint32_t id:ids){char key[80],resolved[256]={};int depth=0;if(!stripEqAliasKey(id,key,sizeof(key)))continue;BridgeUnknown*p=STRIP_EQ_ALIAS_RESOLVE(t.channel,key,resolved,sizeof(resolved),&depth);
  if(!first)fputc(',',f);first=false;fprintf(f,"{\"key\":\"%s\",\"parameter_id\":%u,\"resolved\":%s",key,id,p?"true":"false");double ctrl=slot<double(*)(void*,uint32_t)>(t.controller,14)(t.controller,id);fputs(",\"controller_normalized\":",f);controllerNumber(f,ctrl);
  if(p){uintptr_t vt=0;stripOwnerRead((uintptr_t)p,&vt,8);float v=slot<float(*)(void*)>(p,28)(p);fprintf(f,",\"object\":\"%llx\",\"vtable_rva\":",(unsigned long long)(uintptr_t)p);stripEqEmitRva(f,vt);fprintf(f,",\"host_normalized\":%.9g,\"depth\":%d,\"agrees_with_controller\":%s",(double)v,depth,(double)v==ctrl?"true":"false");p->release();}
  fputc('}',f);}
 fputs("],\"notes\":\"perform_result -1 in set_strip_eq_alias_parameter is the default of an uncalled performEdit; the alias writes the host channel key only\"}",f);
 stripStandardRelease(t);
}
