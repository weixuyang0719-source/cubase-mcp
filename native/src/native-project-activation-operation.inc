#include "project-reference-profile.hpp"
#pragma once
#include "native-project-activation-core.hpp"
#include "native-project-activation-binary.inc"
#include "native-project-activation-pending.inc"
struct NativeProjectActivationRuntime{
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);BridgeUnknown*refs[3]{};unsigned refsCount=0;bool brokerServiceAvailable=false;uintptr_t observedService=0;
 ~NativeProjectActivationRuntime(){while(refsCount)refs[--refsCount]->release();}
 uint32_t pid(){return GetCurrentProcessId();}bool profile(){return nativeProjectActivationWriterBinary(image);}
 NativeActivationPending pending(){return collectNativeActivationPending();}
 project_activation_candidate::Snapshot snapshot(){
  // One fresh registry read per invocation. Do not hold any page metadata
  // between the two project checks or across a client operation.
  project_activation_candidate::Snapshot s{};
  auto read=[&]{NativeRegionCacheScope regions;s=project_activation_candidate::acquire(image,nativeWindowContextRead);};
  if(!nativeGuardedWindow(read,"activation_registry_snapshot")){observedService=0;return {};}
  observedService=s.available?s.service:0;return s;
 }
 bool brokerAvailable(){return brokerServiceAvailable;}
 uintptr_t brokerRoot(){brokerServiceAvailable=false;using Lookup=Result(*)(void*,const unsigned char*,void**);using Current=BridgeUnknown*(*)(void*);BridgeUnknown*service=nullptr;if(!liveBroker)return 0;auto q=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,(void**)&service);if(q!=OK||!service){if(service)service->release();return 0;}void*vt=nullptr,*get=nullptr;bool typed=(uintptr_t)service==observedService&&nativePointerAt(service,0,&vt)&&(uintptr_t)vt==image+0x61e6b28&&nativePointerAt(vt,5*8,&get)&&(uintptr_t)get==image+0x3228ff0;uintptr_t identity=0;if(typed){auto root=slot<Current>(service,5)(service);void*rootVt=nullptr;if(!root||(nativePointerAt(root,0,&rootVt)&&(uintptr_t)rootVt==image+0x61d9160)){brokerServiceAvailable=true;identity=(uintptr_t)root;}}service->release();return identity;}
 bool brokerMatches(uintptr_t expectedRoot){const auto root=brokerRoot();return brokerAvailable()&&root==expectedRoot;}
 bool retain(uintptr_t p,uintptr_t vtRva,uintptr_t addRva,uintptr_t releaseRva){if(!p||refsCount==3)return false;void*vt=nullptr,*a=nullptr,*r=nullptr;if(!nativePointerAt((void*)p,0,&vt)||(uintptr_t)vt!=image+vtRva||!nativePointerAt(vt,8,&a)||(uintptr_t)a!=image+addRva||!nativePointerAt(vt,16,&r)||(uintptr_t)r!=image+releaseRva)return false;auto ref=(BridgeUnknown*)p;ref->addRef();refs[refsCount++]=ref;return true;}
 bool pin(uintptr_t manager,uintptr_t target,uintptr_t previous){using namespace project_reference_profile;return binary(nativeWindowContextRead,image)&&retain(manager,managerVT,managerAdd,managerRelease)&&retain(target,rootVT,rootAdd,rootRelease)&&(!previous||previous==target||retain(previous,rootVT,rootAdd,rootRelease));}
 bool invoke(uintptr_t manager,uintptr_t target){return ((bool(*)(void*,void*))(image+0x3227ec0))((void*)manager,(void*)target);}
};
#ifndef NATIVE_ACTIVATION_RUNTIME
#define NATIVE_ACTIVATION_RUNTIME NativeProjectActivationRuntime
#endif
static void emitNativeActivationPending(FILE*f,const NativeActivationPending&p){fputc('[',f);for(unsigned i=0;i<p.count;++i){if(i)fputc(',',f);fputs("{\"kind\":",f);jsonString(f,p.names[i]);fprintf(f,",\"receipt_id\":%llu",(unsigned long long)p.receiptIds[i]);if(!strcmp(p.names[i],"midi_family_order_compensation_owned_or_unknown")){fputs(",\"compensation_receipt\":",f);jsonString(f,family_order_comp::pendingToken());}fputc('}',f);}fputc(']',f);}
static void emitNativeActivationRegistry(FILE*f,const project_activation_candidate::Snapshot&s){fprintf(f,"{\"available\":%s,\"busy\":%s,\"blocked\":%s,\"manager\":\"%llx\",\"active_project_root\":\"%llx\",\"error\":",s.available?"true":"false",s.busy?"true":"false",s.blocked?"true":"false",(unsigned long long)s.manager,(unsigned long long)s.activeRoot);jsonString(f,s.error);fputs(",\"open_projects\":[",f);if(s.available)for(int i=0;i<s.count;++i){if(i)fputc(',',f);fprintf(f,"{\"project_root_token\":\"%llx\",\"project_object_token\":\"%llx\",\"active\":%s}",(unsigned long long)s.rows[i].root,(unsigned long long)s.rows[i].object,s.rows[i].active?"true":"false");}fputs("]}",f);}
static void emitNativeOrdinaryEditDisposition(FILE*f){
 // Versioned inventory qualification remains mandatory. This capability list
 // advertises only the independently reviewed edit domains in this build.
 fputs(",\"plugin_recovery_edit_domains\":[\"ordinary_content\",\"mixer_automation\",\"mixer_routing\",\"mixer_parameter\"]",f);
 auto view=collectNativeOrdinaryEditInventory();auto&c=view.context;
 fprintf(f,",\"ordinary_edit_scope\":{\"version\":1,\"root\":\"%llx\",\"control_epoch\":\"%llx\",\"current_owner_verified\":%s}",(unsigned long long)c.root,(unsigned long long)c.epoch,view.ownerVerified?"true":"false");
 fprintf(f,",\"ordinary_edit_blocking_receipt_count\":%u,\"ordinary_edit_blocking_receipts\":",view.blockers.count);emitNativeActivationPending(f,view.blockers);
 fprintf(f,",\"ordinary_edit_inventory_overflow\":%s,\"known_plugin_recovery_receipts\":[",view.blockers.overflow||view.recoveries.overflow?"true":"false");
 for(unsigned i=0;i<view.recoveries.count;++i){if(i)fputc(',',f);fputs("{\"kind\":",f);jsonString(f,view.recoveries.names[i]);
  bool instrument=!strcmp(view.recoveries.names[i],"instrument_load_retained_receipt");
  fprintf(f,",\"receipt_id\":%llu,\"original_receipt\":\"%llx-%llu\",\"owner_root\":\"%llx\",\"load_verified_and_journal_committed\":true,\"cleanup_ownership_preserved\":true,\"recovery_eligibility_rechecked\":false,\"instrument_instance_identity_captured\":%s,\"native_undo_verified\":false}",(unsigned long long)view.recoveries.receiptIds[i],(unsigned long long)c.epoch,(unsigned long long)view.recoveries.receiptIds[i],(unsigned long long)c.root,instrument?"false":"true");
 }
 fputs("]",f);
}

static void inspectNativeProjectActivationGate(FILE*f){NATIVE_ACTIVATION_RUNTIME runtime;auto a=runtime.snapshot();auto broker=runtime.brokerRoot();auto b=runtime.snapshot();auto pending=runtime.pending();bool stable=nativeActivationSameRegistry(a,b)&&runtime.brokerAvailable();fprintf(f,"\"ok\":%s,\"read_only\":true,\"broker_project_root\":\"%llx\",\"broker_matches_active_root\":%s,\"registry_stable\":%s,\"pending_receipt_count\":%u,\"pending_receipts\":",stable&&broker==a.activeRoot?"true":"false",(unsigned long long)broker,stable&&broker==a.activeRoot?"true":"false",stable?"true":"false",pending.count);emitNativeActivationPending(f,pending);emitNativeOrdinaryEditDisposition(f);fprintf(f,",\"broker_service_available\":%s",runtime.brokerAvailable()?"true":"false");fprintf(f,",\"pending_inventory_overflow\":%s,\"activation_called\":false,\"window_focus_is_not_activation\":true,\"registry\":",pending.overflow?"true":"false");emitNativeActivationRegistry(f,a);fputc('}',f);}
static bool activateNativeProjectIfUniquePendingOwner(FILE* f, const NativeActivationRequest& req);
static void activateNativeProject(FILE*f,const char*argument){NativeActivationRequest req;if(!parseNativeActivationRequest(argument,req)){controlError(f,"invalid_native_project_activation_wire");return;}NATIVE_ACTIVATION_RUNTIME runtime;if(runtime.pending().any()&&activateNativeProjectIfUniquePendingOwner(f,req))return;NativeActivationResult r;executeNativeProjectActivation(req,runtime,r);fprintf(f,"\"ok\":%s,\"activation_called\":%s,\"native_returned\":",r.ok?"true":"false",r.invoked?"true":"false");if(r.invoked)fputs(r.nativeReturned?"true":"false",f);else fputs("null",f);fprintf(f,",\"native_call_count\":%u,\"identity_effect_verified\":%s,\"effect_verified\":%s,\"changed\":%s,\"transition_pending\":%s,\"target_project_root\":\"%llx\",\"expected_active_project_root\":\"%llx\",\"pending_receipt_count\":%u,\"pending_receipts\":",r.invoked?1u:0u,r.identityEffectVerified?"true":"false",r.ok?"true":"false",r.changed?"true":"false",r.transitionPending?"true":"false",(unsigned long long)req.targetRoot,(unsigned long long)req.expectedActiveRoot,r.pending.count);emitNativeActivationPending(f,r.pending);fprintf(f,",\"pending_inventory_overflow\":%s,\"error\":",r.pending.overflow?"true":"false");jsonString(f,r.error);fprintf(f,",\"open_project_set_preserved\":%s",r.openProjectSetPreserved?"true":"false");fputs(",\"before\":",f);emitNativeActivationRegistry(f,r.before);fputs(",\"after\":",f);emitNativeActivationRegistry(f,r.after);fputs(",\"receipts_cleared\":false,\"automatic_retry\":false,\"automatic_rollback\":false,\"window_focus_required\":false,\"window_focus_changed\":false,\"save_called\":false,\"close_called\":false,\"undo_called\":false,\"history_command_submitted\":false}",f);}
