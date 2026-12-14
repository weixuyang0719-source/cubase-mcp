#include "automation1530-profile.hpp"
// Frozen candidate: project-owned automation lanes only. Never invokes a setter.
// Include after project_objects, midi_cc_census, project_history helpers.
static const UID automationLaneIID={0xbc,0x11,0xc0,0xd8,0x08,0xda,0xcc,0x49,0x88,0x41,0xc8,0x18,0x63,0xde,0x91,0x46};
static const UID automationPointFloatIID={0xdd,0x33,0x1b,0x50,0x17,0xb7,0x33,0x45,0xb7,0x93,0xe1,0x40,0x84,0x25,0x37,0x5f};
struct AutomationLanePointObservation {double contextScalar=0;float value=0;bool timeRead=false,valueRead=false;};
struct AutomationLaneObservation {uintptr_t generic=0,laneInterface=0,descriptor=0,descriptorVT=0,context=0,contextVT=0,gvt=0,lvt=0;int depth=0,pointCount=0;int path[8]={};bool knownRole=false,descriptorRead=false,pointsEnded=false;AutomationLanePointObservation points[16];};
struct AutomationLaneScan {AutomationLaneObservation lanes[16];int count=0,walked=0;bool truncated=false,cycle=false,queryFailed=false;BridgeUnknown*ancestors[9]={};};
#ifndef AUTOMATION_LANE_BASE
#define AUTOMATION_LANE_BASE() ((uintptr_t)GetModuleHandleW(nullptr))
#endif
static bool automationLaneProfileVerified(){const uintptr_t b=AUTOMATION_LANE_BASE();
 {static constexpr const auto& pin = ::compat_pins::tokens.k105;if(!readableNative((void*)(b+0x225f072),sizeof(pin))|| compat_pins::compare((void*)(b+0x225f072),pin,sizeof(pin)))return false;}
 {static constexpr const auto& pin = ::compat_pins::tokens.k106;if(!readableNative((void*)(b+0x224da90),sizeof(pin))|| compat_pins::compare((void*)(b+0x224da90),pin,sizeof(pin)))return false;}
 {static constexpr const auto& pin = ::compat_pins::tokens.k107;if(!readableNative((void*)(b+0x224bf00),sizeof(pin))|| compat_pins::compare((void*)(b+0x224bf00),pin,sizeof(pin)))return false;}
return automation1530::binary([](uintptr_t p,void*out,size_t n){if(!readableNative((void*)p,n))return false;memcpy(out,(void*)p,n);return true;},b);}
static bool automationLaneReadWord(uintptr_t at,uintptr_t&v){v=0;return at&&readableNative((void*)at,sizeof(v))&&(memcpy(&v,(void*)at,sizeof(v)),true);}
static bool automationLaneExactRole(BridgeUnknown*g,BridgeUnknown*lane,uintptr_t*gvtOut=nullptr,uintptr_t*lvtOut=nullptr){uintptr_t gv=0,lv=0;bool read=automationLaneReadWord((uintptr_t)g,gv)&&automationLaneReadWord((uintptr_t)lane,lv);if(gvtOut)*gvtOut=gv;if(lvtOut)*lvtOut=lv;return read&&gv==AUTOMATION_LANE_BASE()+0x6005c08&&lv==AUTOMATION_LANE_BASE()+0x6005d98&&(uintptr_t)lane==(uintptr_t)g+0x190;}
static void automationLaneReadPoints(BridgeUnknown*g,BridgeUnknown*context,AutomationLaneObservation&r){
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);using Get=double(*)(void*,void*);
 BridgeUnknown*it=slot<Iterator>(g,28)(g);if(!it){r.pointsEnded=true;return;}
 for(int i=0;i<16;++i){if(slot<End>(it,4)(it)){r.pointsEnded=true;break;}BridgeUnknown*raw=slot<Next>(it,3)(it);if(!raw)break;auto&p=r.points[r.pointCount++];BridgeUnknown*fv=nullptr,*ev=nullptr;
 if(raw->query(automationPointFloatIID,(void**)&fv)==OK&&fv){p.value=slot<float(*)(void*)>(fv,3)(fv);p.valueRead=std::isfinite(p.value);fv->release();}
 if(raw->query(genericEventID,(void**)&ev)==OK&&ev){if(context){p.contextScalar=slot<Get>(ev,20)(ev,context);p.timeRead=std::isfinite(p.contextScalar);}ev->release();}
 }
 if(!r.pointsEnded)r.pointsEnded=slot<End>(it,4)(it);it->release();
}
static void automationLaneWalk(BridgeUnknown*g,BridgeUnknown*context,int depth,int*path,AutomationLaneScan&s){
 if(!g)return;if(s.walked>=4096){s.truncated=true;return;}for(int i=0;i<depth;++i)if(s.ancestors[i]==g){s.cycle=true;return;}++s.walked;s.ancestors[depth]=g;
 BridgeUnknown*lane=nullptr;Result qr=g->query(automationLaneIID,(void**)&lane);
 if(qr==OK&&lane){if(s.count>=16){s.truncated=true;lane->release();return;}auto&r=s.lanes[s.count++];r.generic=(uintptr_t)g;r.laneInterface=(uintptr_t)lane;r.context=(uintptr_t)context;automationLaneReadWord(r.context,r.contextVT);r.depth=depth;for(int i=0;i<depth;++i)r.path[i]=path[i];r.knownRole=automationLaneExactRole(g,lane,&r.gvt,&r.lvt);
 if(r.knownRole){ // Actual native export calls this getter; it returns an OWNED interface.
 BridgeUnknown*desc=slot<BridgeUnknown*(*)(void*)>(lane,3)(lane);r.descriptor=(uintptr_t)desc;if(desc){r.descriptorRead=automationLaneReadWord(r.descriptor,r.descriptorVT);desc->release();}automationLaneReadPoints(g,context,r);
 }lane->release();return;}
 if(lane)lane->release();
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);using Context=BridgeUnknown*(*)(void*,void*);
 BridgeUnknown*it=slot<Iterator>(g,28)(g);if(!it)return;if(depth>=8){s.truncated=true;it->release();return;}bool ended=false;
 for(int index=0;index<512;++index){if(slot<End>(it,4)(it)){ended=true;break;}if(s.walked>=4096){s.truncated=true;break;}BridgeUnknown*raw=slot<Next>(it,3)(it);if(!raw){s.queryFailed=true;break;}BridgeUnknown*child=nullptr;if(raw->query(genericEventID,(void**)&child)==OK&&child){BridgeUnknown*cc=context?slot<Context>(context,3)(context,raw):nullptr;path[depth]=index;automationLaneWalk(child,cc,depth+1,path,s);if(cc)cc->release();child->release();}}
 if(!ended)ended=slot<End>(it,4)(it);if(!ended)s.truncated=true;it->release();
}
static void inspectMixerAutomationLaneCandidates(FILE*f){
 if(!automationLaneProfileVerified()){controlError(f,"unsupported_automation_lane_binary_profile");return;}
 BridgeUnknown*project=currentProjectOwned();if(!project){controlError(f,"no_active_project");return;}BridgeUnknown*g=nullptr;if(project->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();project->release();controlError(f,"project_generic_unavailable");return;}
 BridgeUnknown*context=slot<BridgeUnknown*(*)(void*,void*)>(project,16)(project,nullptr);if(!context){g->release();project->release();controlError(f,"project_root_time_context_unavailable");return;}
 AutomationLaneScan s;int path[8]={};automationLaneWalk(g,context,0,path,s);BridgeUnknown*after=currentProjectOwned();bool unchanged=after==project;if(after)after->release();
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"active_project_unchanged\":%s,\"walked\":%d,\"truncated\":%s,\"cycle\":%s,\"query_failed\":%s,\"lanes\":[",unchanged&&!s.truncated&&!s.cycle&&!s.queryFailed?"true":"false",unchanged?"true":"false",s.walked,s.truncated?"true":"false",s.cycle?"true":"false",s.queryFailed?"true":"false");
 for(int i=0;i<s.count;++i){auto&r=s.lanes[i];if(i)fputc(',',f);fprintf(f,"{\"session_generic\":\"%llx\",\"known_role\":%s,\"generic_vtable\":\"%llx\",\"lane_interface_vtable\":\"%llx\",\"descriptor_read\":%s,\"descriptor_session_pointer\":\"%llx\",\"descriptor_vtable\":\"%llx\",\"context_vtable\":\"%llx\",\"path\":[",(unsigned long long)r.generic,r.knownRole?"true":"false",(unsigned long long)r.gvt,(unsigned long long)r.lvt,r.descriptorRead?"true":"false",(unsigned long long)r.descriptor,(unsigned long long)r.descriptorVT,(unsigned long long)r.contextVT);for(int k=0;k<r.depth;++k){if(k)fputc(',',f);fprintf(f,"%d",r.path[k]);}fprintf(f,"],\"points_complete\":%s,\"points\":[",r.pointsEnded?"true":"false");for(int k=0;k<r.pointCount;++k){auto&p=r.points[k];if(k)fputc(',',f);fputs("{\"context_scalar_time\":",f);if(p.timeRead)fprintf(f,"%.17g",p.contextScalar);else fputs("null",f);fputs(",\"float_value\":",f);if(p.valueRead)fprintf(f,"%.9g",(double)p.value);else fputs("null",f);fputc('}',f);}fputs("],\"time_unit\":\"context_scalar_unqualified\",\"parameter_ID_mapping_verified\":false,\"shape_terminator_gap_metadata_read\":false}",f);}
 fputs("],\"undo_kind\":\"NA_read_only\",\"timeline_writer_available\":false}",f);context->release();g->release();project->release();
}

// Explicit SDK-ID diagnostic. Tokens are session identities; no offset/name/key join.
struct PluginLaneIdentityScan {
 BridgeUnknown* descriptors[64]={};uintptr_t lanes[64]={};int count=0,walked=0;bool truncated=false,failed=false,cycle=false;BridgeUnknown*ancestors[9]={};
 ~PluginLaneIdentityScan(){for(int i=0;i<count;++i)if(descriptors[i])descriptors[i]->release();}
};
static BridgeUnknown*pluginLaneCanonical(BridgeUnknown*p){BridgeUnknown*q=nullptr;if(p&&p->query(unknownID,(void**)&q)==OK&&q)return q;if(q)q->release();return nullptr;}
static void pluginLaneIdentityWalk(BridgeUnknown*g,int depth,PluginLaneIdentityScan&s){
 if(!g)return;if(depth>8||s.walked>=4096){s.truncated=true;return;}for(int i=0;i<depth;++i)if(s.ancestors[i]==g){s.cycle=true;return;}s.ancestors[depth]=g;++s.walked;
 BridgeUnknown*lane=nullptr;auto qr=g->query(automationLaneIID,(void**)&lane);if(qr==OK&&!lane){s.failed=true;return;}
 if(qr==OK&&lane){if(s.count==64)s.truncated=true;else if(!automationLaneExactRole(g,lane))s.failed=true;else{auto d=slot<BridgeUnknown*(*)(void*)>(lane,3)(lane);auto id=pluginLaneCanonical(d);if(d)d->release();if(!id)s.failed=true;else{s.descriptors[s.count]=id;s.lanes[s.count++]=(uintptr_t)g;}}lane->release();return;}if(lane){lane->release();s.failed=true;return;}if(qr!=NO_INTERFACE){s.failed=true;return;}
 auto it=slot<BridgeUnknown*(*)(void*)>(g,28)(g);if(!it)return;if(depth==8){s.truncated=true;it->release();return;}
 bool ended=false;for(int i=0;i<512;++i){if(slot<bool(*)(void*)>(it,4)(it)){ended=true;break;}auto raw=slot<BridgeUnknown*(*)(void*)>(it,3)(it);BridgeUnknown*child=nullptr;if(!raw||raw->query(genericEventID,(void**)&child)!=OK||!child){if(child)child->release();s.failed=true;break;}pluginLaneIdentityWalk(child,depth+1,s);child->release();if(s.truncated)break;}if(!ended)ended=slot<bool(*)(void*)>(it,4)(it);if(!ended)s.truncated=true;it->release();
}
static bool pluginLaneIdentitySame(const PluginLaneIdentityScan&a,const PluginLaneIdentityScan&b){if(a.count!=b.count||a.walked!=b.walked||a.truncated!=b.truncated||a.failed!=b.failed||a.cycle!=b.cycle)return false;for(int i=0;i<a.count;++i)if(a.lanes[i]!=b.lanes[i]||a.descriptors[i]!=b.descriptors[i])return false;return true;}
static void mixerParameterLaneIdentityObservation(FILE*f,void*channels,const MixerAutomationBindingRequest&request,const StripStandardTarget&target,void*unit,uint32_t wanted,int count){
 auto controller=target.controller;
 int index=-1,matches=0;bool sdkComplete=true;for(int i=0;i<count;++i){ControllerParameterInfo info{};if(slot<Result(*)(void*,int,ControllerParameterInfo*)>(controller,9)(controller,i,&info)!=OK){sdkComplete=false;break;}if(info.id==wanted){index=i;++matches;}}
 fputs(",\"parameter_lane_identity_observation\":{",f);fprintf(f,"\"parameter_id\":%u,\"SDK_census_complete\":%s,\"SDK_ID_match_count\":%d",wanted,sdkComplete?"true":"false",matches);
 auto finish=[&](const char*e){fputs(",\"status\":",f);jsonString(f,e);fputs(",\"association_verified\":false,\"traversal_complete\":false,\"identity_match_count\":null,\"stored_points_read\":false,\"writer_available\":false}",f);};
 if(!sdkComplete||matches!=1||!unit){finish("unique_native_parameter_unavailable");return;}
 BridgeUnknown*hostAccess=nullptr;void*confirmedUnit=nullptr;auto hostQI=target.node?((BridgeUnknown*)target.node)->query(controllerAccessIID,(void**)&hostAccess):NO_INTERFACE;bool hostVerified=hostQI==OK&&hostAccess&&mixerAutomationBindingOwner(hostAccess,&confirmedUnit)&&confirmedUnit==unit;uintptr_t expectedOwner=hostVerified?(uintptr_t)hostAccess-controller_owner1530::accessOffset:0;if(hostAccess)hostAccess->release();if(!hostVerified){finish("independent_controller_owner_unavailable");return;}
 const uintptr_t base=AUTOMATION_LANE_BASE();fprintf(f,",\"resolved_sdk_index\":%d",index);auto before=mixerAutomationReadBindingSDK(unit,controller,index,count,wanted,expectedOwner,base);
 if(!before.explicitSDKJoinVerified||!before.nativeSDKReadable||before.nativeParamID!=wanted||before.nativeVT!=base+0x617d5d0||before.nativeSecondaryVT!=base+0x617d830){finish("unsupported_native_parameter_QI_profile");return;}
 auto node=(BridgeUnknown*)before.nativeNodeToken;auto identity=pluginLaneCanonical(node);if(!identity){finish("native_parameter_canonical_unavailable");return;}
 // Exact same formal IIDs as automation-owner-gate-interfaces.inc; QI only.
 static const UID accessID={0x2c,0xd2,0x55,0x6a,0x99,0xaf,0x46,0x48,0xa5,0x05,0x51,0x48,0x28,0xb1,0x7f,0x11};
 static const UID collectionID={0xfa,0x19,0xd7,0xd8,0x7c,0xe5,0x4a,0x2f,0xb5,0x3e,0x9e,0xdb,0xb9,0xc8,0x89,0xbb};
 BridgeUnknown*access=nullptr,*collection=nullptr;auto ar=node->query(accessID,(void**)&access);auto cr=node->query(collectionID,(void**)&collection);
 fprintf(f,",\"native_parameter_canonical\":\"%llx\",\"formal_owner_access_QI_result\":%d,\"formal_owner_collection_QI_result\":%d",(unsigned long long)identity,(int)ar,(int)cr);fprintf(f,",\"formal_owner_access_present\":%s,\"formal_owner_collection_present\":%s",ar==OK&&access?"true":"false",cr==OK&&collection?"true":"false");if(access)access->release();if(collection)collection->release();
 if(!automationLaneProfileVerified()){identity->release();finish("unsupported_lane_descriptor_profile");return;}
 auto project=currentProjectOwned();BridgeUnknown*g=nullptr;if(!project||project->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();if(project)project->release();identity->release();finish("project_generic_unavailable");return;}
 PluginLaneIdentityScan a,b;pluginLaneIdentityWalk(g,0,a);pluginLaneIdentityWalk(g,0,b);auto afterProject=currentProjectOwned();auto after=mixerAutomationReadBindingSDK(unit,controller,index,count,wanted,expectedOwner,base);auto afterIdentity=mixerAutomationBindingRowSame(before,after)?pluginLaneCanonical((BridgeUnknown*)after.nativeNodeToken):nullptr;
 int afterIndex=-1,afterMatches=0;bool afterSDK=true;for(int i=0;i<count;++i){ControllerParameterInfo info{};if(slot<Result(*)(void*,int,ControllerParameterInfo*)>(controller,9)(controller,i,&info)!=OK){afterSDK=false;break;}if(info.id==wanted){afterIndex=i;++afterMatches;}}
 bool stable=afterSDK&&afterIndex==index&&afterMatches==1&&mixerAutomationBindingSame(channels,request,target)&&afterProject==project&&slot<int(*)(void*)>(controller,8)(controller)==count&&mixerAutomationBindingRowSame(before,after)&&afterIdentity==identity&&pluginLaneIdentitySame(a,b);
 if(afterIdentity)afterIdentity->release();if(afterProject)afterProject->release();g->release();project->release();int joined=0;
 fprintf(f,",\"project_reachable_descriptor_count\":%d,\"walked\":%d,\"truncated\":%s,\"cycle\":%s,\"query_failed\":%s,\"unchanged\":%s,\"descriptors\":[",a.count,a.walked,a.truncated?"true":"false",a.cycle?"true":"false",a.failed?"true":"false",stable?"true":"false");for(int i=0;i<a.count;++i){if(i)fputc(',',f);bool equal=a.descriptors[i]==identity;if(equal)++joined;fprintf(f,"{\"lane_generic\":\"%llx\",\"descriptor_canonical\":\"%llx\",\"exact_parameter_identity_equal\":%s}",(unsigned long long)a.lanes[i],(unsigned long long)a.descriptors[i],equal?"true":"false");}
 bool complete=stable&&!a.truncated&&!a.cycle&&!a.failed;fprintf(f,"],\"traversal_complete\":%s,\"identity_match_count\":%d,\"association_verified\":%s,\"status\":\"%s\",\"coverage\":\"project_generic_reachable_lanes_only_hidden_plugin_lane_coverage_unproven\",\"stored_points_read\":false,\"writer_available\":false}",complete?"true":"false",joined,complete&&joined==1?"true":"false",!complete?"incomplete_or_changed":joined==1?"unique_exact_canonical_identity":joined?"ambiguous_identity":"unmatched_formal_plugin_lane_mapping_not_supported");identity->release();
}
