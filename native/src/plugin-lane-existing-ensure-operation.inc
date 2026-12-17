#pragma once
#include "bridge-edit-ambient.hpp"
// Include after channel-volume-lane-operation.inc. Reuse current owner/key and constructor.
#include "plugin-automation-section-core.hpp"
#include "plugin-target-guard.hpp"
struct ExistingPluginLaneEnsureScope {
 StripStandardTarget target;
 BridgeUnknown *access=nullptr,*owner=nullptr,*project=nullptr,*projectIdentity=nullptr,*generic=nullptr,*lane=nullptr,*descriptor=nullptr;
 ~ExistingPluginLaneEnsureScope(){if(descriptor)descriptor->release();if(lane)lane->release();if(generic)generic->release();if(projectIdentity)projectIdentity->release();if(project)project->release();if(owner)owner->release();if(access)access->release();stripStandardRelease(target);}
};
// currentProjectOwned() is the raw project interface/root token. The slot target
// retains standard FUnknown identity. They may be different subobject addresses.
struct ExistingPluginLaneProjectCheck {bool rawRootSame=false,canonicalSame=false;uintptr_t observedRaw=0,observedCanonical=0;};
static ExistingPluginLaneProjectCheck existingPluginLaneProjectCheck(BridgeUnknown*expectedRaw,BridgeUnknown*expectedCanonical){
 ExistingPluginLaneProjectCheck out;auto raw=currentProjectOwned();out.observedRaw=(uintptr_t)raw;
 out.rawRootSame=raw&&raw==expectedRaw;auto canonical=raw?pluginStandardIdentity(raw):nullptr;
 out.observedCanonical=(uintptr_t)canonical;out.canonicalSame=canonical&&expectedCanonical&&canonical==expectedCanonical;
 if(canonical)canonical->release();if(raw)raw->release();return out;
}
static void existingPluginLaneEmitParameterDiff(FILE*f,const PluginLaneParameterFrame&a,const PluginLaneParameterFrame&b,bool captureComplete){
 if(!captureComplete){fprintf(f,"\"parameter_diff\":{\"comparison_complete\":false,\"before_count\":%zu,\"current_allocated_count\":%zu,\"difference_count\":null,\"max_reported\":8,\"rows\":[],\"reason\":\"capture_incomplete_or_not_evaluated_no_unobserved_row_claim\"}",a.rows.size(),b.rows.size());return;}
 size_t differenceCount=0,shown=0,common=a.rows.size()<b.rows.size()?a.rows.size():b.rows.size();
 for(size_t i=0;i<common;++i)if(!stripStandardInfoEqual(a.rows[i].info,b.rows[i].info)||a.rows[i].value!=b.rows[i].value)++differenceCount;
 differenceCount+=a.rows.size()>common?a.rows.size()-common:b.rows.size()-common;
 fprintf(f,"\"parameter_diff\":{\"comparison_complete\":%s,\"before_count\":%zu,\"current_count\":%zu,\"difference_count\":%zu,\"max_reported\":8,\"rows\":[",captureComplete?"true":"false",a.rows.size(),b.rows.size(),differenceCount);
 for(size_t i=0;i<common&&shown<8;++i){const auto&x=a.rows[i];const auto&y=b.rows[i];bool meta=stripStandardInfoEqual(x.info,y.info);if(meta&&x.value==y.value)continue;
  if(shown++)fputc(',',f);fprintf(f,"{\"index\":%zu,\"before_parameter_id\":%u,\"current_parameter_id\":%u,\"value_equal\":%s,\"before_value\":%.17g,\"current_value\":%.17g,\"metadata_equal\":%s,\"flags_equal\":%s,\"unit_id_equal\":%s,\"step_count_equal\":%s,\"default_value_equal\":%s,\"title_equal\":%s,\"short_title_equal\":%s,\"units_equal\":%s}",i,x.info.id,y.info.id,x.value==y.value?"true":"false",x.value,y.value,meta?"true":"false",x.info.flags==y.info.flags?"true":"false",x.info.unitId==y.info.unitId?"true":"false",x.info.stepCount==y.info.stepCount?"true":"false",x.info.defaultNormalizedValue==y.info.defaultNormalizedValue?"true":"false",controllerLabelEqual(x.info.title,y.info.title)?"true":"false",controllerLabelEqual(x.info.shortTitle,y.info.shortTitle)?"true":"false",controllerLabelEqual(x.info.units,y.info.units)?"true":"false");
 }
 for(size_t i=common;i<(a.rows.size()>b.rows.size()?a.rows.size():b.rows.size())&&shown<8;++i){bool added=i>=a.rows.size();const auto&r=added?b.rows[i]:a.rows[i];if(shown++)fputc(',',f);fprintf(f,"{\"index\":%zu,\"state\":\"%s\",\"parameter_id\":%u,\"value\":%.17g}",i,added?"added":"removed",r.info.id,r.value);}
 fprintf(f,"],\"reported\":%zu,\"truncated\":%s,\"index_aligned_strict_comparison\":true}",shown,differenceCount>shown?"true":"false");
}
static bool existingPluginLaneSameScans(const PluginOwnerCollectionScan&a,const PluginOwnerCollectionScan&b){
 return pluginOwnerCollectionComplete(a)&&pluginOwnerCollectionComplete(b)&&a.target==b.target&&a.canonicalCollection==b.canonicalCollection&&a.baseOwner==b.baseOwner&&a.parsedTargetToken==b.parsedTargetToken&&!strcmp(a.relativeIdentifier,b.relativeIdentifier);
}
static bool existingPluginLaneSameIdentity(BridgeUnknown*a,BridgeUnknown*b){
 auto x=pluginLaneCanonical(a),y=pluginLaneCanonical(b);bool same=x&&y&&x==y;if(y)y->release();if(x)x->release();return same;
}
static void ensureExistingPluginParameterLaneWire(FILE*f,void*channels,uint64_t request,const char*op,bool profile,bool ui){
 auto fail=[&](const char*e){fputs("\"ok\":false,\"create_called\":false,\"mutation_submitted\":false,\"error\":",f);jsonString(f,e);fputc('}',f);};
 unsigned long long pid=0,root=0;unsigned allowCreate=2;int consumed=0;
 if(!op||sscanf(op,"ensure_plugin_parameter_automation_lane:expected_pid=%llu:expected_root=%llx:create_if_missing=%u:%n",&pid,&root,&allowCreate,&consumed)!=3||!consumed||!root||pid!=GetCurrentProcessId()||allowCreate>1){fail("fresh_explicit_PID_root_and_create_policy_required");return;}
 // D151 (plugin_target_identity_v1): optional "node=<hex>:controller=<hex>:" in front of the binding wire names the
 // instance the caller observed (pid and root are this operation's own head). Checked on the target acquired below,
 // before any owner/lane walk and long before the constructor; a different instance never gets a lane created.
 plugin_target_guard::Guard guard;guard.pid=pid;guard.root=root;int guardBytes=0;
 if(plugin_target_guard::parseNodeControllerPrefix(op+consumed,guard,guardBytes)){fail(plugin_target_guard::malformed);return;}
 guard.present=guardBytes>0;consumed+=guardBytes;
 MixerAutomationBindingRequest r;
 // Deploy 19: loaded Channel Strip modules (section=Strips, slot 0..5, child 0) share this ensure join; see
 // plugin_automation_section::writerScope for the measured owner/collection evidence.
 if(!mixerAutomationBindingParse(op+consumed,r,true)||!r.observeIdentity||!plugin_automation_section::writerScope(r.inserts,r.instrument,r.target.slot,r.target.child)||r.offset!=0||r.limit!=1||r.target.epoch!=controlEpoch){fail("only_exact_loaded_Insert_Instrument_or_Strip_parameter_supported");return;}
 fprintf(f,"\"section\":\"%s\",\"slot\":%d,",mixerParameterSection(r),r.target.slot);
 auto base=(uintptr_t)GetModuleHandleW(nullptr);
 if(!profile||!ui){fail("qualified_GUI_owner_profile_required");return;}
 auto pending=collectNativeEditPending(NativeEditConflictDomain::MixerAutomation);if(pending.overflow||pending.any()){fail("no_conflicting_transaction_required_plugin_recovery_preserved");return;}
 NativeTransportState transport;const char*why=nullptr;if(!readNativeTransport(transport,&why)){fail("transport_unreadable");return;}
 ExistingPluginLaneEnsureScope s;const char*error=nullptr;
 if(!mixerAutomationBindingAcquire(channels,r,s.target,&error)){fail(error);return;}
 if(guard.present){
  auto rootNow=currentProjectOwned();unsigned long long observedRoot=(unsigned long long)(uintptr_t)rootNow,observedNode=(unsigned long long)(uintptr_t)s.target.nodeIdentity,observedController=(unsigned long long)(uintptr_t)s.target.controllerIdentity;if(rootNow)rootNow->release();
  if(auto changed=plugin_target_guard::compare(guard,GetCurrentProcessId(),observedRoot,observedNode,observedController)){plugin_target_guard::emitRefusalMembers(f,guard,GetCurrentProcessId(),observedRoot,observedNode,observedController);fail(changed);return;}
 }
 s.project=currentProjectOwned();s.projectIdentity=s.project?pluginStandardIdentity(s.project):nullptr;if(!s.project||(uintptr_t)s.project!=root||!s.projectIdentity||s.projectIdentity!=s.target.project||s.project->query(genericEventID,(void**)&s.generic)!=OK||!s.generic){fail("exact_current_project_root_required");return;}
 auto aq=((BridgeUnknown*)s.target.node)->query(controllerAccessIID,(void**)&s.access);void*unit=nullptr;
 if(aq!=OK||!s.access||!mixerAutomationBindingOwner(s.access,&unit)){fail("independent_controller_owner_required");return;}
 if(r.instrument&&!pluginAutomationInstrumentOwnerMatches(s.target,s.access)){fail("Instrument_controller_owner_is_not_the_formal_device");return;}
 uintptr_t expected=(uintptr_t)s.access-controller_owner1530::accessOffset;
 int count=slot<int(*)(void*)>(s.target.controller,8)(s.target.controller);int index=pluginOwnerResolveSDK(s.target.controller,count,r.parameterID);
 auto binding=index>=0?mixerAutomationReadBindingSDK(unit,s.target.controller,index,count,r.parameterID,expected,base):MixerAutomationBindingRow{};
 auto fields=pluginOwnerKeyFields((void*)binding.nativeNodeToken,expected,r.parameterID,base);s.owner=pluginLaneCanonical((BridgeUnknown*)expected);
 if(!binding.explicitSDKJoinVerified||!fields.complete||!s.owner||!(binding.info.flags&1)||(binding.info.flags&(2|16|(1<<15)))){fail("exact_automatable_visible_writable_SDK_owner_key_join_required");return;}
 PluginOwnerCollectionScan a,b;a.target=b.target=s.owner;pluginOwnerCollectionWalk(s.generic,0,base,a);s.lane=pluginOwnerExistingLane(a,(int)fields.key,base);pluginOwnerCollectionWalk(s.generic,0,base,b);auto prior=pluginOwnerExistingLane(b,(int)fields.key,base);
 bool scans=existingPluginLaneSameScans(a,b);bool existing=scans&&s.lane&&prior&&existingPluginLaneSameIdentity(s.lane,prior);bool missing=scans&&!s.lane&&!prior;if(prior)prior->release();
 if(!scans||(!existing&&!missing)){
  fputs("\"read_only\":true,\"owner_collection_observation\":{\"before\":",f);pluginOwnerEmitScanSummary(f,a,base);fputs(",\"after\":",f);pluginOwnerEmitScanSummary(f,b,base);
  fprintf(f,",\"two_complete_scans_agree\":%s,\"existing_lane_verified\":%s,\"missing_lane_verified\":%s},",scans?"true":"false",existing?"true":"false",missing?"true":"false");
  fail("complete_agreeing_owner_key_lane_observation_required_not_missing");return;
 }
 bool typed=false;if(existing)s.descriptor=pluginOwnerLaneDescriptor(s.lane,typed);
 if(existing){
  auto projectCheck=existingPluginLaneProjectCheck(s.project,s.projectIdentity);
  bool stable=typed&&s.descriptor&&mixerAutomationBindingSame(channels,r,s.target)&&projectCheck.rawRootSame&&projectCheck.canonicalSame;
  fprintf(f,"\"ok\":%s,\"read_only\":true,\"changed\":false,\"existing_lane_present\":true,\"create_called\":false,\"mutation_submitted\":false,\"typed_lane_role_verified\":%s,\"SDK_parameter_id\":%u,\"actual_native_key\":%u,\"native_Undo_claimed\":false,\"owned_delete_available\":false,\"visible_subrow_observed\":false,\"scope\":\"existing_loaded_plugin_parameter_data_lane_noop\",\"error\":",stable?"true":"false",typed&&s.descriptor?"true":"false",r.parameterID,fields.key);jsonString(f,stable?nullptr:"existing_lane_or_instance_not_qualified");fputc('}',f);return;
 }
 if(!allowCreate){fprintf(f,"\"ok\":true,\"read_only\":true,\"changed\":false,\"existing_lane_present\":false,\"missing_lane_verified\":true,\"create_called\":false,\"mutation_submitted\":false,\"SDK_parameter_id\":%u,\"actual_native_key\":%u,\"scope\":\"qualified_missing_lane_no_create_requested\"}",r.parameterID,fields.key);return;}
 if(!pluginLaneCreateSourceProfile(base)){fail("qualified_factory_profile_required_before_create");return;}
 PluginLaneParameterFrame before,justBefore,after;float controlsBefore[3]{},controlsAfter[3]{};
 if(!pluginLaneParameterCapture(s.target.controller,before)||!volumeLaneControls(s.target.channel,controlsBefore)||false){fail("complete_parameter_baseline_required");return;}
 auto history=checkedProjectHistory(s.project,&why);if(!history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))){fail("known_uninhibited_history_required");return;}auto top=bridge_edit::top<void*(*)(void*)>(history);
 wchar_t journalPath[1200]={};swprintf_s(journalPath,L"%lsplugin-existing-lane-journal.jsonl",bridgeDir);FILE*raw=nullptr;_wfopen_s(&raw,journalPath,L"ab");std::unique_ptr<FILE,decltype(&fclose)>journal(raw,&fclose);
 if(!journal||!pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"phase\":\"before_create\",\"request\":%llu,\"pid\":%llu,\"project\":\"%llx\",\"owner\":\"%llx\",\"collection\":\"%llx\",\"SDK_id\":%u,\"key\":%u,\"before_missing\":true,\"load_receipt_used\":false}\n",request,pid,root,(unsigned long long)s.owner,(unsigned long long)b.canonicalCollection,r.parameterID,fields.key))){fail("durable_creation_intent_required_no_create");return;}
 PluginOwnerCollectionScan current;current.target=s.owner;pluginOwnerCollectionWalk(s.generic,0,base,current);auto appeared=pluginOwnerExistingLane(current,(int)fields.key,base);bool stillMissing=!appeared&&existingPluginLaneSameScans(b,current);if(appeared)appeared->release();
 auto freshBinding=mixerAutomationReadBindingSDK(unit,s.target.controller,index,count,r.parameterID,expected,base);auto freshFields=pluginOwnerKeyFields((void*)freshBinding.nativeNodeToken,expected,r.parameterID,base);
 pending=collectNativeEditPending(NativeEditConflictDomain::MixerAutomation);
 auto projectCheck=existingPluginLaneProjectCheck(s.project,s.projectIdentity);
 bool sdkJoined=freshBinding.explicitSDKJoinVerified;
 bool keySame=pluginOwnerKeyFieldsSame(fields,freshFields);
 bool instanceEvaluated=projectCheck.rawRootSame&&projectCheck.canonicalSame;
 bool instanceSame=instanceEvaluated&&mixerAutomationBindingSame(channels,r,s.target);
 bool parameterCaptureEvaluated=instanceSame;
 bool parametersCaptured=parameterCaptureEvaluated&&pluginLaneParameterCapture(s.target.controller,justBefore);
 bool parametersSame=parametersCaptured&&pluginLaneParameterSame(before,justBefore);
 bool pendingClear=!pending.overflow&&!pending.any();
 bool historyEvaluated=projectCheck.rawRootSame&&projectCheck.canonicalSame;
 bool historyIdentitySame=historyEvaluated&&checkedProjectHistory(s.project,&why)==history;
 bool historyIdle=historyIdentitySame&&!bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history));
 bool historyTopSame=historyIdentitySame&&bridge_edit::top<void*(*)(void*)>(history)==top;
 if(!stillMissing||!sdkJoined||!keySame||!projectCheck.rawRootSame||!projectCheck.canonicalSame||!instanceSame||!parametersCaptured||!parametersSame||!pendingClear||!historyIdentitySame||!historyIdle||!historyTopSame){
  fputs("\"ok\":false,\"create_called\":false,\"mutation_submitted\":false,\"read_only\":true,\"error\":\"scope_or_parameters_changed_before_create_no_replay\",\"precommit_guards\":{",f);
  fprintf(f,"\"missing_same_owner_collection\":%s,\"SDK_join_verified\":%s,\"owner_key_fields_same\":%s,\"raw_project_root_same\":%s,\"canonical_project_identity_same\":%s,\"instance_evaluated\":%s,\"instance_same\":%s,\"parameter_capture_evaluated\":%s,\"parameters_capture_complete\":%s,\"parameters_same\":%s,\"pending_clear\":%s,\"history_evaluated\":%s,\"history_identity_same\":%s,\"history_idle\":%s,\"history_top_same\":%s},",stillMissing?"true":"false",sdkJoined?"true":"false",keySame?"true":"false",projectCheck.rawRootSame?"true":"false",projectCheck.canonicalSame?"true":"false",instanceEvaluated?"true":"false",instanceSame?"true":"false",parameterCaptureEvaluated?"true":"false",parametersCaptured?"true":"false",parametersSame?"true":"false",pendingClear?"true":"false",historyEvaluated?"true":"false",historyIdentitySame?"true":"false",historyIdle?"true":"false",historyTopSame?"true":"false");
  fprintf(f,"\"project_identity_observation\":{\"expected_raw_root\":\"%llx\",\"observed_raw_root\":\"%llx\",\"expected_canonical\":\"%llx\",\"observed_canonical\":\"%llx\",\"namespace_rule\":\"raw_root_compared_to_raw_and_FUnknown_compared_to_FUnknown\"},",(unsigned long long)s.project,(unsigned long long)projectCheck.observedRaw,(unsigned long long)s.projectIdentity,(unsigned long long)projectCheck.observedCanonical);
  existingPluginLaneEmitParameterDiff(f,before,justBefore,parametersCaptured);fputc('}',f);return;
 }
 // Exactly one original constructor. It owns its immediate final create=false check.
 bool called=false;s.lane=pluginLaneCreateFromQualifiedScan(current,(int)fields.key,base,called);
 typed=false;s.descriptor=pluginOwnerLaneDescriptor(s.lane,typed);bool empty=false;
 if(typed&&s.descriptor){auto it=slot<BridgeUnknown*(*)(void*)>(s.lane,28)(s.lane);empty=it&&slot<bool(*)(void*)>(it,4)(it);if(it)it->release();}
 PluginOwnerCollectionScan finalScan;finalScan.target=s.owner;pluginOwnerCollectionWalk(s.generic,0,base,finalScan);auto readback=pluginOwnerExistingLane(finalScan,(int)fields.key,base);bool lookup=existingPluginLaneSameScans(current,finalScan)&&existingPluginLaneSameIdentity(s.lane,readback);if(readback)readback->release();
 auto afterBinding=mixerAutomationReadBindingSDK(unit,s.target.controller,index,count,r.parameterID,expected,base);auto afterFields=pluginOwnerKeyFields((void*)afterBinding.nativeNodeToken,expected,r.parameterID,base);
 bool ownerKey=afterBinding.explicitSDKJoinVerified&&pluginOwnerKeyFieldsSame(fields,afterFields);
 bool parameters=pluginLaneParameterCapture(s.target.controller,after)&&pluginLaneParameterSame(before,after);bool controls=volumeLaneControls(s.target.channel,controlsAfter)&&! compat_pins::compare(controlsBefore,controlsAfter,sizeof(controlsBefore));auto finalProjectCheck=existingPluginLaneProjectCheck(s.project,s.projectIdentity);bool projectSame=finalProjectCheck.rawRootSame&&finalProjectCheck.canonicalSame&&mixerAutomationBindingSame(channels,r,s.target);bool historySame=checkedProjectHistory(s.project,&why)==history&&!bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))&&bridge_edit::top<void*(*)(void*)>(history)==top;
 bool durable=pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"phase\":\"after_create\",\"request\":%llu,\"create_called\":%s,\"lane\":\"%llx\",\"typed_empty\":%s,\"owner_key_lookup_verified\":%s,\"parameters_unchanged\":%s}\n",request,called?"true":"false",(unsigned long long)s.lane,typed&&empty?"true":"false",ownerKey&&lookup?"true":"false",parameters?"true":"false"));
 bool created=called&&typed&&empty&&lookup&&ownerKey;bool okay=created&&parameters&&controls&&projectSame&&historySame&&durable;
 fprintf(f,"\"ok\":%s,\"read_only\":%s,\"changed\":%s,\"create_called\":%s,\"mutation_submitted\":%s,\"existing_lane_present_before\":false,\"SDK_parameter_id\":%u,\"actual_native_key\":%u,\"typed_empty_lane_verified\":%s,\"same_owner_key_lookup_verified\":%s,\"all_controller_parameters_unchanged\":%s,\"channel_controls_unchanged\":%s,\"project_instance_unchanged\":%s,\"native_history_unchanged\":%s,\"creation_observation\":{\"kind\":\"durable_creation_observation_not_Undo_or_delete_authority\",\"request_id\":%llu,\"pid\":%llu,\"project\":\"%llx\",\"owner\":\"%llx\",\"lane\":\"%llx\",\"key\":%u},\"load_receipt_used\":false,\"native_Undo_claimed\":false,\"owned_delete_available\":false,\"visible_subrow_observed\":false,\"point_Undo_restores_lane_existence\":false,\"recovery\":\"Keep this explicitly created data lane, or restore the authorized saved test copy by normal close without saving and reopen checkpoint. Existing owned point Undo restores points only, not this newly created lane. Never remove the user plugin or replay unknown create.\",\"scope\":\"loaded_Insert_or_Instrument_continuous_parameter_data_lane_only_no_points_UI_or_playback\",\"error\":",okay?"true":"false",called?"false":"true",created?"true":called?"null":"false",called?"true":"false",called?"true":"false",r.parameterID,fields.key,typed&&empty?"true":"false",ownerKey&&lookup?"true":"false",parameters?"true":"false",controls?"true":"false",projectSame?"true":"false",historySame?"true":"false",request,pid,root,(unsigned long long)s.owner,(unsigned long long)s.lane,fields.key);jsonString(f,okay?nullptr:called?"creation_partial_preserve_journal_no_replay":"create_not_called_no_replay");fputc('}',f);
}
