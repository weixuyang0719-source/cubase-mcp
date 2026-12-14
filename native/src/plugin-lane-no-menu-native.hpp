#pragma once
#include "plugin-lane-no-menu-core.hpp"
// Include AFTER existing automation-native-owner-existing-v3.inc.
// Reuses PluginOwnerCollectionScan; no parallel controller/owner resolver.
static bool pluginLaneCreateSourceProfile(uintptr_t base){
 static constexpr const auto& lookup = ::compat_pins::tokens.k1008;
 static constexpr const auto& branch = ::compat_pins::tokens.k1009;
 static constexpr const auto& factory = ::compat_pins::tokens.k1010;
 if(!readableNative((void*)(base+0x2251460),sizeof(factory))|| compat_pins::compare((void*)(base+0x2251460),factory,sizeof(factory)))return false;
 static constexpr const auto& dispatch = ::compat_pins::tokens.k1011;
 if(!readableNative((void*)(base+0x2251810),sizeof(dispatch))|| compat_pins::compare((void*)(base+0x2251810),dispatch,sizeof(dispatch)))return false;
 return readableNative((void*)(base+0x2257760),sizeof(lookup))&&! compat_pins::compare((void*)(base+0x2257760),lookup,sizeof(lookup))&&readableNative((void*)(base+0x2257792),sizeof(branch))&&! compat_pins::compare((void*)(base+0x2257792),branch,sizeof(branch));
}
// Call only AFTER the same native callback revalidates SDK fields and both
// current PluginOwnerCollectionScans, plus exact original insertion receipt.
// Existing collection and baseOwner are held by that proven scan.
static BridgeUnknown*pluginLaneCreateFromQualifiedScan(PluginOwnerCollectionScan&s,int observedKey,uintptr_t base,bool&called){
 called=false;if(!pluginOwnerCollectionComplete(s)||!s.collection||!s.baseOwner||!s.target||s.parsedTargetToken!=(uintptr_t)s.target||observedKey<0||!pluginLaneCreateSourceProfile(base)||!automationMethodRvaV2(s.collection,3,base,automation1530::collectionLookup))return nullptr;
 using Lookup=BridgeUnknown*(*)(void*,const char*,int,bool);
 auto f=slot<Lookup>(s.collection,3);auto prior=f(s.collection,s.relativeIdentifier,observedKey,false);
 if(prior)return nullptr; // existing lane must never be touched or re-owned.
 called=true;auto borrowed=f(s.collection,s.relativeIdentifier,observedKey,true);
 BridgeUnknown*g=nullptr;auto qr=borrowed?borrowed->query(genericEventID,(void**)&g):NO_INTERFACE;
 if(qr!=OK){if(g)g->release();return nullptr;}return g;
}
// Exact original insert receipt binding. Multiple completed plugin recoveries
// may coexist; the selected receipt still requires its original slot instance.
// Conflict classification and dependency identity are separate. Never consumes it.
struct PluginLaneOwnedFixture {
 uint64_t number=0,epoch=0;int index=-1;BridgeUnknown*project=nullptr,*channel=nullptr,*instance=nullptr;NativePluginUID cid={};
 ~PluginLaneOwnedFixture(){if(instance)instance->release();if(channel)channel->release();if(project)project->release();}
 // Identity-only binding supports the point receipt's own capture callback.
 // Callers must separately qualify transaction conflicts before mutation.
 bool bindRecord(void*channels,const MixerAutomationBindingRequest&r,const StripStandardTarget&t,uint64_t receiptNumber){
  if(project||!receiptNumber||!r.inserts||r.target.child||r.target.epoch!=controlEpoch)return false;
  PluginReceipt*found=nullptr;unsigned matches=0;for(auto&x:pluginReceipts)if(x.number==receiptNumber&&x.epoch==r.target.epoch){++matches;found=&x;}
  if(matches!=1||!found||!found->loadVerifiedAndJournalCommitted||found->index!=r.target.slot||!found->project||!found->channel||!found->instance)return false;
  auto p=pluginCurrentProjectIdentity();auto c=pluginStandardIdentity((BridgeUnknown*)t.channel);auto i=pluginStandardIdentity((BridgeUnknown*)t.node);
  bool same=p&&c&&i&&p==found->project&&c==found->channel&&i==found->instance&&i==t.nodeIdentity&&pluginResolveChannel(channels,r.target.serial,found->channel)==t.channel;
  if(!same){if(i)i->release();if(c)c->release();if(p)p->release();return false;}
  project=p;channel=c;instance=i;number=found->number;epoch=found->epoch;index=found->index;cid=found->cid;return true;
 }
 bool bind(void*channels,const MixerAutomationBindingRequest&r,const StripStandardTarget&t,uint64_t receiptNumber){
  return !collectNativeEditPending(NativeEditConflictDomain::MixerAutomation).any()&&bindRecord(channels,r,t,receiptNumber);
 }
 bool recordExact(void*channels,const MixerAutomationBindingRequest&r,const StripStandardTarget&t){
  if(!project||epoch!=controlEpoch||!pluginSameProject(project)||!mixerAutomationBindingSame(channels,r,t))return false;
  unsigned matches=0;for(auto&x:pluginReceipts)if(x.number==number&&x.epoch==epoch){
   if(!x.loadVerifiedAndJournalCommitted||x.index!=index||x.project!=project||x.channel!=channel||x.instance!=instance|| compat_pins::compare(&x.cid,&cid,sizeof(cid)))return false;
   ++matches;
  }
  return matches==1;
 }
 bool stillExact(void*channels,const MixerAutomationBindingRequest&r,const StripStandardTarget&t){
  return !collectNativeEditPending(NativeEditConflictDomain::MixerAutomation).any()&&recordExact(channels,r,t);
 }
};
struct PluginLaneCreatePilotResult {bool originalFixtureQualified=false,createCalled=false,typedEmptyLane=false,lookupIdentityVerified=false,originalReceiptPreserved=false;BridgeUnknown*lane=nullptr;BridgeUnknown*descriptor=nullptr;~PluginLaneCreatePilotResult(){if(descriptor)descriptor->release();if(lane)lane->release();}};
// Internal operation-ready primitive. Caller must run the existing SDK-field/
// relative-scan before/after guard and complete parameter/tree/slot snapshots.
// Returned refs remain held until those captures finish. No automatic Undo/clear.
static void pluginLaneCreateOwnedFixturePrimitive(void*channels,const MixerAutomationBindingRequest&r,const StripStandardTarget&t,PluginOwnerCollectionScan&qualified,int observedKey,uint64_t loadReceipt,uintptr_t base,PluginLaneCreatePilotResult&out){
 PluginLaneOwnedFixture fixture;if(!fixture.bind(channels,r,t,loadReceipt)||!fixture.stillExact(channels,r,t))return;
 out.originalFixtureQualified=true;out.lane=pluginLaneCreateFromQualifiedScan(qualified,observedKey,base,out.createCalled);
 out.originalReceiptPreserved=fixture.stillExact(channels,r,t);if(!out.lane)return;
 bool typed=false;out.descriptor=pluginOwnerLaneDescriptor(out.lane,typed);if(!typed||!out.descriptor)return;
 auto it=slot<BridgeUnknown*(*)(void*)>(out.lane,28)(out.lane);out.typedEmptyLane=it&&slot<bool(*)(void*)>(it,4)(it);if(it)it->release();
 auto again=pluginOwnerExistingLane(qualified,observedKey,base);auto a=pluginLaneCanonical(out.lane);auto z=pluginLaneCanonical(again);out.lookupIdentityVerified=a&&z&&a==z;if(a)a->release();if(z)z->release();if(again)again->release();
}
