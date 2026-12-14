#include "bridge-edit-ambient.hpp"
#include "midi-part-delete-core.hpp"
namespace midi_part_delete {
using Snapshot=midi_part_create::Snapshot;
using Entry=void*(*)(void*);using Flag=bool(*)(void*);
struct Target{uintptr_t id=0;std::vector<unsigned>path;};
struct Request{unsigned pid=0;uintptr_t root=0;bool includeContents=false;std::vector<Target>targets;};
struct Plan{Request req;std::unique_ptr<Snapshot>before;BridgeUnknown*project=nullptr;uint64_t token=0,at=0;
 void clear(){before.reset();if(project)project->release();project=nullptr;token=at=0;}};static Plan plan;
struct Receipt:midi_part_create::Receipt{std::vector<Target>targets;void clear(){midi_part_create::Receipt::clear();targets.clear();}};static Receipt receipt;
struct Lease{MidiCensusFind find;~Lease(){releaseMidiCensusFind(find);}};
static bool contains(const Request&r,uintptr_t id){for(auto&t:r.targets)if(t.id==id)return true;return false;}

static bool iteratorMatchesCapturedCount(BridgeUnknown* iterator, int capturedCount){
 using End=bool(*)(void*);
 using Next=BridgeUnknown*(*)(void*);
 if(capturedCount<0)return false;
 for(int index=0;index<capturedCount;++index){
  if(slot<End>(iterator,4)(iterator)||!slot<Next>(iterator,3)(iterator))return false;
 }
 return slot<End>(iterator,4)(iterator);
}

static bool capture(BridgeUnknown*p,Snapshot&o){
 if(!midi_part_create::capture(p,o))return false;
 using Iterator=BridgeUnknown*(*)(void*);
 for(const auto&m:o.music){
  auto part=(BridgeUnknown*)m.part;
  auto iterator=slot<Iterator>(part,28)(part);
  MidiDynamicRef iteratorLease(iterator);
  if(!iterator){o.complete=false;o.error="MIDI_Part_iterator_unavailable_not_empty";return false;}
  // The complete typed snapshot supplies the per-Part bound. The fresh
  // iterator must both produce every promised child and end at that count.
  if(!iteratorMatchesCapturedCount(iterator,m.frame->part.all.read.count)){
   o.complete=false;o.error="MIDI_Part_iterator_count_or_End_unverified";return false;
  }
 }
 return true;
}
static bool sameSnapshot(const Snapshot&a,const Snapshot&b,bool history=true){return midi_part_create::sameSnapshot(a,b,history);}
static bool parse(const char*arg,Request&r){
 unsigned long long root=0;char policy[24]{},targets[1024]{};int n=0;
 if(!arg||strlen(arg)>1200||sscanf(arg,"expected_pid=%u:expected_root=%llx:content_policy=%23[^:]:targets=%1023s%n",&r.pid,&root,policy,targets,&n)!=4||arg[n]||!r.pid||!root)return false;
 if(!strcmp(policy,"include_contents"))r.includeContents=true;else if(strcmp(policy,"empty_only"))return false;r.root=root;
 std::string raw=targets;size_t at=0;while(at<raw.size()){
  size_t end=raw.find(';',at);if(end==std::string::npos)end=raw.size();auto item=raw.substr(at,end-at);auto sep=item.find('@');
  if(sep==std::string::npos||!sep||sep>16||r.targets.size()>=8)return false;
  auto id=item.substr(0,sep);for(char c:id)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
  Target t;t.id=(uintptr_t)strtoull(id.c_str(),nullptr,16);char canonical[32];snprintf(canonical,sizeof(canonical),"%llx",(unsigned long long)t.id);
  if(!t.id||id!=canonical||!midi_part_create::pathParse(item.substr(sep+1),t.path)||contains(r,t.id))return false;
  r.targets.push_back(std::move(t));at=end+1;if(end!=raw.size()&&at==raw.size())return false;
 }
 char prefix[160];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:content_policy=%s:targets=",r.pid,root,policy);
 return !r.targets.empty()&&std::string(arg)==std::string(prefix)+raw;
}
static bool resolve(BridgeUnknown*p,const Request&r,const Snapshot&s,std::vector<std::unique_ptr<Lease>>&leases,const char*&error){
 error="fresh_concrete_MIDI_Part_path_and_identity_required";auto h=(const unsigned char*)GetModuleHandleW(nullptr);
 for(auto&t:r.targets){const project_track_tree::Node*node=nullptr;for(auto&n:s.tree.nodes)if(n.id==t.id&&n.path==t.path)node=&n;
  if(!node||node->track||!node->type.verified||strcmp(node->type.type->kind,"midi_part"))return false;
  const track_folder::Music*music=nullptr;for(auto&m:s.music)if(m.part==t.id)music=&m;if(!music)return false;
  if(!r.includeContents&&music->frame->part.all.read.count){error="nonempty_Part_requires_explicit_include_contents";return false;}
  auto lease=std::make_unique<Lease>();MidiNoteReadArgument a;a.hasPartId=true;a.partId=t.id;
  if(!midiNoteTimeResolve(p,a,lease->find)||!lease->find.event||(uintptr_t)lease->find.event!=t.id||!lease->find.parentContext||!midiPartConcreteRole(lease->find.event,h))return false;
  auto context=probeMidiTimeContext(lease->find.parentContext,h);if(context.error||!context.owner_id){error="formal_Part_parent_time_context_unavailable";return false;}
  leases.push_back(std::move(lease));
 }
 error=nullptr;return true;
}
static bool survivors(const Snapshot&a,const Snapshot&b,const Request&r){
 if(!a.complete||!b.complete||a.music.size()!=b.music.size()+r.targets.size()||!midi_part_delete_core::removalPaths(a.tree.nodes,b.tree.nodes,r.targets))return false;
 if(!track_folder_associated::same(a.associated,b.associated))return false;
 for(auto&d:a.data)if(!contains(r,std::get<0>(d))){bool found=false;for(auto&other:b.data)if(other==d)found=true;if(!found)return false;}
 if(a.data.size()!=b.data.size()+r.targets.size())return false;
 size_t muteCount=0;for(auto&m:a.mutes)if(!contains(r,m.part)){++muteCount;auto n=midi_note_mute::find(b.mutes,m.part,m.id);if(!n||n->muted!=m.muted)return false;}if(muteCount!=b.mutes.size())return false;
 for(auto&m:a.music)if(!contains(r,m.part)){const track_folder::Music*n=nullptr;for(auto&x:b.music)if(x.part==m.part)n=&x;if(!n||!normalLeftFramesEqual(*m.frame,*n->frame))return false;}
 if(bool(a.audioGraph)!=bool(b.audioGraph))return false;if(a.audioGraph){if(a.audioGraph->audio.size()!=b.audioGraph->audio.size())return false;for(auto&x:a.audioGraph->audio){auto y=audio_event_geometry::find(*b.audioGraph,x.id);if(!y||!audio_event_geometry::audioSame(x,*y))return false;}}
 if(a.tree.visited<r.targets.size()||b.tree.visited!=a.tree.visited-r.targets.size())return false;
 auto expected=a.tree;expected.visited=b.tree.visited;expected.nodes.erase(std::remove_if(expected.nodes.begin(),expected.nodes.end(),[&](const project_track_tree::Node&n){return contains(r,n.id);}),expected.nodes.end());
 for(size_t i=0;i<expected.nodes.size();++i)expected.nodes[i].path=b.tree.nodes[i].path;
 return project_track_tree::same(expected,b.tree);
}
static bool active(BridgeUnknown*p){auto q=currentProjectOwned();bool ok=q==p;if(q)q->release();return ok;}
static bool ownedOnly(){auto p=collectNativeOrdinaryEditPending();return !p.overflow&&p.count==1&&!strcmp(p.names[0],"midi_parts_delete_owned_or_unknown")&&p.receiptIds[0]==receipt.serial;}
static void emitIds(FILE*f,const std::vector<Target>&targets){fputc('[',f);for(size_t i=0;i<targets.size();++i){if(i)fputc(',',f);fprintf(f,"\"%llx\"",(unsigned long long)targets[i].id);}fputc(']',f);}
static void emitTargets(FILE*f,const Request&r,const Snapshot&s){
 fputc('[',f);for(size_t i=0;i<r.targets.size();++i){if(i)fputc(',',f);auto&t=r.targets[i];const track_folder::Music*music=nullptr;
  const project_track_tree::Node*node=nullptr;for(auto&m:s.music)if(m.part==t.id)music=&m;for(auto&n:s.tree.nodes)if(n.id==t.id&&n.path==t.path)node=&n;
  fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":[",(unsigned long long)t.id);
  for(size_t k=0;k<t.path.size();++k){if(k)fputc(',',f);fprintf(f,"%u",t.path[k]);}
  fputs("],\"parent_event_ref\":",f);if(node)fprintf(f,"\"%llx\"",(unsigned long long)node->parent);else fputs("null",f);
  fputs(",\"name\":",f);emitRenameWideJson(f,node&&node->nameKnown?node->name.c_str():nullptr);
  fputs(",\"stored_child_count\":",f);if(music)fprintf(f,"%d",music->frame->part.all.read.count);else fputs("null",f);
  fputs(",\"part_start_seconds\":",f);if(music)fprintf(f,"%.17g",music->frame->part.all.partStart);else fputs("null",f);
  fputs(",\"part_end_seconds\":",f);if(music)fprintf(f,"%.17g",music->frame->part.all.partStart+music->frame->part.all.partDuration);else fputs("null",f);
  fputs(",\"content_scope\":\"all_stored_children_including_outside_playback_bounds\",\"locked_or_grouped_policy_verified\":false}",f);
 }fputc(']',f);
}
}
static bool midiPartDeletePending(){return midi_part_delete::receipt.project!=nullptr;}
static uint64_t midiPartDeleteSerial(){return midi_part_delete::receipt.serial;}
static uint64_t midiPartDeleteRevision(){return midi_part_delete::receipt.revision;}
static BridgeUnknown*midiPartDeleteOwnerRoot(){return midi_part_delete::receipt.project;}
static void midiPartDeleteCleanup(const char*reason){midi_part_delete::plan.clear();if(reason&&!strcmp(reason,"bridge_stop"))midi_part_delete::receipt.clear();}
static void midiPartDeleteProjectChanged(uintptr_t){/* Explicit owner recovery; never discard a pending receipt on project switch. */}
static void previewDeleteMidiParts(FILE*f,unsigned long long id,const char*arg){using namespace midi_part_delete;Request r;
 if(!parse(arg,r)||r.pid!=GetCurrentProcessId()){controlError(f,"explicit_PID_root_Part_targets_and_content_policy_required");return;}
 if(collectNativeOrdinaryEditPending().any()){controlError(f,"resolve_pending_receipts_before_Part_delete_preview");return;}
 auto p=currentProjectOwned();if(!p||(uintptr_t)p!=r.root){if(p)p->release();controlError(f,"expected_active_project_mismatch");return;}
 auto before=std::make_unique<Snapshot>(),after=std::make_unique<Snapshot>();std::vector<std::unique_ptr<Lease>>leases;const char*error=nullptr;
 bool ready=midi_part_delete::capture(p,*before)&&resolve(p,r,*before,leases,error)&&midi_part_delete::capture(p,*after)&&midi_part_delete::sameSnapshot(*before,*after)&&active(p)&&existingDeleteBinary((const unsigned char*)GetModuleHandleW(nullptr));
 if(!ready){const char*why=error?error:before->error?before->error:after->error?after->error:"complete_stable_current_context_and_Remove_profile_required";p->release();controlError(f,why);return;}
 plan.clear();plan.req=r;plan.before=std::move(before);plan.project=p;p->addRef();plan.token=(id^(uint64_t)r.root^GetTickCount64())|1;plan.at=GetTickCount64();
 fprintf(f,"\"ok\":true,\"read_only\":true,\"plan_valid_for_ms\":300000,\"plan_token\":\"%016llx\",\"content_policy\":\"%s\",\"Submit_called\":false,\"targets\":",(unsigned long long)plan.token,r.includeContents?"include_contents":"empty_only");emitTargets(f,r,*plan.before);fputs(",\"scope\":\"Part_containers_and_all_stored_content_not_individual_Note_Erase\"}",f);p->release();
}
static void deleteMidiParts(FILE*f,unsigned long long id,const char*arg){using namespace midi_part_delete;unsigned pid=0;uintptr_t root=0;uint64_t token=0;
 if(!midiPartCreateControlRequest(arg,pid,root,token,"expected_plan")||token!=plan.token||root!=plan.req.root||!plan.before||GetTickCount64()-plan.at>300000){controlError(f,"current_PID_root_plan_required_or_expired_repreview_no_Remove");return;}
 if(collectNativeOrdinaryEditPending().any()){controlError(f,"pending_receipt_blocks_Part_delete");return;}
 auto p=currentProjectOwned();auto before=std::make_unique<Snapshot>();std::vector<std::unique_ptr<Lease>>leases;BridgeUnknown*edit=nullptr;const char*error=nullptr;
 auto release=[&]{if(edit)edit->release();if(p)p->release();};
 if(!p||p!=plan.project||(uintptr_t)p!=root||!midi_part_delete::capture(p,*before)||!midi_part_delete::sameSnapshot(*plan.before,*before)||!resolve(p,plan.req,*before,leases,error)||!existingDeleteBinary((const unsigned char*)GetModuleHandleW(nullptr))){release();controlError(f,error?error:"preview_context_changed_no_Remove");return;}
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,(const unsigned char*)GetModuleHandleW(nullptr))){release();controlError(f,"private_mode0_aggregate_unavailable_no_Remove");return;}
 size_t queued=0;bool stage=true;for(auto&lease:leases){if(existingDeleteInvokeRemove(edit,lease->find.parentContext,lease->find.event)!=OK){stage=false;break;}++queued;}
 auto staged=std::make_unique<Snapshot>();bool unchanged=midi_part_delete::capture(p,*staged)&&midi_part_delete::sameSnapshot(*before,*staged)&&active(p);
 if(!stage||!unchanged){if(edit){edit->release();edit=nullptr;}auto after=std::make_unique<Snapshot>();bool known=midi_part_delete::capture(p,*after)&&midi_part_delete::sameSnapshot(*before,*after)&&active(p);
  if(!known){receipt.clear();receipt.project=p;p->addRef();receipt.root=root;receipt.serial=id;receipt.unknown=true;receipt.before=std::move(before);receipt.targets=plan.req.targets;}
  fprintf(f,"\"ok\":false,\"Submit_called\":false,\"queued_Remove_count\":%llu,\"known_precommit_project_unchanged\":%s,\"receipt_preserved\":%s,\"receipt_id\":\"%016llx\",\"automatic_retry\":false,\"error\":\"Remove_not_deferred_or_staging_refused_no_Submit\"}",(unsigned long long)queued,known?"true":"false",known?"false":"true",(unsigned long long)receipt.serial);plan.clear();release();return;}
 receipt.clear();receipt.project=p;p->addRef();receipt.root=root;receipt.serial=id;receipt.created=plan.req.targets[0].id;receipt.targets=plan.req.targets;receipt.history=before->history;receipt.previous=before->undo;receipt.before=std::move(before);receipt.unknown=true;
 wchar_t label[160];swprintf_s(label,L"Codex MIDI Part container delete %lu %llu",GetCurrentProcessId(),id);bridge_edit::submit(edit,p,label);++receipt.revision;receipt.entry=bridge_edit::top<Entry>(receipt.history);
 bool owned=active(p)&&receipt.entry&&receipt.entry!=receipt.previous&&supportedHistoryEntry(receipt.entry)&&ownedHistoryLabel(receipt.entry,label)&&partLengthHistoryEntryState(receipt.entry,1);
 if(owned){receipt.entryRef=partLengthRetainHistoryEntry(receipt.entry);receipt.applied=receipt.entryRef!=nullptr;receipt.unknown=!receipt.applied;}
 receipt.after=std::make_unique<Snapshot>();auto again=std::make_unique<Snapshot>();bool read=midi_part_delete::capture(p,*receipt.after)&&midi_part_delete::capture(p,*again);bool stable=read&&midi_part_delete::sameSnapshot(*receipt.after,*again)&&active(p)&&checkedProjectHistory(p,&error)==receipt.history&&bridge_edit::top<Entry>(receipt.history)==receipt.entry&&!bridge_edit::historyBusy(slot<Flag>(receipt.history,14)(receipt.history));receipt.afterStable=stable;
 bool survivorsEvaluated=receipt.applied&&stable;bool survivorsVerified=survivorsEvaluated&&survivors(*receipt.before,*receipt.after,plan.req);receipt.verified=survivorsEvaluated&&survivorsVerified;
 fprintf(f,"\"ok\":%s,\"Submit_called\":true,\"queued_Remove_count\":%llu,\"effect_verified\":%s,\"native_history_owned\":%s,\"after_complete_and_stable\":%s,\"receipt_id\":\"%016llx\",\"receipt_preserved\":true,\"automatic_retry\":false,\"targeted_part_refs\":",receipt.verified?"true":"false",(unsigned long long)queued,receipt.verified?"true":"false",receipt.applied?"true":"false",stable?"true":"false",(unsigned long long)receipt.serial);emitIds(f,receipt.targets);fprintf(f,",\"postcondition_diagnostics\":{\"before_tree_visited\":%u,\"after_tree_visited\":%s,\"target_count\":%llu,\"survivors_evaluated\":%s,\"survivors_verified\":%s}",receipt.before->tree.visited,read?std::to_string(receipt.after->tree.visited).c_str():"null",(unsigned long long)receipt.targets.size(),survivorsEvaluated?"true":"false",survivorsEvaluated?(survivorsVerified?"true":"false"):"null");fputs(",\"deleted_part_refs\":",f);if(receipt.verified)emitIds(f,receipt.targets);else fputs("null",f);fputs(",\"error\":",f);jsonString(f,receipt.verified?nullptr:"submitted_result_or_protected_frame_unverified_inspect_owned_receipt_no_replay");fputc('}',f);plan.clear();release();
}

static void controlDeletedMidiParts(FILE*f,const char*arg,bool inspect){using namespace midi_part_delete;char body[200]{};const char*action="inspect";if(!inspect){if(!arg){controlError(f,"explicit_receipt_control_required");return;}auto suffix=strrchr(arg,':');if(!suffix||strncmp(suffix,":action=",8)||(strcmp(suffix+8,"undo")&&strcmp(suffix+8,"retain")&&strcmp(suffix+8,"abandon"))||(size_t)(suffix-arg)>=sizeof(body)){controlError(f,"explicit_undo_retain_or_abandon_action_required");return;}memcpy(body,arg,suffix-arg);action=suffix+8;arg=body;}unsigned pid=0;uintptr_t root=0;uint64_t serial=0;if(!midiPartCreateControlRequest(arg,pid,root,serial,"receipt_id")||receipt.serial!=serial||receipt.root!=root||!receipt.project){controlError(f,"expected_PID_root_owned_receipt_mismatch_no_control");return;}auto&r=receipt;auto p=currentProjectOwned();const char*error=nullptr;void*h=p?checkedProjectHistory(p,&error):nullptr;bool active=p&&p==r.project&&(uintptr_t)p==root;auto now=std::make_unique<Snapshot>(),again=std::make_unique<Snapshot>();bool captured=active&&midi_part_delete::capture(p,*now)&&midi_part_delete::capture(p,*again);auto fresh=currentProjectOwned();bool rootSame=fresh==p;if(fresh)fresh->release();bool stable=captured&&rootSame&&midi_part_delete::sameSnapshot(*now,*again);bool historyExact=active&&h==r.history&&h&&partLengthHistoryTransitionBinary(h)&&!bridge_edit::historyBusy(slot<Flag>(h,14)(h))&&checkedProjectHistory(p,&error)==h&&r.entry&&bridge_edit::top<Entry>(h)==r.entry&&partLengthHistoryEntryState(r.entry,1);bool afterExact=stable&&r.after&&midi_part_delete::sameSnapshot(*r.after,*now,false);bool owned=ownedOnly();auto qualification=midi_part_create_core::eligibility(r.applied,r.unknown,r.afterStable,owned,historyExact,afterExact,r.verified);bool undoEligible=qualification.undo,retainEligible=qualification.retain;bool abandonEligible=r.unknown&&!r.applied;/* Same reasoning as the create path: abandon reads no native state, so it must not require an active
 project. A delete that went unknown and then lost its project had NO exit at all -- not undo, not retain,
 not abandon -- so the host refused work until it was restarted. */bool eligible=!strcmp(action,"undo")?undoEligible:!strcmp(action,"retain")?retainEligible:abandonEligible;if(inspect){fputs("\"targeted_part_refs\":",f);emitIds(f,r.targets);fputs(",\"deleted_part_refs\":",f);if(r.verified)emitIds(f,r.targets);else fputs("null",f);fputc(',',f);fprintf(f,"\"ok\":true,\"read_only\":true,\"receipt_id\":\"%016llx\",\"first_targeted_Part_ref\":\"%llx\",\"submitted_result_unknown\":%s,\"effect_verified\":%s,\"active_owned_root\":%s,\"two_complete_snapshots_stable\":%s,\"exact_owned_history_top_state1\":%s,\"full_after_snapshot_matches\":%s,\"exclusive_pending_owner\":%s,\"Undo_eligible\":%s,\"Retain_eligible\":%s,\"history_command_called\":false,\"receipt_modified\":false}",(unsigned long long)r.serial,(unsigned long long)r.created,r.unknown?"true":"false",r.verified?"true":"false",active?"true":"false",stable?"true":"false",historyExact?"true":"false",afterExact?"true":"false",owned?"true":"false",undoEligible?"true":"false",retainEligible?"true":"false");if(p)p->release();return;}if(!eligible){if(p)p->release();controlError(f,!strcmp(action,"abandon")?"abandon_requires_an_unknown_unapplied_receipt":!active?"owned_project_inactive_no_control":!r.applied||r.unknown?"removal_history_ownership_unknown_no_control":!strcmp(action,"retain")&&!r.verified?"known_removal_effect_unverified_no_Retain_inspect_owned_Undo_eligibility":!historyExact?"owned_history_top_state_changed_no_control":!afterExact?"deleted_Parts_or_protected_snapshot_changed_no_control":"other_pending_receipts_no_control");return;}if(!strcmp(action,"abandon")){/* ABANDONING A DELETE IS THE MOST DANGEROUS ABANDON THERE IS, so the reply says so. The receipt is unknown because a Submit was issued and its history entry could not be recognised, so the targeted Part containers and every note stored in them may ALREADY BE GONE. Clearing the receipt releases ownership so the global pending gate can reopen; no native call is made, nothing is restored, and no undo is attempted. Before this branch existed an unknown delete receipt had no exit of any kind: eligibility() requires !unknown for both undo and retain, and nothing else cleared it except host shutdown. */unsigned long long targetCount=(unsigned long long)r.targets.size();unsigned long long first=(unsigned long long)(r.targets.empty()?0:r.targets[0].id);bool projectVerified=active;if(projectVerified)r.clear();else{r.abandonNoRelease();r.targets.clear();}if(p)p->release();fprintf(f,"\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"native_mutation_not_claimed\":true,\"may_have_deleted_the_targeted_Parts\":true,\"targeted_Part_count_at_abandon\":%llu,\"first_untracked_target_ref\":\"%llx\",\"owned_project_active_at_abandon\":%s,\"no_automatic_undo\":true,\"no_automatic_retry\":true,\"saved\":false,\"next_step\":\"An unconfirmed whole-Part delete may already have removed these containers and their stored notes, and this bridge no longer owns them. Inspect the project, and reopen the saved copy if that content is needed. This action restores nothing.\"}",targetCount,first,projectVerified?"true":"false");return;}if(!strcmp(action,"retain")){r.clear();p->release();fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"project_content_changed\":false,\"saved\":false}",f);return;}r.unknown=true;r.applied=false;++r.revision;bool called=bridge_edit::step<Flag>(h,5);auto after=std::make_unique<Snapshot>();bool read=midi_part_delete::capture(p,*after);auto end=currentProjectOwned();bool sameRoot=end==p;if(end)end->release();bool restored=called&&read&&sameRoot&&midi_part_delete::sameSnapshot(*r.before,*after,false)&&checkedProjectHistory(p,&error)==h&&bridge_edit::top<Entry>(h)==r.previous&&bridge_edit::redo<Entry>(h)==r.entry&&partLengthHistoryEntryState(r.entry,2);fprintf(f,"\"ok\":%s,\"Undo_called\":true,\"native_Undo_return\":%s,\"deleted_Parts_restored_and_original_snapshot_verified\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"saved\":false,\"error\":",restored?"true":"false",called?"true":"false",restored?"true":"false",restored?"false":"true");jsonString(f,restored?nullptr:"owned_Undo_result_unknown_or_restore_unverified_no_replay");fputc('}',f);p->release();if(restored)r.clear();}
