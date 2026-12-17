#include <unordered_set>
#pragma once
#include "bridge-edit-ambient.hpp"
#include "plugin-lane-no-menu-native.hpp"
struct PluginLaneParameterFrame {std::vector<StripStandardSnapshotRow>rows;};
// Ppx state tokens include the entire fixed buffer. Align this private
// snapshot with controllerLabelEqual without changing the plug-in buffer.
template<size_t N> static void pluginLaneCanonicalLabel(char16_t (&text)[N]) noexcept {
 size_t i=0;
 while(i<N && text[i]) ++i;
 if(i<N) {
  ++i;
  for(;i<N;++i) text[i]=0;
 }
}
// The VST3 controller supplies its own parameter count. Keep a complete
// ordered snapshot and reject duplicates in one pass. Do not trust the
// count for a giant up-front allocation if a plug-in reports corrupt data.
static bool pluginLaneParameterCapture(BridgeUnknown* controller, PluginLaneParameterFrame& frame) {
 if(!controller) return false;
 const int n=slot<int(*)(void*)>(controller,8)(controller);
 if(n<1) return false;
 try {
  std::unordered_set<uint32_t> ids;
  const auto initial=static_cast<size_t>(n<8192?n:8192);
  ids.reserve(initial);
  frame.rows.clear();
  frame.rows.reserve(initial);
  for(int i=0;i<n;++i) {
   frame.rows.emplace_back();
   auto& r=frame.rows.back();
   if(slot<Result(*)(void*,int,ControllerParameterInfo*)>(controller,9)(controller,i,&r.info)!=OK
      || !ids.insert(r.info.id).second) return false;
   pluginLaneCanonicalLabel(r.info.title);
   pluginLaneCanonicalLabel(r.info.shortTitle);
   pluginLaneCanonicalLabel(r.info.units);
   r.value=slot<double(*)(void*,uint32_t)>(controller,14)(controller,r.info.id);
   if(!std::isfinite(r.value)||r.value<0||r.value>1) return false;
  }
  return slot<int(*)(void*)>(controller,8)(controller)==n;
 } catch(const std::bad_alloc&) {
  return false;
 }
}
static bool pluginLaneParameterSame(const PluginLaneParameterFrame&a,const PluginLaneParameterFrame&b){if(a.rows.size()!=b.rows.size())return false;for(size_t i=0;i<a.rows.size();++i)if(!stripStandardInfoEqual(a.rows[i].info,b.rows[i].info)||a.rows[i].value!=b.rows[i].value)return false;return true;}
// Mutating disposable-fixture pilot; never used by the readonly binding operation.
// Syntax: create_owned_plugin_automation_lane:<original-load-receipt-decimal>:<full-existing-binding-wire>
static void createOwnedPluginAutomationLaneWire(FILE*f,void*channels,uint64_t request,const char*op,bool profile,bool ui){
 const char*prefix="create_owned_plugin_automation_lane:";size_t length=strlen(prefix);uint64_t receiptNumber=0;MixerAutomationBindingRequest r;auto fail=[&](const char*e){fputs("\"ok\":false,\"create_called\":false,\"error\":",f);jsonString(f,e);fputc('}',f);};
 if(!op||strncmp(op,prefix,length)||strlen(op)>1100){fail("closed_owned_fixture_lane_request_required");return;}auto end=strchr(op+length,':');unsigned long long parsed=0;if(!end||!pluginWireUInt(op+length,end,10,~0ull,&parsed)||!parsed||!mixerAutomationBindingParse(end+1,r)||!r.inserts||!r.observeIdentity||r.target.child){fail("explicit_insert_SDK_ID_and_original_load_receipt_required");return;}receiptNumber=parsed;
 if(!profile||!ui||!pluginLaneCreateSourceProfile((uintptr_t)GetModuleHandleW(nullptr))){fail("source_pinned_GUI_lane_creation_required");return;}
 NativeTransportState transport;const char*why=nullptr;if(!readNativeTransport(transport,&why)){fail("transport_unreadable");return;}
 StripStandardTarget t;const char*error=nullptr;if(!mixerAutomationBindingAcquire(channels,r,t,&error)){fail(error);return;}auto releaseTarget=[&](){stripStandardRelease(t);};PluginLaneOwnedFixture owned;if(!owned.bind(channels,r,t,receiptNumber)){releaseTarget();fail("one_exact_original_plugin_load_receipt_required");return;}
 BridgeUnknown*access=nullptr;auto aq=((BridgeUnknown*)t.node)->query(controllerAccessIID,(void**)&access);void*unit=nullptr;bool ownerOkay=aq==OK&&access&&mixerAutomationBindingOwner(access,&unit);if(!ownerOkay){if(access)access->release();releaseTarget();fail("independent_controller_owner_required");return;}
 auto base=(uintptr_t)GetModuleHandleW(nullptr);uintptr_t expected=(uintptr_t)access-controller_owner1530::accessOffset;int count=slot<int(*)(void*)>(t.controller,8)(t.controller);int index=pluginOwnerResolveSDK(t.controller,count,r.parameterID);auto binding=index>=0?mixerAutomationReadBindingSDK(unit,t.controller,index,count,r.parameterID,expected,base):MixerAutomationBindingRow{};auto fields=pluginOwnerKeyFields((void*)binding.nativeNodeToken,expected,r.parameterID,base);auto owner=pluginLaneCanonical((BridgeUnknown*)expected);auto project=currentProjectOwned();BridgeUnknown*g=nullptr;
 if(!binding.explicitSDKJoinVerified||!fields.complete||!owner||!project||project->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();if(project)project->release();if(owner)owner->release();access->release();releaseTarget();fail("exact_original_SDK_owner_relative_binding_required");return;}
 PluginOwnerCollectionScan a,b;a.target=b.target=owner;pluginOwnerCollectionWalk(g,0,base,a);auto prior=pluginOwnerExistingLane(a,(int)fields.key,base);pluginOwnerCollectionWalk(g,0,base,b);auto prior2=pluginOwnerExistingLane(b,(int)fields.key,base);PluginLaneParameterFrame before,justBefore,after;
 bool exact=pluginOwnerCollectionComplete(a)&&pluginOwnerCollectionComplete(b)&&a.canonicalCollection==b.canonicalCollection&&a.baseOwner==b.baseOwner&&a.parsedTargetToken==b.parsedTargetToken&&!strcmp(a.relativeIdentifier,b.relativeIdentifier)&&!prior&&!prior2&&pluginLaneParameterCapture(t.controller,before)&&pluginLaneParameterCapture(t.controller,justBefore)&&pluginLaneParameterSame(before,justBefore)&&owned.stillExact(channels,r,t);
 if(prior)prior->release();if(prior2)prior2->release();if(!exact){g->release();project->release();owner->release();access->release();releaseTarget();fail("fresh_qualified_missing_lane_and_complete_parameters_required");return;}
 // The original load receipt is the sole recovery owner. Do not create a parallel
 // receipt or automatic undo. Caller journal records this request before exchange.
 wchar_t journalPath[1200]={};swprintf_s(journalPath,L"%lsplugin-lane-fixture-journal.jsonl",bridgeDir);FILE*rawJournal=nullptr;_wfopen_s(&rawJournal,journalPath,L"ab");std::unique_ptr<FILE,decltype(&fclose)> journal(rawJournal,&fclose);
 if(!journal||!pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"request\":%llu,\"phase\":\"before_create\",\"original_load_receipt\":%llu,\"sdk_id\":%u,\"actual_key\":%u,\"collection\":\"%llx\"}\n",(unsigned long long)request,(unsigned long long)receiptNumber,r.parameterID,fields.key,(unsigned long long)b.canonicalCollection))){g->release();project->release();owner->release();access->release();releaseTarget();fail("durable_original_request_journal_required_no_create");return;}
 auto history=checkedProjectHistory(project,&why);auto top=history?bridge_edit::top<void*(*)(void*)>(history):nullptr;if(!history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))){g->release();project->release();owner->release();access->release();releaseTarget();fail("known_uninhibited_history_required_before_create");return;}
 PluginLaneCreatePilotResult result;pluginLaneCreateOwnedFixturePrimitive(channels,r,t,b,(int)fields.key,receiptNumber,base,result);
 bool parameters=pluginLaneParameterCapture(t.controller,after)&&pluginLaneParameterSame(before,after);auto now=currentProjectOwned();bool sameProject=now==project;if(now)now->release();bool exactReceipt=owned.stillExact(channels,r,t);auto newTop=history&&checkedProjectHistory(project,&why)==history?bridge_edit::top<void*(*)(void*)>(history):nullptr;
 bool durableAfter=pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"request\":%llu,\"phase\":\"after_create\",\"original_load_receipt\":%llu,\"called\":%s,\"typed_empty_lane\":%s,\"receipt_preserved\":%s}\n",(unsigned long long)request,(unsigned long long)receiptNumber,result.createCalled?"true":"false",result.typedEmptyLane?"true":"false",exactReceipt?"true":"false"));
 bool okay=checkedProjectHistory(project,&why)==history&&newTop==top&&durableAfter&&result.createCalled&&result.typedEmptyLane&&result.lookupIdentityVerified&&result.originalReceiptPreserved&&parameters&&sameProject&&exactReceipt;
 fprintf(f,"\"ok\":%s,\"create_called\":%s,\"SDK_parameter_id\":%u,\"actual_native_key\":%u,\"typed_empty_lane_verified\":%s,\"same_collection_lookup_identity_verified\":%s,\"all_controller_parameters_unchanged\":%s,\"original_load_receipt_preserved\":%s,\"original_load_receipt_number\":%llu,\"native_history_changed\":%s,\"native_Undo_claimed\":false,\"complete_project_protection_verified\":false,\"recovery_required\":%s,\"scope\":\"new_owned_plugin_fixture_only_empty_lane_creation_no_points_or_recording\",\"recovery\":\"clear_exact_original_owned_plugin_then_independently_verify_all_slot_tree_collection_parameter_baselines_no_retry\",\"error\":",okay?"true":"false",result.createCalled?"true":"false",r.parameterID,fields.key,result.typedEmptyLane?"true":"false",result.lookupIdentityVerified?"true":"false",parameters?"true":"false",exactReceipt?"true":"false",(unsigned long long)receiptNumber,newTop!=top?"true":"false",result.createCalled?"true":"false");jsonString(f,okay?nullptr:"lane_creation_partial_preserve_original_fixture_receipt_no_retry");fputc('}',f);
 g->release();project->release();owner->release();access->release();releaseTarget();
}
