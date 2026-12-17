#pragma once
#include "instrument-parameter-identity-binding.hpp"
// Definition follows the accepted formal Instrument session and receiver helpers.
// Shared metadata/conversion callers see only StripStandardTarget and use the same
// SDK engines as Insert/Strip. No Instrument automation lane/writer is enabled here.
static bool mixerInstrumentParameterAcquireBound(void*channels,const StripStandardSelector&s,StripStandardTarget&out,const char**error,instrument_parameter_binding::Binding*binding,bool allowRunningTransport){
 if(binding)*binding={};
 out={};static thread_local std::string diagnostic;
 auto fail=[&](const char*e){stripStandardRelease(out);diagnostic=e;if(error)*error=diagnostic.c_str();return false;};
 if(s.epoch!=controlEpoch||!s.serial||s.slot!=0||s.child!=0)return fail("fresh_Instrument_scope_slot0_child0_required");
 void*channel=pluginResolveChannel(channels,s.serial);if(!channel)return fail("exact_Mixer_Instrument_channel_unavailable");
 BridgeUnknown*canonical=pluginStandardIdentity((BridgeUnknown*)channel);BridgeUnknown*project=currentProjectOwned();
 struct Release{BridgeUnknown*a,*b;~Release(){if(a)a->release();if(b)b->release();}}release{canonical,project};
 if(!canonical||!project)return fail("formal_project_and_channel_identity_required");
 auto tree=project_track_tree::captureOwners(project);if(!tree.complete)return fail("complete_typed_Instrument_track_directory_required");
 auto read=[](uintptr_t a,void*d,size_t n){return nativeWindowContextRead(a,d,n);};auto image=(uintptr_t)GetModuleHandleW(nullptr);
 uintptr_t track=0;unsigned matches=0;
 for(auto&n:tree.nodes)if(n.track&&n.type.verified&&!strcmp(n.type.type->kind,"native_instrument_track_event")){
  vst_instrument_routing::Instrument receiver;std::string why;
  // D152: reuse only Windows region checks during one pure receiver read.
  // End the scope before any COM, error cleanup or the next receiver.
  bool valid=false;
  { NativeRegionCacheScope regions; valid=vst_instrument_routing::receiver(read,image,n.id,n.type.primary,receiver,why); }
  if(!valid)return fail("formal_Instrument_receiver_directory_incomplete");
  BridgeUnknown*identity=pluginStandardIdentity((BridgeUnknown*)receiver.channel);if(!identity)return fail("formal_Instrument_channel_identity_unavailable");
  bool same=identity==canonical;identity->release();if(same){if(receiver.empty)return fail("formal_Instrument_slot_is_empty");track=n.id;++matches;}
 }
 if(matches!=1)return fail("unique_formal_Instrument_to_Mixer_identity_join_required");
 project_track_tree::TrackRoute route;
 if(!route.bind(tree,track))return fail("formal_Instrument_owner_path_required");
 char scope[180]{};sprintf_s(scope,"expected_pid=%u:expected_root=%llx:track_ref=%llx",GetCurrentProcessId(),(unsigned long long)(uintptr_t)project,(unsigned long long)track);
 bool acquired=false;std::string reason;
 instrument_preset_state_native::withSession(nullptr,scope,[&](auto&,const vst_instrument_routing::Instrument&target,BridgeUnknown*ownedProject,auto&current,auto&memory,uintptr_t base,uint64_t){
  // withSession checked current() immediately before this callback.
  // The intervening work only formats a verified UID and constructs closures.
  // Keep the exact channel join and the full current() after official QI.
  if(!instrument_state_return_operation::resolvedChannelCanonicalMatches((void*)target.channel,canonical)){reason="Instrument_target_changed_before_parameter_QI";return;}
  auto roles=[&]{ NativeRegionCacheScope regions; return instrument_state_reader::borrowed(memory,base,target); }();instrument_state_reader::NativeOps interfaces(current);uintptr_t component=0,controller=0;
  if(!roles.complete||!interfaces.acquireOfficial(roles,component,controller)){reason="qualified_formal_Instrument_official_controller_required";return;}
  out.project=pluginStandardIdentity(ownedProject);out.channel=channel;out.node=(void*)target.device;out.nodeIdentity=pluginStandardIdentity((BridgeUnknown*)target.device);
  out.controller=interfaces.controller;interfaces.controller=nullptr;out.controllerIdentity=pluginStandardIdentity(out.controller);out.controllerQI=0;out.controllerSource="formal_Instrument_receiver_standard_IEditController";
  out.instrumentTrack=track;out.instrumentPrimary=target.primary;out.receiverChannel=target.channel;
  acquired=out.project&&out.nodeIdentity&&out.controllerIdentity&&current();if(!acquired)reason="Instrument_owner_or_official_controller_identity_changed";
  if(acquired&&binding){
   binding->track=track;binding->primary=target.primary;binding->channelRaw=target.channel;binding->channelCanonical=(uintptr_t)canonical;binding->deviceRaw=target.device;binding->deviceCanonical=(uintptr_t)out.nodeIdentity;
   binding->identityComplete=binding->track&&binding->primary&&binding->channelRaw&&binding->channelCanonical&&binding->deviceRaw&&binding->deviceCanonical;
   vst_instrument_routing::Instrument full;std::string why;
   binding->inputsComplete=vst_instrument_routing::instrument(memory,base,track,target.primary,full,why)&&!full.empty&&full.device==target.device&&full.channel==target.channel;
   if(binding->inputsComplete){for(size_t i=0;i<full.inputs.size();++i)binding->inputs.push_back({full.inputs[i].self.id,full.inputs[i].self.owner,full.busIndices[i],full.channelCounts[i]});}
   else binding->inputError=why.empty()?"formal_input_directory_unqualified":why;
  }

 },&reason,true,allowRunningTransport,&route);
 if(!acquired)return fail(reason.empty()?"formal_Instrument_parameter_session_unavailable":reason.c_str());
 if(error)*error=nullptr;return true;
}

static bool mixerInstrumentParameterAcquire(void*channels,const StripStandardSelector&s,StripStandardTarget&out,const char**error){return mixerInstrumentParameterAcquireBound(channels,s,out,error,nullptr);}

// Within one synchronous GUI dispatch only. The owning batch keeps its qualified
// project, device and controller alive. Rejoin this receiver, not every track in
// the project. On any discrepancy the caller takes the full acquisition path.
static bool reacquireInstrumentBatchTarget(void* channels, const StripStandardSelector& s,
                                          const StripStandardTarget& held, StripStandardTarget& out) {
 if(!held.instrumentTrack || !held.instrumentPrimary || !held.receiverChannel || !held.project ||
    !held.nodeIdentity || !held.controllerIdentity || s.epoch!=controlEpoch || !s.serial) return false;
 auto current=[&]() {
  auto* project=pluginCurrentProjectIdentity();
  const bool same=project && project==held.project;
  if(project)project->release();
  return same && pluginResolveChannel(channels,s.serial)==held.channel;
 };
 if(!current())return false;
 const char* error=nullptr;
 auto* root=currentProjectOwned();
 auto* history=root ? checkedProjectHistory(root,&error) : nullptr;
 const bool available=history && partLengthHistoryTransitionBinary(history) &&
                      !bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history));
 if(root)root->release();
 if(!available)return false;
 const auto base=(uintptr_t)GetModuleHandleW(nullptr);
 auto memory=[](uintptr_t a,void*d,size_t n){return nativeWindowContextRead(a,d,n);};
 vst_instrument_routing::Instrument live;std::string why;
 if(![&]{ NativeRegionCacheScope regions; return vst_instrument_routing::receiver(memory,base,held.instrumentTrack,held.instrumentPrimary,live,why); }() ||
    live.empty || live.channel!=held.receiverChannel || live.device!=(uintptr_t)held.node) return false;
 auto roles=[&]{ NativeRegionCacheScope regions; return instrument_state_reader::borrowed(memory,base,live); }();
 instrument_state_reader::NativeOps interfaces(current);
 uintptr_t component=0,controller=0;
 if(!roles.complete || !interfaces.acquireOfficial(roles,component,controller))return false;
 out.project=pluginCurrentProjectIdentity();out.node=held.node;out.channel=held.channel;
 out.nodeIdentity=pluginStandardIdentity((BridgeUnknown*)out.node);
 out.controller=interfaces.controller;interfaces.controller=nullptr;
 out.controllerIdentity=pluginStandardIdentity(out.controller);
 if(out.project==held.project && out.nodeIdentity==held.nodeIdentity &&
    out.controllerIdentity==held.controllerIdentity && current())return true;
 stripStandardRelease(out);return false;
}
// Read-only SDK metadata/value pages (binding op metadata_only=1) may observe a playing (not recording) project.
static bool mixerInstrumentParameterAcquireRead(void*channels,const StripStandardSelector&s,StripStandardTarget&out,const char**error,bool allowRunningTransport){return mixerInstrumentParameterAcquireBound(channels,s,out,error,nullptr,allowRunningTransport);}
