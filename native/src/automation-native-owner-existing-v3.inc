#include "bridge-collection-ceiling.hpp"
#include "native-event-iterator-generic.hpp"
// Original offline candidate. Borrowed getters remain protected by retained nativeIdentity.
// Requires existing BridgeUnknown, UID, OK, slot<T>, readableNative and automationLaneProfileVerified.
static const UID automationNativeIdentityIIDV2={0x7e,0xf1,0x49,0x78,0x12,0x12,0xb2,0x49,0x82,0xf6,0x24,0x25,0xba,0xcc,0x5e,0x5a};
struct AutomationNativePairV2 {
 BridgeUnknown* identity=nullptr; BridgeUnknown* collection=nullptr; BridgeUnknown* ownerCanonical=nullptr;
 bool present=false,profile=false; Result queryResult=(Result)-1;
 ~AutomationNativePairV2(){if(ownerCanonical)ownerCanonical->release();if(collection)collection->release();if(identity)identity->release();}
 AutomationNativePairV2()=default; AutomationNativePairV2(const AutomationNativePairV2&)=delete;
 AutomationNativePairV2&operator=(const AutomationNativePairV2&)=delete;
};
static bool automationMethodRvaV2(void*obj,int index,uintptr_t base,uintptr_t expected){
 uintptr_t vt=0,fn=0;if(!obj||!readableNative(obj,8))return false;memcpy(&vt,obj,8);
 if(!vt||!readableNative((void*)(vt+index*8),8))return false;memcpy(&fn,(void*)(vt+index*8),8);return fn==base+expected;
}
// Borrowed only during one synchronous complete owner walk. No object payload,
// QI, slot identity, owner/collection result or cross-request state is cached.
struct AutomationNativeOwnerCodeProfileV2 {
 uintptr_t image=0;bool verified=false;
 bool qualify(uintptr_t base){image=base;verified=base&&base==AUTOMATION_LANE_BASE()&&automationLaneProfileVerified();return verified;}
 bool matches(uintptr_t base)const{return verified&&image==base;}
};
static bool automationResolveNativePairV2(BridgeUnknown*source,AutomationNativePairV2&out,uintptr_t base,const AutomationNativeOwnerCodeProfileV2*profile=nullptr){
 if(!source||out.identity||out.collection||out.ownerCanonical||!(profile?profile->matches(base):automationLaneProfileVerified()))return false;
 out.queryResult=source->query(automationNativeIdentityIIDV2,(void**)&out.identity);out.present=out.queryResult==OK&&out.identity;
 if(!out.present)return false;
 out.profile=automationMethodRvaV2(out.identity,6,base,automation1530::ownerCollectionGetter)&&automationMethodRvaV2(out.identity,7,base,automation1530::ownerGetter);
 if(!out.profile)return false;
 using Getter=BridgeUnknown*(*)(void*);
 auto borrowedCollection=slot<Getter>(out.identity,6)(out.identity);
 auto borrowedOwner=slot<Getter>(out.identity,7)(out.identity);
 if(!borrowedCollection||!borrowedOwner)return false;
 if(borrowedOwner->query(unknownID,(void**)&out.ownerCanonical)!=OK||!out.ownerCanonical)return false;
 if(borrowedCollection->query(automationOwnerCollectionIID,(void**)&out.collection)!=OK||!out.collection)return false;
 return automationMethodRvaV2(out.collection,3,base,automation1530::collectionLookup);
}
// Call only after a formal owner-scoped native key and native owner identifier have been resolved.
// Borrowed returned lane must be QI'd to retained generic before pair destruction; no guessed +1b0.
static BridgeUnknown*automationLookupExistingLaneV2(AutomationNativePairV2&pair,const char*identifier,int nativeKey,uintptr_t base){
 if(!pair.profile||!pair.collection||!identifier||!automationMethodRvaV2(pair.collection,3,base,automation1530::collectionLookup))return nullptr;
 using Lookup=BridgeUnknown*(*)(void*,const char*,int,bool);
 auto borrowed=slot<Lookup>(pair.collection,3)(pair.collection,identifier,nativeKey,false);
 BridgeUnknown*generic=nullptr;if(borrowed&&borrowed->query(genericEventID,(void**)&generic)!=OK){if(generic)generic->release();generic=nullptr;}return generic;
}

// Owner-scoped native parameter resolution; no ordinal or global label join.
// Display names are localized. Formal Audio descriptor op2 resolves exact Volume->volume separately.
struct AutomationFormalKeyV2 {int key=-1;bool matched=false,duplicate=false;};
static bool automationAsciiEqualV2(const char*value,const char*expected){
 if(!value||!expected)return false;for(unsigned i=0;i<128;++i){if(!readableNative(value+i,1))return false;if(value[i]!=expected[i])return false;if(!expected[i])return true;}return false;
}
// Replace ONLY the old automationFindOwnerKeyV2 function in V3 with this block.
// Keep its AutomationFormalKeyV2 struct and all prior helpers. Include after those helpers.
#include "automation_key_wide_core.hpp"
static bool automationWideSymbolEqualV7(const wchar_t*value,const char*ascii){static_assert(sizeof(wchar_t)==2,"native name is UTF16");auto read=[](const uint16_t*at,uint16_t&out){if(!readableNative(at,2))return false;memcpy(&out,at,2);return true;};return automationWideSymbolCoreV7((const uint16_t*)value,ascii,read);}
struct AutomationNativeWideKeyReaderV7{
 BridgeUnknown*owner;
 int count(){return slot<int(*)(void*)>(owner,5)(owner);}
 int key(int index){return slot<int(*)(void*,int)>(owner,6)(owner,index);}
 const wchar_t*name(int key){return slot<const wchar_t*(*)(void*,int)>(owner,7)(owner,key);}
 bool matches(const wchar_t*name,const char*symbol){return automationWideSymbolEqualV7(name,symbol);}
};
// Replace V3 automationFindOwnerKeyV2 ONLY. V7 display-name helpers may remain unused.
// owner_access.slot7 is localized display text, NOT the formal parameter symbol.
// Native primary.slot54=32c6f20 wraps primary.slot114 opcode2; Audio dispatcher
// 3525a00 ->32cafa0->32ccad0 opcode2->32ccaff returns row+8 narrow symbol.
#include "automation_formal_symbol_core_v9.hpp"
struct AutomationFormalSymbolReaderV9{
 BridgeUnknown*owner;BridgeUnknown*primary;
 int count(){return slot<int(*)(void*)>(owner,5)(owner);}
 int key(int index){return slot<int(*)(void*,int)>(owner,6)(owner,index);}
 bool symbol(int key,char*out,size_t cap){
  // Exactly the original slot54 wrapper's read-only opcode2 argument roles.
  auto borrowed=slot<const char*(*)(void*,int,int,const char*)>(primary,114)(primary,2,key,nullptr);
  if(!borrowed||!out||cap<2)return false;for(size_t i=0;i<cap;++i){if(!readableNative(borrowed+i,1))return false;memcpy(out+i,borrowed+i,1);if(!out[i])return true;}return false;
 }
};
static bool automationResolveFormalSymbolPrimaryV9(BridgeUnknown*owner,BridgeUnknown**out,uintptr_t base){
 *out=nullptr;if(!owner||!automationMethodRvaV2(owner,5,base,automation1530::ownerCount)||!automationMethodRvaV2(owner,6,base,automation1530::ownerKey))return false;
 BridgeUnknown*primary=nullptr;Result q=owner->query(unknownID,(void**)&primary);if(q!=OK||!primary){if(primary)primary->release();return false;}
 // Actual constructor stores this owner_access at primary+48. Verify role; do not
 // substitute the separate project native-record interface at its own +40.
 bool role=(uintptr_t)owner==(uintptr_t)primary+0x48;
 bool profile=role&&automationMethodRvaV2(primary,54,base,automation1530::formalSymbolWrapper)&&automationMethodRvaV2(primary,114,base,automation1530::formalSymbolDispatch);
 if(!profile){primary->release();return false;}*out=primary;return true;
}
static AutomationFormalKeyV2 automationFindOwnerKeyV2(BridgeUnknown*owner,const char*formalSymbol,uintptr_t base){
 AutomationFormalKeyV2 out;if(!automationExportToOwnerSymbolV9(formalSymbol))return out;
 BridgeUnknown*primary=nullptr;if(!automationResolveFormalSymbolPrimaryV9(owner,&primary,base))return out;
 AutomationFormalSymbolReaderV9 reader{owner,primary};auto found=automationFindFormalSymbolCoreV9(reader,formalSymbol);primary->release();
 out.key=found.key;out.matched=found.matched;out.duplicate=found.duplicate;return out;
}

struct AutomationNativeOwnerSearchV2 {
 BridgeUnknown*targetCanonical=nullptr; BridgeUnknown*collection=nullptr;
 int walked=0,matches=0,profileRejected=0;bool truncated=false,failed=false;BridgeUnknown*ancestors[bridge_ceiling::kNestingDepth+2]={};
 const char*failureReason=nullptr;Result failureQI=(Result)-1;int failureDepth=-1,failureIndex=-1;
 uintptr_t failureParent=0,failureRaw=0,failureRawVT=0;int path[bridge_ceiling::kNestingDepth+2]={},failurePath[bridge_ceiling::kNestingDepth+2]={};
 void recordFailure(const char*why,int depth,int index,BridgeUnknown*parent,BridgeUnknown*raw,Result qr){
  failed=true;if(failureReason)return;failureReason=why;failureQI=qr;failureDepth=depth;failureIndex=index;
  failureParent=(uintptr_t)parent;failureRaw=(uintptr_t)raw;
  if(raw&&readableNative(raw,8))memcpy(&failureRawVT,(const void*)raw/* vtable word */,8);
  for(int i=0;i<9;++i)failurePath[i]=path[i];
 }

 ~AutomationNativeOwnerSearchV2(){if(collection)collection->release();}
};
static void automationWalkNativeOwnersQualifiedV2(BridgeUnknown*generic,int depth,uintptr_t base,AutomationNativeOwnerSearchV2&scan,const AutomationNativeOwnerCodeProfileV2&profile){
 if(!generic)return;if(depth>(int)bridge_ceiling::kNestingDepth||scan.walked>=(int)bridge_ceiling::kProjectNodes){scan.truncated=true;return;}++scan.walked;
 for(int i=0;i<depth;++i)if(scan.ancestors[i]==generic){scan.recordFailure("ancestor_cycle",depth,-1,generic,generic,(Result)-1);return;}scan.ancestors[depth]=generic;
 {AutomationNativePairV2 pair;if(automationResolveNativePairV2(generic,pair,base,&profile)){
   if(pair.ownerCanonical==scan.targetCanonical){++scan.matches;if(!scan.collection){scan.collection=pair.collection;pair.collection=nullptr;}else{BridgeUnknown*a=nullptr,*b=nullptr;scan.collection->query(unknownID,(void**)&a);pair.collection->query(unknownID,(void**)&b);if(!a||!b||a!=b)scan.recordFailure("different_collection_for_same_owner",depth,-1,generic,nullptr,(Result)-1);if(a)a->release();if(b)b->release();}}
  }else if(pair.present&&!pair.profile)++scan.profileRejected;}
 using It=BridgeUnknown*(*)(void*);using End=bool(*)(void*);auto it=slot<It>(generic,28)(generic);if(!it)return;
 if(depth==8){if(!slot<End>(it,4)(it))scan.truncated=true;it->release();return;}
 // Visit every iterator child; the existing complete-tree work/depth guards remain.
 bool ended=false;for(int i=0;;++i){if(slot<End>(it,4)(it)){ended=true;break;}auto raw=slot<It>(it,3)(it);BridgeUnknown*child=nullptr;Result qr=raw?raw->query(genericEventID,(void**)&child):(Result)-1;scan.path[depth]=i;if(raw&&qr!=OK&&!child&&nativeIteratorRecoverStreamGeneric(generic,raw,it,qr,(const unsigned char*)base,&child))qr=OK;if(!raw||qr!=OK||!child){scan.recordFailure(!raw?"null_iterator_child":qr!=OK?"child_generic_QI_failed":"child_generic_QI_null",depth,i,generic,raw,qr);if(child)child->release();break;}automationWalkNativeOwnersQualifiedV2(child,depth+1,base,scan,profile);child->release();if(scan.failed||scan.truncated)break;}
 if(!ended&&!scan.failed&&!slot<End>(it,4)(it))scan.truncated=true;it->release();
}
static void automationWalkNativeOwnersV2(BridgeUnknown*generic,int depth,uintptr_t base,AutomationNativeOwnerSearchV2&scan){
 if(!generic)return;if(depth>(int)bridge_ceiling::kNestingDepth||scan.walked>=(int)bridge_ceiling::kProjectNodes){scan.truncated=true;return;}
 AutomationNativeOwnerCodeProfileV2 profile;
 if(!profile.qualify(base)){scan.recordFailure("automation_owner_walk_code_profile_unavailable",depth,-1,generic,nullptr,(Result)-1);return;}
 automationWalkNativeOwnersQualifiedV2(generic,depth,base,scan,profile);
 if(!profile.qualify(base))scan.recordFailure("automation_owner_walk_code_profile_changed",depth,-1,generic,nullptr,(Result)-1);
}
// Entry accepts an explicitly resolved fresh owner_access, never an implicit first channel.
// Writes fields into the surrounding native envelope; no mutation or new lane creation.
// Replace ONLY V3 inspectAutomationNativeOwnerExistingV3 entry; keep V9 symbol resolver.
static void inspectAutomationNativeOwnerExistingV3(FILE*f,BridgeUnknown*explicitOwner,const char*formalSymbol){
 if(!explicitOwner||!automationLaneProfileVerified()){controlError(f,"unsupported_automation_native_owner");return;}
 auto base=(uintptr_t)GetModuleHandleW(nullptr);BridgeUnknown*canonical=nullptr,*generic=nullptr;
 explicitOwner->query(unknownID,(void**)&canonical);auto project=currentProjectOwned();
 if(!canonical||!project||project->query(genericEventID,(void**)&generic)!=OK||!generic){if(canonical)canonical->release();if(generic)generic->release();if(project)project->release();controlError(f,"automation_native_owner_context_unavailable");return;}
 AutomationNativeOwnerSearchV2 scan;scan.targetCanonical=canonical;automationWalkNativeOwnersV2(generic,0,base,scan);generic->release();
 auto key=automationFindOwnerKeyV2(explicitOwner,formalSymbol,base);
 char identifier[1024]={},ownerId[1024]={};bool ownerIdValid=false;bool identifierValid=false,lookupInvoked=false;BridgeUnknown*lane=nullptr;
 if(scan.matches==1&&scan.collection&&key.matched&&!key.duplicate&&!scan.failed&&!scan.truncated&&automationMethodRvaV2(explicitOwner,12,base,automation1530::ownerIdentifier)){
  using Identifier=const char*(*)(void*);const char*borrowed=slot<Identifier>(explicitOwner,12)(explicitOwner);
  if(borrowed){for(unsigned i=0;i<sizeof(identifier);++i){if(!readableNative(borrowed+i,1))break;identifier[i]=borrowed[i];if(!identifier[i]){identifierValid=i>0;break;}}}
  if(identifierValid){
   // The matching native record is selected by exact canonical owner identity.
   // Original importer subtracts that base owner's slot12 path from target slot12
   // and erases one leading separator. Same owner therefore gives empty relative.
   AutomationNativePairV2 pair;pair.profile=true;pair.collection=scan.collection;pair.collection->addRef();
   char relative[1]={};lookupInvoked=true;lane=automationLookupExistingLaneV2(pair,relative,key.key,base);
  }
 }

 if(automationMethodRvaV2(explicitOwner,3,base,0x32ca920)){
  auto borrowed=slot<const char*(*)(void*)>(explicitOwner,3)(explicitOwner);
  if(borrowed)for(unsigned i=0;i<sizeof(ownerId);++i){if(!readableNative(borrowed+i,1))break;memcpy(ownerId+i,borrowed+i,1);if(!ownerId[i]){ownerIdValid=true;break;}}
 }
 AutomationLaneObservation points;bool typedLaneRole=false;BridgeUnknown*laneView=nullptr,*rootContext=nullptr,*laneContext=nullptr;
 if(lane&&lane->query(automationLaneIID,(void**)&laneView)==OK&&laneView){typedLaneRole=automationLaneExactRole(lane,laneView);
  if(typedLaneRole){using RootContext=BridgeUnknown*(*)(void*,void*);rootContext=slot<RootContext>(project,16)(project,nullptr);if(rootContext)laneContext=slot<RootContext>(rootContext,3)(rootContext,lane);if(laneContext)automationLaneReadPoints(lane,laneContext,points);}
 }
 if(laneView)laneView->release();if(laneContext)laneContext->release();if(rootContext)rootContext->release();
 auto after=currentProjectOwned();bool same=after==project;if(after)after->release();
 fprintf(f,"\"typed_lane_role_verified\":%s,\"points_complete\":%s,\"points\":[",typedLaneRole?"true":"false",points.pointsEnded?"true":"false");
 for(int i=0;i<points.pointCount;++i){auto&p=points.points[i];if(i)fputc(',',f);fputs("{\"context_scalar_time\":",f);if(p.timeRead)fprintf(f,"%.17g",p.contextScalar);else fputs("null",f);fputs(",\"native_float_value\":",f);if(p.valueRead)fprintf(f,"%.9g",(double)p.value);else fputs("null",f);fputc('}',f);}fputs("],",f);
 fprintf(f,"\"owner_scan_failed\":%s,\"owner_scan_failure\":{\"reason\":",scan.failed?"true":"false");
 jsonString(f,scan.failureReason);
 fprintf(f,",\"query_result\":%d,\"depth\":%d,\"child_index\":%d,\"parent_generic\":\"%llx\",\"raw_child\":\"%llx\",\"raw_child_vtable\":\"%llx\",\"path\":[",(int)scan.failureQI,scan.failureDepth,scan.failureIndex,(unsigned long long)scan.failureParent,(unsigned long long)scan.failureRaw,(unsigned long long)scan.failureRawVT);
 for(int i=0;i<9;++i){if(i)fputc(',',f);fprintf(f,"%d",scan.failurePath[i]);}fputs("]},",f);
 fputs("\"owner_absolute_identifier\":",f);if(identifierValid)jsonString(f,identifier);else fputs("null",f);
 fputs(",\"owner_internal_id_read\":",f);fputs(ownerIdValid?"true":"false",f);fputs(",\"owner_internal_id\":",f);if(ownerIdValid)jsonString(f,ownerId);else fputs("null",f);
 fprintf(f,",\"lookup_identifier_kind\":\"relative_to_same_canonical_owner\",\"lookup_relative_identifier\":%s,\"lookup_base_owner_identity_token\":\"%llx\",",lookupInvoked?"\"\"":"null",(unsigned long long)(uintptr_t)canonical);
 fprintf(f,"\"identifier_valid\":%s,\"lane_lookup_invoked\":%s,\"existing_lane_present\":%s,\"existing_lane_generic_token\":\"%llx\",",identifierValid?"true":"false",lookupInvoked?"true":"false",lane?"true":"false",(unsigned long long)lane);
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"active_project_unchanged\":%s,\"native_objects_walked\":%d,\"matching_native_owner_records\":%d,\"unsupported_native_owner_profiles\":%d,\"truncated\":%s,\"owner_collection_present\":%s,\"formal_native_key_present\":%s,\"formal_native_key\":%d,\"duplicate_formal_key\":%s,\"collection_token\":\"%llx\",\"create_invoked\":false,\"SDK_ParamID_join_verified\":false,\"point_time_unit_verified\":false}",same&&!scan.failed&&!scan.truncated?"true":"false",same?"true":"false",scan.walked,scan.matches,scan.profileRejected,scan.truncated?"true":"false",scan.collection?"true":"false",key.matched?"true":"false",key.key,key.duplicate?"true":"false",(unsigned long long)scan.collection);
 if(lane)lane->release();canonical->release();project->release();
}

static bool pluginOwnerKeyConstructorProfile(){const uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr);
 {static constexpr const auto& bytes = ::compat_pins::tokens.k108;if(!readableNative((void*)(b+0x2c1f98d),sizeof(bytes))|| compat_pins::compare((void*)(b+0x2c1f98d),bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k109;if(!readableNative((void*)(b+0x2c59c0e),sizeof(bytes))|| compat_pins::compare((void*)(b+0x2c59c0e),bytes,sizeof(bytes)))return false;}
 {static constexpr const auto& bytes = ::compat_pins::tokens.k110;if(!readableNative((void*)(b+0x4558ff6),sizeof(bytes))|| compat_pins::compare((void*)(b+0x4558ff6),bytes,sizeof(bytes)))return false;}
 return true;}

struct PluginOwnerKeyFields {uintptr_t node=0,owner=0,primary=0,secondary=0;uint32_t key=0,mirror=0;bool complete=false;};
static PluginOwnerKeyFields pluginOwnerKeyFields(void*node,uintptr_t expectedOwner,uint32_t sdkID,uintptr_t base){PluginOwnerKeyFields r;r.node=(uintptr_t)node;if(!node||!expectedOwner)return r;
 if(!stripOwnerRead(r.node,&r.primary,8)||!stripOwnerRead(r.node+0x10,&r.secondary,8)||r.primary!=base+0x617d5d0||r.secondary!=base+0x617d830)return r;
 if(!stripOwnerRead(r.node+0x24,&r.key,4)||!stripOwnerRead(r.node+0x28,&r.owner,8)||!stripOwnerRead(r.node+0xc0,&r.mirror,4))return r;
 // The key used below is the observed field, never a synthesized lookup argument.
 r.complete=r.owner==expectedOwner&&r.key==r.mirror&&r.key==uint32_t(sdkID+uint32_t(0x1069))&&r.key<=0x7fffffff;return r;}
static bool pluginOwnerKeyFieldsSame(const PluginOwnerKeyFields&a,const PluginOwnerKeyFields&b){return a.complete&&b.complete&&a.node==b.node&&a.owner==b.owner&&a.key==b.key&&a.mirror==b.mirror&&a.primary==b.primary&&a.secondary==b.secondary;}

static bool pluginOwnerIdentifier(BridgeUnknown*owner,uintptr_t base,char(&out)[1024]){
 BridgeUnknown*access=nullptr;auto qr=owner?owner->query(automationOwnerAccessIID,(void**)&access):NO_INTERFACE;bool ok=false;
 if(qr==OK&&access&&automationMethodRvaV2(access,12,base,automation1530::ownerIdentifier)){auto text=slot<const char*(*)(void*)>(access,12)(access);if(text)for(unsigned i=0;i<sizeof(out);++i){if(!readableNative(text+i,1))break;out[i]=text[i];if(!out[i]){ok=i>0;break;}}}if(access)access->release();return ok;
}
// Importer 3211b/323af obtains target/base slot12 paths, removes base and
// one leading separator. Only exact component-prefix relationships are eligible.
static bool pluginOwnerRelative(const char*target,const char*base,bool same,char(&out)[1024]){
 out[0]=0;if(!target||!base||!target[0]||!base[0])return false;size_t t=strlen(target),b=strlen(base);if(t>=1024||b>=1024)return false;
 if(same)return !strcmp(target,base);if(t<=b+1|| compat_pins::compare(target,base,b)||target[b]!='\\')return false;const char*r=target+b+1;size_t n=t-b-1;
 if(r[0]=='\\'||r[n-1]=='\\'||strstr(r,"\\\\"))return false;memcpy(out,r,n+1);return true;
}
static bool pluginOwnerRelativeParserProfile(uintptr_t base){
 static constexpr const auto& bytes = ::compat_pins::tokens.k111;
 return readableNative((void*)(base+0x455e0b0),sizeof(bytes))&&! compat_pins::compare((void*)(base+0x455e0b0),bytes,sizeof(bytes));
}
struct PluginOwnerCollectionScan {
 BridgeUnknown*target=nullptr,*collection=nullptr,*canonicalCollection=nullptr;uintptr_t parsedTargetToken=0;BridgeUnknown*baseOwner=nullptr;char targetIdentifier[1024]={},baseIdentifier[1024]={},relativeIdentifier[1024]={};int pathOutside=0,parsedOther=0,parserMissing=0;int walked=0,matches=0,emptyOwners=0,nonTargets=0,targetEmptyCollections=0;bool failed=false,truncated=false,cycle=false;const char*truncationReason=nullptr;BridgeUnknown*ancestors[bridge_ceiling::kNestingDepth+2]={};int path[bridge_ceiling::kNestingDepth+2]={},failurePath[bridge_ceiling::kNestingDepth+2]={},failureDepth=-1;const char*failureStage=nullptr;Result failureQI=OK;uintptr_t failureGenericVT=0,failureIdentityVT=0,failureSlot6=0,failureSlot7=0;
 ~PluginOwnerCollectionScan(){if(baseOwner)baseOwner->release();if(canonicalCollection)canonicalCollection->release();if(collection)collection->release();}
};
static bool pluginOwnerFolderGetterProfile(uintptr_t identityVT,uintptr_t slot7,uintptr_t base){
 static constexpr const auto& bytes = ::compat_pins::tokens.k112;return identityVT==base+0x61e5f70&&slot7==base+0x3225970&&readableNative((void*)slot7,sizeof(bytes))&&! compat_pins::compare((void*)slot7,bytes,sizeof(bytes));}
static void pluginOwnerCollectionFailure(PluginOwnerCollectionScan&s,BridgeUnknown*g,int depth,const char*stage,Result qr,uintptr_t iv=0,uintptr_t m6=0,uintptr_t m7=0){s.failed=true;if(s.failureStage)return;s.failureStage=stage;s.failureQI=qr;s.failureDepth=depth;automationOwnerGateWord((uintptr_t)g,s.failureGenericVT);s.failureIdentityVT=iv;s.failureSlot6=m6;s.failureSlot7=m7;for(int i=0;i<depth&&i<8;++i)s.failurePath[i]=s.path[i];}
static void pluginOwnerResolveForTarget(BridgeUnknown*g,int depth,uintptr_t base,PluginOwnerCollectionScan&s){
 AutomationNativePairV2 pair;pair.queryResult=g->query(automationNativeIdentityIIDV2,(void**)&pair.identity);pair.present=pair.queryResult==OK&&pair.identity;
 if(pair.queryResult==NO_INTERFACE&&!pair.identity)return;
 if(!pair.present){pluginOwnerCollectionFailure(s,g,depth,"native_identity_QI",pair.queryResult);return;}
 uintptr_t vt=0,m6=0,m7=0;if(!automationOwnerGateWord((uintptr_t)pair.identity,vt)||!automationOwnerGateWord(vt+48,m6)||!automationOwnerGateWord(vt+56,m7)){pluginOwnerCollectionFailure(s,g,depth,"native_identity_method_read",pair.queryResult,vt,m6,m7);return;}
 if(m6!=base+0x31ee4b0||(m7!=base+0x31ee4d0&&!pluginOwnerFolderGetterProfile(vt,m7,base))){pluginOwnerCollectionFailure(s,g,depth,"native_identity_getter_profile",pair.queryResult,vt,m6,m7);return;}
 // Formal importer obtains/matches owner before collection; an unrelated record's
 // legitimately absent collection cannot make this target-owner search fail.
 using Getter=BridgeUnknown*(*)(void*);auto borrowedOwner=slot<Getter>(pair.identity,7)(pair.identity);
 if(!borrowedOwner){++s.emptyOwners;return;}
 auto oq=borrowedOwner->query(unknownID,(void**)&pair.ownerCanonical);if(oq!=OK||!pair.ownerCanonical){pluginOwnerCollectionFailure(s,g,depth,"borrowed_owner_canonical_QI",oq,vt,m6,m7);return;}
 const bool sameOwner=pair.ownerCanonical==s.target;if(!sameOwner)++s.nonTargets;
 char targetPath[1024]={},basePath[1024]={},relative[1024]={};
 if(!pluginOwnerIdentifier(s.target,base,targetPath)||!pluginOwnerIdentifier(pair.ownerCanonical,base,basePath)){pluginOwnerCollectionFailure(s,g,depth,"owner_absolute_identifier_profile_or_read",oq,vt,m6,m7);return;}
 if(!pluginOwnerRelative(targetPath,basePath,sameOwner,relative)){++s.pathOutside;return;}
 if(!pluginOwnerRelativeParserProfile(base)){pluginOwnerCollectionFailure(s,g,depth,"formal_relative_owner_parser_profile",oq,vt,m6,m7);return;}
 using Parse=BridgeUnknown*(*)(void*,const char*,bool);auto parsed=((Parse)(base+0x455e0b0))(pair.ownerCanonical,relative,true);
 if(!parsed){++s.parserMissing;return;}BridgeUnknown*parsedCanonical=nullptr;auto pq=parsed->query(unknownID,(void**)&parsedCanonical);
 if(pq!=OK||!parsedCanonical){if(parsedCanonical)parsedCanonical->release();pluginOwnerCollectionFailure(s,g,depth,"relative_parsed_owner_canonical_QI",pq,vt,m6,m7);return;}
 bool exact=parsedCanonical==s.target;uintptr_t parsedToken=(uintptr_t)parsedCanonical;parsedCanonical->release();if(!exact){++s.parsedOther;return;}
 ++s.matches;if(s.matches==1){s.parsedTargetToken=parsedToken;s.baseOwner=pair.ownerCanonical;s.baseOwner->addRef();memcpy(s.targetIdentifier,targetPath,sizeof(targetPath));memcpy(s.baseIdentifier,basePath,sizeof(basePath));memcpy(s.relativeIdentifier,relative,sizeof(relative));}
 auto borrowedCollection=slot<Getter>(pair.identity,6)(pair.identity);if(!borrowedCollection){++s.targetEmptyCollections;return;}
 auto cq=borrowedCollection->query(automationOwnerCollectionIID,(void**)&pair.collection);if(cq!=OK||!pair.collection){pluginOwnerCollectionFailure(s,g,depth,"target_collection_formal_QI",cq,vt,m6,m7);return;}
 if(!automationMethodRvaV2(pair.collection,3,base,automation1530::collectionLookup)){pluginOwnerCollectionFailure(s,g,depth,"target_collection_lookup_profile",cq,vt,m6,m7);return;}
 auto id=pluginLaneCanonical(pair.collection);if(!id){pluginOwnerCollectionFailure(s,g,depth,"target_collection_canonical_QI",cq,vt,m6,m7);return;}
 if(!s.collection){s.collection=pair.collection;pair.collection=nullptr;s.canonicalCollection=id;}else{if(id!=s.canonicalCollection)pluginOwnerCollectionFailure(s,g,depth,"target_collection_identity_conflict",cq,vt,m6,m7);id->release();}
}
static void pluginOwnerCollectionWalk(BridgeUnknown*g,int depth,uintptr_t base,PluginOwnerCollectionScan&s){
 if(!g)return;if(depth>(int)bridge_ceiling::kNestingDepth||s.walked>=(int)bridge_ceiling::kProjectNodes){s.truncated=true;s.truncationReason=depth>(int)bridge_ceiling::kNestingDepth?"owner_hierarchy_depth_budget":"owner_total_traversal_budget";return;}for(int i=0;i<depth;++i)if(s.ancestors[i]==g){s.cycle=true;return;}s.ancestors[depth]=g;++s.walked;
 pluginOwnerResolveForTarget(g,depth,base,s);if(s.failed)return;auto it=slot<BridgeUnknown*(*)(void*)>(g,28)(g);if(!it)return;if(depth==8){if(!slot<bool(*)(void*)>(it,4)(it)){s.truncated=true;s.truncationReason="owner_hierarchy_depth_budget";}it->release();return;}
 // Visit every iterator child; the existing complete-tree work/depth guards remain.
 bool ended=false;for(int i=0;;++i){if(slot<bool(*)(void*)>(it,4)(it)){ended=true;break;}auto raw=slot<BridgeUnknown*(*)(void*)>(it,3)(it);BridgeUnknown*child=nullptr;auto qr=raw?raw->query(genericEventID,(void**)&child):NO_INTERFACE;if(raw&&qr!=OK&&!child&&nativeIteratorRecoverStreamGeneric(g,raw,it,qr,(const unsigned char*)base,&child))qr=OK;if(qr!=OK||!child){if(child)child->release();pluginOwnerCollectionFailure(s,g,depth,"child_generic_QI",qr);break;}s.path[depth]=i;pluginOwnerCollectionWalk(child,depth+1,base,s);child->release();if(s.failed||s.truncated||s.cycle)break;}if(!ended&&!s.failed&&!s.cycle&&!s.truncated)ended=slot<bool(*)(void*)>(it,4)(it);if(!ended&&!s.failed&&!s.cycle)s.truncated=true;it->release();
}
static void pluginOwnerEmitFailure(FILE*f,const PluginOwnerCollectionScan&s,uintptr_t base){if(!s.failureStage){fputs("null",f);return;}fprintf(f,"{\"host_image_base\":\"%llx\",\"stage\":",(unsigned long long)base);jsonString(f,s.failureStage);fprintf(f,",\"QI_result\":%d,\"depth\":%d,\"path\":[",(int)s.failureQI,s.failureDepth);for(int i=0;i<s.failureDepth&&i<8;++i){if(i)fputc(',',f);fprintf(f,"%d",s.failurePath[i]);}fprintf(f,"],\"generic_VT\":\"%llx\",\"identity_VT\":\"%llx\",\"slot6\":\"%llx\",\"slot7\":\"%llx\",\"code_identity_kind\":\"absolute_session_code_tokens\"}",(unsigned long long)s.failureGenericVT,(unsigned long long)s.failureIdentityVT,(unsigned long long)s.failureSlot6,(unsigned long long)s.failureSlot7);(void)base;}
static bool pluginOwnerCollectionComplete(const PluginOwnerCollectionScan&s){return !s.failed&&!s.truncated&&!s.cycle&&s.matches==1&&s.collection&&s.canonicalCollection;}
static void pluginOwnerEmitScanSummary(FILE*f,const PluginOwnerCollectionScan&s,uintptr_t base){
 fprintf(f,"{\"complete\":%s,\"walked\":%d,\"matches\":%d,\"truncated\":%s,\"query_failed\":%s,\"cycle\":%s,\"total_node_budget\":" BRIDGE_CEILING_NODES_TEXT ",\"depth_budget\":" BRIDGE_CEILING_DEPTH_TEXT ",\"per_container_child_limit\":null,\"truncation_reason\":",pluginOwnerCollectionComplete(s)?"true":"false",s.walked,s.matches,s.truncated?"true":"false",s.failed?"true":"false",s.cycle?"true":"false");jsonString(f,s.truncationReason);fputs(",\"first_failure\":",f);pluginOwnerEmitFailure(f,s,base);fputc('}',f);
}
static BridgeUnknown*pluginOwnerExistingLane(PluginOwnerCollectionScan&s,int observedKey,uintptr_t base){if(!pluginOwnerCollectionComplete(s))return nullptr;if(!automationMethodRvaV2(s.collection,3,base,automation1530::collectionLookup)){s.failed=true;return nullptr;}using Lookup=BridgeUnknown*(*)(void*,const char*,int,bool);auto borrowed=slot<Lookup>(s.collection,3)(s.collection,s.relativeIdentifier,observedKey,false);if(!borrowed)return nullptr;BridgeUnknown*g=nullptr;auto qr=borrowed->query(genericEventID,(void**)&g);if(qr!=OK||!g){if(g)g->release();s.failed=true;return nullptr;}return g;}
static BridgeUnknown*pluginOwnerLaneDescriptor(BridgeUnknown*lane,bool&typed){typed=false;if(!lane)return nullptr;BridgeUnknown*view=nullptr,*descriptor=nullptr;auto qr=lane->query(automationLaneIID,(void**)&view);if(qr==OK&&view&&automationLaneExactRole(lane,view)){typed=true;auto raw=slot<BridgeUnknown*(*)(void*)>(view,3)(view);descriptor=pluginLaneCanonical(raw);if(raw)raw->release();}if(view)view->release();return descriptor;}
static int pluginOwnerResolveSDK(BridgeUnknown*controller,int count,uint32_t wanted){int index=-1;for(int i=0;i<count;++i){ControllerParameterInfo info{};if(slot<Result(*)(void*,int,ControllerParameterInfo*)>(controller,9)(controller,i,&info)!=OK)return -1;if(info.id==wanted){if(index>=0)return -1;index=i;}}return index;}
#include "plugin-lane-codec-observation.hpp"
static void pluginLaneEmitStoredPointFrame(FILE*,BridgeUnknown*,BridgeUnknown*,bool);
static void mixerParameterOwnerKeyObservation(FILE*f,void*channels,const MixerAutomationBindingRequest&request,const StripStandardTarget&target,void*unit,uint32_t wanted,int count){
 fputs(",\"parameter_owner_key_observation\":{",f);fprintf(f,"\"parameter_id\":%u,\"lookup_create\":false,\"scope\":\"constructor_bound_controller_owner_formal_relative_parent_collection\"",wanted);
 auto finish=[&](const char*why){fputs(",\"status\":",f);jsonString(f,why);fputs(",\"association_verified\":false,\"owner_key_lookup_verified\":false,\"stored_points_read\":false,\"writer_available\":false}",f);};
 if(!pluginOwnerKeyConstructorProfile()||!automationLaneProfileVerified()){finish("unsupported_constructor_or_lane_profile");return;}
 int index=pluginOwnerResolveSDK(target.controller,count,wanted);if(index<0||!unit){finish("unique_SDK_parameter_or_unit_unavailable");return;}
 BridgeUnknown*access=nullptr;auto aq=((BridgeUnknown*)target.node)->query(controllerAccessIID,(void**)&access);void*againUnit=nullptr;bool accessValid=aq==OK&&access&&mixerAutomationBindingOwner(access,&againUnit)&&againUnit==unit;
 if(!accessValid){if(access)access->release();finish("independent_controller_owner_unavailable");return;}
 uintptr_t expectedOwner=(uintptr_t)access-controller_owner1530::accessOffset;auto before=mixerAutomationReadBindingSDK(unit,target.controller,index,count,wanted,expectedOwner,(uintptr_t)GetModuleHandleW(nullptr));auto fields=pluginOwnerKeyFields((void*)before.nativeNodeToken,expectedOwner,wanted,(uintptr_t)GetModuleHandleW(nullptr));
 fprintf(f,",\"resolved_sdk_index\":%d,\"actual_native_key\":%u,\"actual_mirror_key\":%u,\"actual_binding_owner\":\"%llx\",\"independent_controller_complete\":\"%llx\",\"constructor_binding_crossjoin\":%s",index,fields.key,fields.mirror,(unsigned long long)fields.owner,(unsigned long long)expectedOwner,fields.complete?"true":"false");
 if(!before.explicitSDKJoinVerified||!fields.complete||!before.nativeSDKReadable||before.nativeParamID!=wanted){access->release();finish("actual_constructor_binding_owner_key_mismatch");return;}
 auto owner=pluginLaneCanonical((BridgeUnknown*)fields.owner);auto independentlyOwned=pluginLaneCanonical((BridgeUnknown*)expectedOwner);if(!owner||owner!=independentlyOwned){if(owner)owner->release();if(independentlyOwned)independentlyOwned->release();access->release();finish("controller_owner_canonical_crossjoin_failed");return;}
 BridgeUnknown*ownerAccess=nullptr,*directCollection=nullptr;auto oq=((BridgeUnknown*)fields.owner)->query(automationOwnerAccessIID,(void**)&ownerAccess);auto cq=((BridgeUnknown*)fields.owner)->query(automationOwnerCollectionIID,(void**)&directCollection);
 fprintf(f,",\"owner_canonical\":\"%llx\",\"formal_owner_access_QI_result\":%d,\"formal_direct_collection_QI_result\":%d",(unsigned long long)owner,(int)oq,(int)cq);if(oq==OK&&ownerAccess){uintptr_t ov=0;automationOwnerGateWord((uintptr_t)ownerAccess,ov);fprintf(f,",\"formal_owner_access_VT\":\"%llx\",\"formal_owner_access_methods\":[",(unsigned long long)ov);const int indexes[]={3,5,6,7,8,12};for(int i=0;i<6;++i){uintptr_t method=0;automationOwnerGateWord(ov+indexes[i]*8,method);if(i)fputc(',',f);fprintf(f,"{\"slot\":%d,\"code_token\":\"%llx\"}",indexes[i],(unsigned long long)method);}fputc(']',f);}bool roleQueriesValid=((oq==OK&&ownerAccess)||(oq==NO_INTERFACE&&!ownerAccess))&&((cq==OK&&directCollection)||(cq==NO_INTERFACE&&!directCollection));if(ownerAccess)ownerAccess->release();if(directCollection)directCollection->release();if(!roleQueriesValid){owner->release();independentlyOwned->release();access->release();finish("formal_owner_role_query_failed");return;}
 auto project=currentProjectOwned();BridgeUnknown*g=nullptr;if(!project||project->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();if(project)project->release();owner->release();independentlyOwned->release();access->release();finish("project_generic_unavailable");return;}
 {const uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);PluginOwnerCollectionScan a,b;a.target=b.target=owner;pluginOwnerCollectionWalk(g,0,base,a);auto lane=pluginOwnerExistingLane(a,(int)fields.key,base);BridgeUnknown*laneIdentity=pluginLaneCanonical(lane);bool typed=false;auto descriptor=pluginOwnerLaneDescriptor(lane,typed);
 pluginOwnerCollectionWalk(g,0,base,b);auto afterLane=pluginOwnerExistingLane(b,(int)fields.key,base);auto afterLaneIdentity=pluginLaneCanonical(afterLane);bool afterTyped=false;auto afterDescriptor=pluginOwnerLaneDescriptor(afterLane,afterTyped);auto after=mixerAutomationReadBindingSDK(unit,target.controller,index,count,wanted,expectedOwner,(uintptr_t)GetModuleHandleW(nullptr));auto afterFields=pluginOwnerKeyFields((void*)after.nativeNodeToken,expectedOwner,wanted,base);auto afterProject=currentProjectOwned();
 bool diagnosticsStable=a.parsedTargetToken==b.parsedTargetToken&&a.baseOwner==b.baseOwner&&a.pathOutside==b.pathOutside&&a.parsedOther==b.parsedOther&&a.parserMissing==b.parserMissing&&!strcmp(a.targetIdentifier,b.targetIdentifier)&&!strcmp(a.baseIdentifier,b.baseIdentifier)&&!strcmp(a.relativeIdentifier,b.relativeIdentifier)&&a.emptyOwners==b.emptyOwners&&a.nonTargets==b.nonTargets&&a.targetEmptyCollections==b.targetEmptyCollections&&a.failureStage==b.failureStage&&a.failureQI==b.failureQI&&a.failureDepth==b.failureDepth&&a.failureGenericVT==b.failureGenericVT&&a.failureIdentityVT==b.failureIdentityVT&&a.failureSlot6==b.failureSlot6&&a.failureSlot7==b.failureSlot7;for(int i=0;i<8;++i)diagnosticsStable=diagnosticsStable&&a.failurePath[i]==b.failurePath[i];
 bool preserved=diagnosticsStable&&afterProject==project&&mixerAutomationBindingSame(channels,request,target)&&slot<int(*)(void*)>(target.controller,8)(target.controller)==count&&pluginOwnerResolveSDK(target.controller,count,wanted)==index&&mixerAutomationBindingRowSame(before,after)&&pluginOwnerKeyFieldsSame(fields,afterFields)&&a.walked==b.walked&&a.matches==b.matches&&a.failed==b.failed&&a.truncated==b.truncated&&a.cycle==b.cycle&&a.canonicalCollection==b.canonicalCollection&&laneIdentity==afterLaneIdentity&&typed==afterTyped&&descriptor==afterDescriptor;
 bool lookupVerified=preserved&&pluginOwnerCollectionComplete(a)&&pluginOwnerCollectionComplete(b);
 fprintf(f,",\"relative_owner_parser_crossjoin_verified\":%s,\"parsed_target_owner_canonical\":\"%llx\",\"lookup_base_owner_canonical\":\"%llx\",\"paths_outside_base\":%d,\"parsed_other_owner_records\":%d,\"relative_owner_not_found_records\":%d,\"target_absolute_identifier\":",a.matches>0?"true":"false",(unsigned long long)a.parsedTargetToken,(unsigned long long)a.baseOwner,a.pathOutside,a.parsedOther,a.parserMissing);jsonString(f,a.targetIdentifier);fputs(",\"base_absolute_identifier\":",f);jsonString(f,a.baseIdentifier);fputs(",\"lookup_relative_identifier\":",f);jsonString(f,a.relativeIdentifier);
 fprintf(f,",\"empty_owner_records\":%d,\"non_target_owner_records\":%d,\"matching_owner_empty_collection_records\":%d,\"first_failure\":",a.emptyOwners,a.nonTargets,a.targetEmptyCollections);pluginOwnerEmitFailure(f,a,base);fputs(",\"after_first_failure\":",f);pluginOwnerEmitFailure(f,b,base);bool verified=lookupVerified&&lane&&typed&&laneIdentity&&descriptor;
 fprintf(f,",\"owner_collection_match_count\":%d,\"owner_collection_walked\":%d,\"traversal_complete\":%s,\"truncated\":%s,\"cycle\":%s,\"query_failed\":%s,\"collection_canonical\":\"%llx\",\"existing_lane_present\":%s,\"typed_lane_role_verified\":%s,\"lane_canonical\":\"%llx\",\"descriptor_canonical\":\"%llx\",\"unchanged\":%s,\"owner_key_lookup_verified\":%s,\"association_verified\":%s,\"status\":\"%s\",\"coverage\":\"one_actual_constructor_bound_parameter_exact_parser_controller_join_parent_collection\",\"writer_available\":false",a.matches,a.walked,!a.failed&&!a.truncated&&!a.cycle?"true":"false",a.truncated?"true":"false",a.cycle?"true":"false",a.failed?"true":"false",(unsigned long long)a.canonicalCollection,lane?"true":"false",typed?"true":"false",(unsigned long long)laneIdentity,(unsigned long long)descriptor,preserved?"true":"false",lookupVerified?"true":"false",verified?"true":"false",!lookupVerified?(!preserved?"owner_collection_changed":a.failed?"owner_collection_query_or_profile_failed":a.cycle?"owner_collection_cycle":a.truncated?"owner_collection_traversal_limit":a.matches>1?"ambiguous_relative_owner_collection_records":a.targetEmptyCollections?"matching_owner_has_no_instantiated_collection":a.matches==0?"relative_target_owner_collection_record_unavailable":"owner_collection_unavailable"):!lane?"qualified_owner_key_has_no_existing_lane":!verified?"existing_lane_role_or_descriptor_unsupported":"formal_owner_key_existing_lane_join");
 pluginLaneEmitCodecObservation(f,project,target.controller,(void*)before.nativeNodeToken,descriptor,before.info,before.normalized,after.normalized,verified,a,fields,lane);
 pluginLaneEmitStoredPointFrame(f,project,lane,verified);fputc('}',f);
 if(afterProject)afterProject->release();if(afterDescriptor)afterDescriptor->release();if(afterLaneIdentity)afterLaneIdentity->release();if(afterLane)afterLane->release();if(descriptor)descriptor->release();if(laneIdentity)laneIdentity->release();if(lane)lane->release();}g->release();project->release();owner->release();independentlyOwned->release();access->release();
}
