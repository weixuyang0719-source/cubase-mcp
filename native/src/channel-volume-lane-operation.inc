#include "bridge-collection-ceiling.hpp"
#pragma once
#include "bridge-edit-ambient.hpp"
// Include after plugin-lane-no-menu-operation.inc; reuses existing owner and factory pins.
// Data lane only: this operation never claims a visible Track View subrow.
struct VolumeLaneScope {
 BridgeUnknown*owner=nullptr,*canonical=nullptr,*project=nullptr,*generic=nullptr,*lane=nullptr,*view=nullptr;
 ~VolumeLaneScope(){if(view)view->release();if(lane)lane->release();if(generic)generic->release();if(project)project->release();if(canonical)canonical->release();if(owner)owner->release();}
};
static bool volumeLaneControls(void*channel,float(&out)[3]){
 const char*keys[]={"volume","readEnable","writeEnable"};
 for(int i=0;i<3;++i){auto p=parameter(channel,keys[i]);if(!p)return false;out[i]=instrumentLoadRaw(p);p->release();if(!std::isfinite(out[i]))return false;}
 return true;
}
static void ensureChannelVolumeLaneWire(FILE*f,void*channels,uint64_t request,const char*op,bool ui){
 auto fail=[&](const char*error){fputs("\"ok\":false,\"mutation_submitted\":false,\"refusal_stage\":\"volume_lane_preflight\",\"error\":",f);jsonString(f,error);fputc('}',f);};
 unsigned long long pid=0,root=0,epoch=0,serial=0;int used=0;
 if(!op||sscanf_s(op,"ensure_channel_volume_automation_lane:expected_pid=%llu:expected_root=%llx:track_id=%llx-%llu%n",&pid,&root,&epoch,&serial,&used)!=4||op[used]||!root||!epoch||!serial||serial>0xffffffffull){fail("exact_PID_root_and_fresh_Audio_channel_required");return;}
 auto base=(uintptr_t)GetModuleHandleW(nullptr);
 if(!channels||!ui||pid!=GetCurrentProcessId()||epoch!=controlEpoch||!automationLaneProfileVerified()||!pluginLaneCreateSourceProfile(base)){fail("current_GUI_PID_session_and_pinned_lane_factory_required");return;}
 auto pending=collectNativeEditPending(NativeEditConflictDomain::MixerAutomation);if(pending.overflow||pending.count){fail("no_foreign_pending_receipts_required");return;}
 NativeTransportState transport;const char*why=nullptr;if(!readNativeTransport(transport,&why)){fail("transport_unreadable");return;}
 int n=slot<int(*)(void*)>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){fail("channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
 void*target=nullptr;int matches=0;
 for(int i=0;i<n;++i){auto node=slot<void*(*)(void*,int)>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h>=0&&channelHandles[h].serial==serial){target=node;++matches;}}
 const char*kind=target?slot<const char*(*)(void*)>(target,3)(target):nullptr;
 if(matches!=1||!kind||strcmp(kind,"AudioChannel")){fail("exact_live_Audio_owner_required_no_name_join");return;}
 VolumeLaneScope s;s.project=currentProjectOwned();
 if(!s.project||(uintptr_t)s.project!=root||s.project->query(genericEventID,(void**)&s.generic)!=OK||!s.generic){fail("original_active_project_root_required");return;}
 if(((BridgeUnknown*)target)->query(automationOwnerAccessIID,(void**)&s.owner)!=OK||!s.owner||s.owner->query(unknownID,(void**)&s.canonical)!=OK||!s.canonical){fail("formal_Audio_automation_owner_unavailable");return;}
 auto key=automationFindOwnerKeyV2(s.owner,"Volume",base);
 if(!key.matched||key.duplicate||key.key<0){fail("unique_formal_Volume_key_required");return;}
 AutomationNativeOwnerSearchV2 a,b;a.targetCanonical=b.targetCanonical=s.canonical;
 automationWalkNativeOwnersV2(s.generic,0,base,a);automationWalkNativeOwnersV2(s.generic,0,base,b);
 auto exactScan=[&](AutomationNativeOwnerSearchV2&x){return x.matches==1&&x.collection&&!x.failed&&!x.truncated&&automationMethodRvaV2(x.collection,3,base,automation1530::collectionLookup);};
 if(!exactScan(a)||!exactScan(b)||a.collection!=b.collection){fail("complete_unique_same_owner_collection_required");return;}
 // Formal same-owner relative identifier is empty, as in the proven existing reader.
 AutomationNativePairV2 pair;pair.profile=true;pair.collection=b.collection;pair.collection->addRef();
 s.lane=automationLookupExistingLaneV2(pair,"",key.key,base);
 if(s.lane){
  bool typed=s.lane->query(automationLaneIID,(void**)&s.view)==OK&&s.view&&automationLaneExactRole(s.lane,s.view);
  fprintf(f,"\"ok\":%s,\"changed\":false,\"create_called\":false,\"mutation_submitted\":false,\"existing_lane_present\":true,\"typed_lane_role_verified\":%s,\"formal_native_key\":%d,\"visible_subrow_observed\":false,\"native_Undo_claimed\":false,\"scope\":\"existing_formal_Volume_data_lane_noop\"}",typed?"true":"false",typed?"true":"false",key.key);return;
 }
 float before[3]{},after[3]{};
 if(!volumeLaneControls(target,before)){fail("known_volume_Read_Write_controls_required");return;}
 auto history=checkedProjectHistory(s.project,&why);
 if(!history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))){fail("known_uninhibited_native_history_required");return;}
 auto top=bridge_edit::top<void*(*)(void*)>(history);
 wchar_t journalPath[1200]={};swprintf_s(journalPath,L"%lschannel-volume-lane-journal.jsonl",bridgeDir);
 FILE*raw=nullptr;_wfopen_s(&raw,journalPath,L"ab");std::unique_ptr<FILE,decltype(&fclose)>journal(raw,&fclose);
 if(!journal||!pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"phase\":\"before_create\",\"request_id\":%llu,\"pid\":%llu,\"project\":\"%llx\",\"channel_serial\":%llu,\"owner\":\"%llx\",\"key\":%d,\"before_missing\":true}\n",request,pid,root,serial,(unsigned long long)s.canonical,key.key))){fail("durable_creation_intent_required_no_create");return;}
 auto current=currentProjectOwned();bool same=current==s.project;if(current)current->release();
 auto freshKey=automationFindOwnerKeyV2(s.owner,"Volume",base);
 auto prior=automationLookupExistingLaneV2(pair,"",key.key,base);
 if(prior){prior->release();fail("lane_appeared_before_create_no_replay");return;}
 if(!same||!freshKey.matched||freshKey.duplicate||freshKey.key!=key.key){fail("project_or_formal_owner_changed_before_create");return;}
 // Exactly one original lookup/create. No setter, gesture, plugin, playback or Write toggle.
 auto borrowed=slot<BridgeUnknown*(*)(void*,const char*,int,bool)>(pair.collection,3)(pair.collection,"",key.key,true);
 if(borrowed)borrowed->query(genericEventID,(void**)&s.lane);
 bool typed=s.lane&&s.lane->query(automationLaneIID,(void**)&s.view)==OK&&s.view&&automationLaneExactRole(s.lane,s.view);
 auto iterator=typed?slot<BridgeUnknown*(*)(void*)>(s.lane,28)(s.lane):nullptr;
 bool empty=typed&&iterator&&slot<bool(*)(void*)>(iterator,4)(iterator);if(iterator)iterator->release();
 auto readback=automationLookupExistingLaneV2(pair,"",key.key,base);
 auto identity=pluginLaneCanonical(s.lane),again=pluginLaneCanonical(readback);
 bool identityVerified=identity&&again&&identity==again;
 if(again)again->release();if(identity)identity->release();if(readback)readback->release();
 AutomationNativeOwnerSearchV2 finalScan;finalScan.targetCanonical=s.canonical;automationWalkNativeOwnersV2(s.generic,0,base,finalScan);
 bool ownerVerified=exactScan(finalScan)&&finalScan.collection==pair.collection;
 auto finalKey=automationFindOwnerKeyV2(s.owner,"Volume",base);
 ownerVerified=ownerVerified&&finalKey.matched&&!finalKey.duplicate&&finalKey.key==key.key;
 current=currentProjectOwned();same=current==s.project;if(current)current->release();
 bool controls=volumeLaneControls(target,after)&&! compat_pins::compare(before,after,sizeof(before));
 bool historySame=checkedProjectHistory(s.project,&why)==history&&bridge_edit::top<void*(*)(void*)>(history)==top;
 bool durable=pluginJournalCommit(journal.get(),fprintf(journal.get(),"{\"phase\":\"after_create\",\"request_id\":%llu,\"pid\":%llu,\"project\":\"%llx\",\"owner\":\"%llx\",\"key\":%d,\"lane\":\"%llx\",\"typed_empty\":%s,\"same_owner_key_lookup\":%s,\"native_history_unchanged\":%s}\n",request,pid,root,(unsigned long long)s.canonical,key.key,(unsigned long long)s.lane,typed&&empty?"true":"false",ownerVerified&&identityVerified?"true":"false",historySame?"true":"false"));
 bool okay=typed&&empty&&identityVerified&&ownerVerified&&same&&controls&&durable;
 fprintf(f,"\"ok\":%s,\"changed\":%s,\"create_called\":true,\"mutation_submitted\":true,\"submitted\":true,\"formal_symbol\":\"Volume\",\"formal_native_key\":%d,\"typed_empty_lane_verified\":%s,\"same_owner_key_lookup_verified\":%s,\"channel_volume_Read_Write_unchanged\":%s,\"active_project_unchanged\":%s,\"native_history_unchanged\":%s,\"creation_receipt\":{\"kind\":\"durable_creation_observation_not_undo_or_delete_authority\",\"request_id\":%llu,\"pid\":%llu,\"project\":\"%llx\",\"owner\":\"%llx\",\"lane\":\"%llx\",\"key\":%d},\"visible_subrow_observed\":false,\"native_Undo_claimed\":false,\"owned_delete_available\":false,\"recovery\":\"No native Undo/delete promised. In the authorized saved test copy, normal close without saving and reopen its checkpoint; independently re-read owner and data lane. Never replay unknown create.\",\"scope\":\"Audio_formal_Volume_storage_lane_only_no_points_or_UI_visibility\",\"error\":",okay?"true":"false",typed&&identityVerified&&ownerVerified?"true":"null",key.key,typed&&empty?"true":"false",ownerVerified&&identityVerified?"true":"false",controls?"true":"false",same?"true":"false",historySame?"true":"false",request,pid,root,(unsigned long long)s.canonical,(unsigned long long)s.lane,key.key);
 jsonString(f,okay?nullptr:"lane_create_partial_preserve_original_journal_no_retry");fputc('}',f);
}
