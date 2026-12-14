#include "bridge-edit-ambient.hpp"
// After project-part-repeat.inc. One explicitly observed project history Undo,
// guarded entirely on the UI thread. No global Edit command or saved receipt.
static void undoObservedProjectPartHistory(FILE*f,const char*arg){unsigned pid=0,expectedCount=0;unsigned long long root=0,expectedHistory=0,entry=0,expectedFrame=0;int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:expected_history=%llx:expected_entry=%llx:expected_frame=%llx:expected_part_count=%u%n",&pid,&root,&expectedHistory,&entry,&expectedFrame,&expectedCount,&n)!=6||!pid||!root||!expectedHistory||!entry||!expectedCount||expectedCount>64){controlError(f,"explicit_PID_root_history_entry_frame_count_required");return;}
 wchar_t label[192]{};
 if(arg[n]){
  constexpr char prefix[]=":expected_label_hex=";
  const char* suffix=arg+n;
  if(strncmp(suffix,prefix,sizeof(prefix)-1)){controlError(f,"invalid_history_attribution_suffix_no_Undo");return;}
  const char* hex=suffix+sizeof(prefix)-1;size_t length=strlen(hex);
  if(!length||length%2||length/2>=sizeof(label)/sizeof(*label)){controlError(f,"invalid_history_attribution_label_no_Undo");return;}
  auto nibble=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
  for(size_t i=0;i<length;i+=2){
   int high=nibble(hex[i]),low=nibble(hex[i+1]);
   if(high<0||low<0){controlError(f,"invalid_history_attribution_label_no_Undo");return;}
   int ch=high*16+low;if(ch<32||ch>126){controlError(f,"invalid_history_attribution_label_no_Undo");return;}
   label[i/2]=(wchar_t)ch;
  }
 }
 auto labelMatches=[&](void*top){return !label[0]||(top&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,label));};
 if(pid!=GetCurrentProcessId()){controlError(f,"expected_pid_mismatch_no_history_access_or_Undo");return;}auto project=currentProjectOwned();if(!project||(uintptr_t)project!=(uintptr_t)root){if(project)project->release();controlError(f,"expected_active_root_mismatch_no_Undo");return;}
 BridgeUnknown*entryRef=nullptr;auto done=[&]{if(entryRef)entryRef->release();project->release();};const char*error=nullptr;void*history=checkedProjectHistory(project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);using Undo=bool(*)(void*);
 if(!history||(uintptr_t)history!=(uintptr_t)expectedHistory||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||collectNativeOrdinaryEditPending().any()||(uintptr_t)bridge_edit::top<Entry>(history)!=(uintptr_t)entry){done();controlError(f,error?error:"qualified_history_identity_top_or_pending_guard_failed_no_Undo");return;}
 void*top=bridge_edit::top<Entry>(history);
 if(!labelMatches(top)){done();controlError(f,"history_attribution_label_changed_no_Undo");return;}
 entryRef=partLengthRetainHistoryEntry(top);if(!entryRef||!partLengthHistoryEntryState(top,1)){done();controlError(f,"typed_history_entry_retain_or_state1_failed_no_Undo");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto before=project_part_repeat::census(project,host);auto second=project_part_repeat::census(project,host);auto active=currentProjectOwned();bool sameRoot=active&&active==project;if(active)active->release();
 if(!sameRoot||!before.complete||before.parts.size()!=expectedCount||project_repeat_frame::fingerprint(before)!=(uint64_t)expectedFrame||!project_part_repeat::same(before,second)||project_repeat_frame::fingerprint(second)!=(uint64_t)expectedFrame||checkedProjectHistory(project,&error)!=history||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=top||!labelMatches(top)||collectNativeOrdinaryEditPending().any()){done();controlError(f,"complete_fresh_Part_frame_or_history_changed_no_Undo");return;}
 bool returned=bridge_edit::step<Undo>(history,5);active=currentProjectOwned();sameRoot=active&&active==project;if(active)active->release();auto after=sameRoot?project_part_repeat::census(project,host):project_part_repeat::Census{};bool historySame=sameRoot&&checkedProjectHistory(project,&error)==history;bool redoSame=historySame&&bridge_edit::redo<Entry>(history)==top;bool state2=partLengthHistoryEntryState(top,2);bool ok=returned&&sameRoot&&after.complete&&redoSame&&state2&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 fprintf(f,"\"ok\":%s,\"read_only\":false,\"Undo_called\":true,\"native_Undo_result\":%s,\"active_root_unchanged\":%s,\"native_redo_is_observed_entry\":%s,\"observed_entry_state2\":%s,\"owned_receipt\":false,\"observed_entry_retained_only_during_this_request\":true,\"automatic_retry_or_Redo\":false,\"musical_baseline_restore_must_be_verified_by_caller\":true,\"before_frame_fingerprint\":\"%llx\",\"after_frame_fingerprint\":\"%llx\",\"after\":",ok?"true":"false",returned?"true":"false",sameRoot?"true":"false",redoSame?"true":"false",state2?"true":"false",(unsigned long long)project_repeat_frame::fingerprint(before),(unsigned long long)project_repeat_frame::fingerprint(after));project_part_repeat::emitCensus(f,after);fprintf(f,",\"undo_label_verified\":%s",label[0]?"true":"false");fputs(",\"error\":",f);if(ok)fputs("null",f);else jsonString(f,"qualified_native_Undo_transition_incomplete_inspect_no_retry");fputs(",\"Undo_policy\":\"one_current_observed_entry_guarded_by_PID_root_history_top_complete_known_Part_frame; not_exclusive_cross_request_tool_ownership\"}",f);done();}
