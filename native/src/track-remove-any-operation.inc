#include "bridge-edit-ambient.hpp"
#include <unordered_set>
#include <optional>
// Deploy 16: remove tracks of ANY kind through the original Project/Remove Selected Tracks GAction.
//
// WHY A NEW OPERATION. remove_project_tracks (track-remove-operation.inc) snapshots the subtree for an owned
// receipt and only understands MIDI/Folder/MIDI-Part classes, so it refuses Audio, Instrument, Sampler,
// Group/FX/VCA channels, Marker/Chord/Tempo/Signature/Ruler tracks. The stock command itself is
// class-agnostic; what was class-specific was our proof. This operation keeps the proof class-agnostic:
//
//   preview_remove_tracks_any:expected_pid=..:expected_root=..:hwnd=..:selected=<refs>:side_effect_policy=keep_native_behavior:content_policy=<p>
//   remove_tracks_any:...:selected=<refs>:expected_plan=<16 hex>:side_effect_policy=keep_native_behavior:content_policy=<p>
//   inspect_project_history_tops   READ ONLY: current undo/redo top tokens (used to prove one entry / undo)
//
// Apply, in ONE request on the host UI thread, no pending receipt:
//   1. complete Project snapshot + exact Project HWND / receiver binding (the GAction goes to the verified
//      Project receiver, not to whatever has keyboard focus);
//   2. class-agnostic plan (track-remove-any-core.hpp): targets + all descendants; auto channel container
//      folders are never targets; content_policy decides whether descendants may go;
//   3. original bulk selection replacement to exactly the targets, verified by a fresh full snapshot whose
//      tree, music, Folder links and history are otherwise unchanged;
//   4. the stock GAction with the action-local "No Dialog" integer (source-pinned, no confirmation modal,
//      no global preference change), CanInterpret then Interpret;
//   5. fresh full snapshot: removed set gone, every survivor (any class) unchanged in parent/order/name/class,
//      surviving MIDI music + Note mutes + Audio geometry unchanged, survivor Folder links unchanged,
//      exactly one new undo top in state 1 with an empty redo.
// Any refusal after step 3 restores the previous selection with the same setter and reports whether the
// restore was verified. Undo is the project history's own (Edit|Undo); the reply gives the history tokens
// so the caller can prove that one Undo returns exactly to the pre-removal top.
#include "track-remove-any-core.hpp"
namespace track_remove_any {
static constexpr uintptr_t channelTrackGenericVT=0x61e3fd8; // Group/FX/VCA/Input/Output channel track (live 15.0.6.139)
static std::vector<track_remove_any_core::Node> nodes(const project_track_tree::Frame&f,uintptr_t b){
 std::vector<track_remove_any_core::Node>v;
 for(auto&n:f.nodes){const char*k=n.type.verified?n.type.type->kind:"";
  v.push_back({n.id,n.parent,n.track,n.track&&!strcmp(k,"native_folder_track"),n.track&&n.vt==b+channelTrackGenericVT,
               !n.track&&(!strcmp(k,"midi_part")||!strcmp(k,"audio_event")||!strcmp(k,"audio_part"))});}
 return v;
}
static track_remove_any_core::Policy policy(const track_remove::Request&r){
 using P=track_remove_any_core::Policy;return r.includeFolders?P::IncludeFolderContents:r.includeContents?P::IncludeContents:P::RefuseContents;
}
static const char*policyName(const track_remove::Request&r){return r.includeFolders?"include_folder_contents":r.includeContents?"include_contents":"refuse_contents";}
static std::vector<uintptr_t> selectedTracks(const project_track_tree::Frame&f){std::vector<uintptr_t>v;for(auto&n:f.nodes)if(n.track&&n.selection.known&&n.selection.selected)v.push_back(n.id);std::sort(v.begin(),v.end());return v;}
static bool has(const std::vector<uintptr_t>&v,uintptr_t id){return std::find(v.begin(),v.end(),id)!=v.end();}
// D83. Keep the pre-existing complete tree, selection, history, Data,
// MIDI peer identity and Note-mute proof. Reuse only the D81 read windows.
static bool captureRemoval(BridgeUnknown*p,uintptr_t b,track_folder::Snapshot&now,
                           const track_folder::Snapshot*before=nullptr)try{
 if(!track_folder::captureState(p,b,now,nullptr,false,false,true))return false;
 // Only when removal of the last Audio/Instrument track dropped the optional
 // graph and MIDI still exists. Keep the independent pure-MIDI census above
 // and take a *new* full graph, so contentSurvivors can compare like for like.
 // No graph is reconstructed from previous data. Empty projects stay unchanged.
 if(!before||!before->audioGraph||now.audioGraph||now.music.empty())return true;
 auto fail=[&](const char*why){now.complete=false;now.error=why;return false;};
 auto graph=std::make_unique<audio_event_geometry::Graph>();
 if(!audio_event_geometry::captureGraph(p,(const unsigned char*)b,*graph)||
    !graph->complete||graph->lite||graph->audioReused||graph->midiReused)
  return fail(graph->error?graph->error:"fresh_complete_post_removal_graph_unavailable");
 if(graph->midi.size()!=now.music.size())return fail("post_removal_MIDI_graph_inventory_mismatch");
 std::unordered_map<uintptr_t,const audio_event_geometry::Midi*>byID;
 byID.reserve(graph->midi.size());
 for(const auto&row:graph->midi)
  if(!row.id||!row.frame||!row.frame->part.all.complete||row.frame->part.all.partId!=row.id||
     !byID.emplace(row.id,&row).second)return fail("post_removal_MIDI_graph_identity_unavailable");
 for(const auto&part:now.music){
  const auto at=byID.find(part.part);
  if(at==byID.end()||!part.frame||!normalLeftFramesEqual(*part.frame,*at->second->frame))
   return fail("post_removal_MIDI_graph_and_formal_frame_differ");
  byID.erase(at);
 }
 if(!byID.empty())return fail("post_removal_MIDI_graph_inventory_mismatch");
 now.audioGraph=std::move(graph);
 return true;
}catch(const std::bad_alloc&){now.complete=false;now.error="post_removal_graph_allocation_failed";return false;}
 catch(const std::length_error&){now.complete=false;now.error="post_removal_graph_size_unrepresentable";return false;}
// D84. Index only immutable local rows. Preserve the old first match
// (note mutes and Audio) vs. last match (music and graph MIDI), even on
// duplicate identities. Small rows and allocation pressure use linear lookup.
template<class Key,class Hash=std::hash<Key>,class Rows,class KeyOf,class Removed,class Equal,class Linear>
static bool retainedRows(const Rows&before,const Rows&after,bool first,KeyOf key,Removed removed,Equal equal,Linear linear){
 using Row=typename Rows::value_type;
 std::optional<std::unordered_map<Key,const Row*,Hash>> index;
 if(after.size()>(first?1024u:512u))try{
  index.emplace().reserve(after.size());
  for(const auto&row:after){
   if(first)index->try_emplace(key(row),&row);else index->insert_or_assign(key(row),&row);
  }
 }catch(const std::bad_alloc&){index.reset();}catch(const std::length_error&){index.reset();}
 size_t kept=0;
 for(const auto&row:before){
  if(removed(row))continue;
  ++kept;
  const Row*match=nullptr;
  if(index){auto pos=index->find(key(row));if(pos!=index->end())match=pos->second;}
  else match=linear(row);
  if(!match||!equal(row,*match))return false;
 }
 return kept==after.size();
}
// Surviving MIDI music, Note mutes and Audio geometry are unchanged; removed MIDI Parts/Audio events are gone.
static bool contentSurvivors(const track_folder::Snapshot&a,const track_folder::Snapshot&b,const std::vector<uintptr_t>&removed){
 if(!a.complete||!b.complete)return false;
 std::optional<std::unordered_set<uintptr_t>> ids;
 if(removed.size()>32)try{
  ids.emplace().reserve(removed.size());ids->insert(removed.begin(),removed.end());
 }catch(const std::bad_alloc&){ids.reset();}catch(const std::length_error&){ids.reset();}
 auto gone=[&](uintptr_t id){return ids?ids->count(id)!=0:has(removed,id);};
 auto byPart=[](const auto&row){return row.part;};
 auto byId=[](const auto&row){return row.id;};
 auto partGone=[&](const auto&row){return gone(row.part);};
 auto eventGone=[&](const auto&row){return gone(row.id);};
 auto framesEqual=[](const auto&l,const auto&r){return normalLeftFramesEqual(*l.frame,*r.frame);};
 if(!retainedRows<uintptr_t>(a.music,b.music,false,byPart,partGone,framesEqual,
    [&](const auto&row){const track_folder::Music*match=nullptr;for(const auto&r:b.music)if(row.part==r.part)match=&r;return match;}))return false;
 if(!retainedRows<midi_note_mute::StateKey,midi_note_mute::StateKeyHash>(
    a.mutes,b.mutes,true,[](const auto&r){return midi_note_mute::StateKey{r.part,r.id};},
    partGone,[](const auto&l,const auto&r){return l.muted==r.muted;},
    [&](const auto&row){return midi_note_mute::find(b.mutes,row.part,row.id);}))return false;
 if(bool(a.audioGraph)!=bool(b.audioGraph)){
  // Removing the last Audio/Instrument track legitimately drops the graph; nothing may survive in it then.
  if(!a.audioGraph||b.audioGraph)return false;for(auto&e:a.audioGraph->audio)if(!gone(e.id))return false;for(auto&e:a.audioGraph->midi)if(!gone(e.id))return false;return true;}
 if(a.audioGraph){auto&x=*a.audioGraph;auto&y=*b.audioGraph;if(!x.complete||!y.complete)return false;
  if(!retainedRows<uintptr_t>(x.audio,y.audio,true,byId,eventGone,[](const auto&l,const auto&r){return audio_event_geometry::audioSame(l,r);},
     [&](const auto&row){return audio_event_geometry::find(y,row.id);}))return false;
  if(!retainedRows<uintptr_t>(x.midi,y.midi,false,byId,eventGone,framesEqual,
     [&](const auto&row){const audio_event_geometry::Midi*match=nullptr;for(const auto&r:y.midi)if(row.id==r.id)match=&r;return match;}))return false;}
 return true;
}
// Every survivor node keeps parent/order/name/class/type; selection flags and shifted paths may follow
// native behaviour (Cubase selects the track that follows a removal).
static bool survivorsExact(const track_folder::Snapshot&a,const track_folder::Snapshot&b,const std::vector<uintptr_t>&gone){
 auto x=a.tree,y=b.tree;x.nodes.erase(std::remove_if(x.nodes.begin(),x.nodes.end(),[&](const project_track_tree::Node&n){return has(gone,n.id);}),x.nodes.end());
 if(x.nodes.size()!=y.nodes.size())return false;x.visited=y.visited;
 // Non-generic children are counted, not listed; removed tracks may take some with them, never add any.
 if(y.nonGeneric>x.nonGeneric)return false;x.nonGeneric=y.nonGeneric;
 for(size_t i=0;i<x.nodes.size();++i){x.nodes[i].path=y.nodes[i].path;x.nodes[i].selection.selected=y.nodes[i].selection.selected=false;}
 return project_track_tree::same(x,y);
}
// Folder links of survivors. Deploy 17 (live, deploy 16): removing a child changes the derived content
// summary of every surviving ancestor Folder (incl. the auto 编组/效果 containers), so for those only the
// link identity is compared; every other Folder's link, summary and flags must be exact.
static bool linkSurvivors(const track_folder::Snapshot&a,const track_folder::Snapshot&b,const std::vector<uintptr_t>&gone,std::vector<uintptr_t>&relaxed){
 relaxed.clear();std::vector<uintptr_t>anc;
 for(auto&n:a.tree.nodes)if(has(gone,n.id))for(uintptr_t up=n.parent;up;){if(has(gone,up))break;if(!has(anc,up))anc.push_back(up);uintptr_t next=0;for(auto&m:a.tree.nodes)if(m.id==up)next=m.parent;up=next;}
 std::vector<track_folder_associated::Row>x,y,xs,ys;
 for(auto&r:a.associated){if(has(gone,r.folder))continue;(has(anc,r.folder)?xs:x).push_back(r);}
 for(auto&r:b.associated)(has(anc,r.folder)?ys:y).push_back(r);
 if(!track_folder_associated::same(x,y,false)||!track_folder_associated::sidecarFlagsSame(x,y)||xs.size()!=ys.size())return false;
 for(auto&r:xs){const track_folder_associated::Row*m=nullptr;for(auto&q:ys)if(q.folder==r.folder){if(m)return false;m=&q;}
  if(!m||m->folderPrimary!=r.folderPrimary||m->target!=r.target||m->targetGeneric!=r.targetGeneric||m->targetTrack!=r.targetTrack||
     m->type!=r.type||m->writable!=r.writable||m->setter!=r.setter||m->ownedSidecar!=r.ownedSidecar||m->name!=r.name)return false;
  relaxed.push_back(r.folder);}
 return true;
}
static void emitRefs(FILE*f,const std::vector<uintptr_t>&ids){fputc('[',f);for(size_t i=0;i<ids.size();++i)fprintf(f,"%s\"%llx\"",i?",":"",(unsigned long long)ids[i]);fputc(']',f);}
static void emitScope(FILE*f,const project_track_tree::Frame&t,const std::vector<uintptr_t>&ids,uintptr_t b){
 fputc('[',f);bool comma=false;for(auto&n:t.nodes)if(has(ids,n.id)){if(comma)fputc(',',f);comma=true;
  fprintf(f,"{\"event_ref\":\"%llx\",\"parent_ref\":\"%llx\",\"track\":%s,\"class_rva\":",(unsigned long long)n.id,(unsigned long long)n.parent,n.track?"true":"false");
  if(n.vt>=b&&n.vt-b<0x8000000)fprintf(f,"\"%llx\"",(unsigned long long)(n.vt-b));else fputs("null",f);
  fputs(",\"kind\":",f);jsonString(f,n.type.verified?n.type.type->kind:nullptr);fputs(",\"name\":",f);emitRenameWideJson(f,n.nameKnown?n.name.c_str():nullptr);fputc('}',f);}
 fputc(']',f);
}
static void* historyTop(BridgeUnknown*p,int slotIndex){const char*why=nullptr;void*h=p?checkedProjectHistory(p,&why):nullptr;if(!h)return nullptr;using Entry=void*(*)(void*);return slot<Entry>(h,slotIndex)(h);}
}

static void inspectProjectHistoryTops(FILE*f){
 auto p=currentProjectOwned();if(!p){controlError(f,"no_current_project");return;}
 const char*why=nullptr;void*h=checkedProjectHistory(p,&why);if(!h){p->release();controlError(f,why);return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 void*undo=bridge_edit::top<Entry>(h);void*redo=bridge_edit::redo<Entry>(h);bool busy=bridge_edit::historyBusy(slot<Flag>(h,14)(h));
 fprintf(f,"\"ok\":true,\"read_only\":true,\"root\":\"%llx\",\"undo_entry\":\"%llx\",\"redo_entry\":\"%llx\",\"inhibited_or_active_group\":%s,\"undo_state\":%d,\"redo_state\":%d}",
  (unsigned long long)(uintptr_t)p,(unsigned long long)(uintptr_t)undo,(unsigned long long)(uintptr_t)redo,busy?"true":"false",
  undo?(partLengthHistoryEntryState(undo,1)?1:partLengthHistoryEntryState(undo,2)?2:0):-1,redo?(partLengthHistoryEntryState(redo,2)?2:partLengthHistoryEntryState(redo,1)?1:0):-1);
 p->release();
}

static void previewOrRemoveTracksAny(FILE*f,unsigned long long requestId,const char*arg,bool apply){
 using namespace track_remove_any;track_remove::Request req;
 if(!track_remove::parse(arg,req,apply)||req.pid!=GetCurrentProcessId()){controlError(f,"explicit_PID_root_Project_HWND_targets_plan_and_content_policy_required");return;}
 if(collectNativeActivationPending().any()){controlError(f,"pending_receipt_requires_explicit_resolution");return;}
 track_folder::Context c;c.req=req;c.b=(uintptr_t)GetModuleHandleW(nullptr);c.project=currentProjectOwned();c.requiredRows=req.selected;
 auto fail=[&](const char*why){fputs("\"ok\":false,\"Interpret_called\":false,\"selection_setter_called\":false,\"automatic_retry\":false,\"error\":",f);jsonString(f,why);track_folder::emitBindingDiagnostic(f,c);fputc('}',f);};
 if(!c.project||(uintptr_t)c.project!=req.root){fail("expected_active_project_root_mismatch");return;}
 repeat_action_native::State native{c.b};
 if(!repeat_action_native::profile(&native)||!repeat_receiver::profile(c.b,nativeWindowContextRead)||!repeat_recipient::profile(c.b,nativeWindowContextRead)||!trackSelectionSetterProfile(c.b)){fail("registered_action_receiver_or_selection_setter_profile_required");return;}
 track_remove_action_tag_native::State tagProbe{c.b};if(!track_remove_action_tag_native::profile(&tagProbe)){fail("action_local_NoDialog_source_profile_required");return;}
 using L=Result(*)(void*,const unsigned char*,void**);
 if(!liveBroker||slot<L>(liveBroker,3)(liveBroker,commandServiceID,(void**)&c.service)!=OK||!c.service){fail("formal_command_service_required");return;}
 c.receiver=repeat_receiver::inspect(c.b,(uintptr_t)c.service,nativeWindowContextRead);if(!c.receiver.ok){fail("formal_receiver_unverified");return;}
 if(!captureRemoval(c.project,c.b,c.before)){fail(c.before.error?c.before.error:"complete_Project_snapshot_unavailable");return;}
 if(!c.bindForRead(true)){fail(c.bindStage&&strcmp(c.bindStage,"complete")?c.bindStage:"Project_window_is_not_the_verified_command_recipient");return;}
 std::vector<uintptr_t>removed,vanishable;
 if(auto why=track_remove_any_core::plan(nodes(c.before.tree,c.b),req.selected,policy(req),removed,vanishable)){fail(why);return;}
 // No implicit deletion through Folder forwarding links that leave the removal set.
 // Deploy 17 (live, deploy 16): a Folder holding Audio/Instrument tracks links its own Folder Data object
 // that is not qualified as an "owned sidecar" and is no Project track (targetTrack 0). It is reached only
 // through that Folder and goes with it, so it is accepted when no other Folder links the same object. A link
 // to a visible track outside the removal set still refuses.
 for(auto&r:c.before.associated){bool inside=has(removed,r.folder);
  if(inside){if(r.target&&!r.ownedSidecar){if(r.targetTrack&&!has(removed,r.targetTrack)){fail("Folder_forward_target_outside_removal_set");return;}
    if(!r.targetTrack)for(auto&o:c.before.associated)if(o.folder!=r.folder&&(o.target==r.target||(r.targetGeneric&&o.targetGeneric==r.targetGeneric))){fail("shared_Folder_data_link_outside_removal_set");return;}}}
  else if(r.target&&(has(removed,r.targetTrack)||has(removed,r.targetGeneric))){fail("removal_reaches_another_Folder_forward_target");return;}}
 // The selection model is exactly the targets: Folder data links are not Project tracks.
 std::vector<uintptr_t>model=req.selected;std::sort(model.begin(),model.end());const char*why=nullptr;
 NativeTransportState transport;if(!readNativeTransport(transport,&why)){fail("transport_unreadable");return;}
 if(!c.preflight(false,false,true)){fail("fresh_Project_tree_music_selection_history_or_route_changed");return;}
 uint64_t token=track_folder::fingerprint(c)^0x414e595452454d56ULL^(req.includeContents?0x4d49444950415254ULL:0)^(req.includeFolders?0x464f4c4445524d49ULL:0);for(auto id:req.selected){token^=id;token*=1099511628211ull;}if(!token)token=1;
 auto beforeSelected=selectedTracks(c.before.tree);
 if(!apply){
  fprintf(f,"\"ok\":true,\"read_only\":true,\"Interpret_called\":false,\"selection_setter_called\":false,\"plan_token\":\"%016llx\",\"content_policy\":\"%s\",\"target_refs\":",(unsigned long long)token,policyName(req));
  emitRefs(f,req.selected);fputs(",\"removal_scope\":",f);emitScope(f,c.before.tree,removed,c.b);fputs(",\"vanishable_container_refs\":",f);emitRefs(f,vanishable);
  fputs(",\"current_selected_track_refs\":",f);emitRefs(f,beforeSelected);
  fprintf(f,",\"undo_entry\":\"%llx\",\"redo_entry\":\"%llx\",\"Project_receiver_verified\":true,\"native_confirmation_policy\":\"action_local_No_Dialog_integer1\"}",(unsigned long long)(uintptr_t)c.before.undo,(unsigned long long)(uintptr_t)c.before.redo);
  return;
 }
 if(req.token!=token){fail("removal_preview_conflict_repreview_required");return;}
 // History/target lifetime pins before any write (ABA-safe pointer comparisons afterwards).
 BridgeUnknown*historyPin=nlPinHistory(c.before.history,(const unsigned char*)c.b);
 BridgeUnknown*previousPin=c.before.undo?partLengthRetainHistoryEntry(c.before.undo):nullptr;
 if(!historyPin||(c.before.undo&&!previousPin)){if(historyPin)historyPin->release();if(previousPin)previousPin->release();fail("retained_history_boundary_required_before_selection");return;}
 std::vector<BridgeUnknown*>pins;for(auto id:removed){auto*p=(BridgeUnknown*)id;p->addRef();pins.push_back(p);}
 auto releasePins=[&]{for(auto*p:pins)p->release();pins.clear();if(historyPin)historyPin->release();if(previousPin)previousPin->release();historyPin=previousPin=nullptr;};
 void*undoBefore=c.before.undo;void*redoBefore=c.before.redo;
 // 3. Exact selection, verified on a fresh complete snapshot.
 bool selectionCalled=true;track_selection::replaceOriginal(c,req.selected);
 auto sel=std::make_unique<track_folder::Snapshot>();
 bool selCaptured=c.active()&&captureRemoval(c.project,c.b,*sel);
 bool selVerified=selCaptured&&track_selection::selected(sel->tree,model)&&track_folder::restoredKnown(c.before,*sel)&&
   sel->history==c.before.history&&sel->undo==c.before.undo&&sel->redo==c.before.redo&&track_folder_associated::same(c.before.associated,sel->associated,false);
 auto restoreSelection=[&](const char*reason){
  // Same original bulk setter, back to the exact previous selection; reported, never retried.
  auto base=std::make_unique<track_folder::Snapshot>();bool can=c.active()&&captureRemoval(c.project,c.b,*base);
  if(can){c.before=std::move(*base);track_selection::replaceOriginal(c,beforeSelected);}
  auto now=std::make_unique<track_folder::Snapshot>();bool restored=can&&c.active()&&captureRemoval(c.project,c.b,*now)&&selectedTracks(now->tree)==beforeSelected;
  releasePins();
  fprintf(f,"\"ok\":false,\"Interpret_called\":false,\"selection_setter_called\":true,\"selection_restored\":%s,\"restored_selected_track_refs\":",restored?"true":"false");
  if(can)emitRefs(f,selectedTracks(now->tree));else fputs("null",f);
  fputs(",\"automatic_retry\":false,\"error\":",f);jsonString(f,reason);fputc('}',f);
 };
 if(!selVerified){restoreSelection(selCaptured?"exact_target_selection_not_verified_nothing_removed":"post_selection_snapshot_unavailable_nothing_removed");return;}
 c.before=std::move(*sel);
 // 4. Stock GAction with the action-local No Dialog tag.
 struct Ops{
  track_folder::Context&c;repeat_action_native::State&native;NativeTransportState expected;
  track_remove_action_tag_native::State tagState;track_remove_action_tag::Lease tag;
  bool preflight(){NativeTransportState t;const char*e=nullptr;return c.preflight(false,false,true)&&readNativeTransport(t,&e)&&transportHeld(t,expected);}
  void*allocate(){return repeat_action_native::allocate(&native,0xc0);}
  void*construct(void*p){void*q=repeat_action_native::construct(&native,p,"Project","Remove Selected Tracks");if(q!=p||!repeat_action_native::role(&native,q))return q;tag.api=track_remove_action_tag_native::api(tagState);if(!tag.attach(q,true)){tag.close();return nullptr;}return q;}
  bool role(void*p){return repeat_action_native::role(&native,p);}
  uint32_t release(void*p){(void)p;return tag.close();}
  int send(void*p,bool interpret){using Send=int(*)(void*,bool);return((Send)(c.b+0x46ab460))(p,interpret);}
 }ops{c,native,transport,track_remove_action_tag_native::State{c.b},{}};
 auto sent=track_folder_core::run(ops);
 if(!sent.interpretCalled){
  char reason[160];snprintf(reason,sizeof(reason),"%s_selection_restored_nothing_removed",ops.tag.result.error?ops.tag.result.error:sent.error?sent.error:"Interpret_not_called");
  fprintf(f,"\"CanInterpret_called\":%s,\"CanInterpret_raw\":%d,",sent.queryCalled?"true":"false",sent.can);
  restoreSelection(reason);return;
 }
 // 5. Fresh complete snapshot and class-agnostic proof.
 auto after=std::make_unique<track_folder::Snapshot>();bool captured=c.active()&&captureRemoval(c.project,c.b,*after,&c.before);
 void*undoAfter=historyTop(c.project,7);void*redoAfter=historyTop(c.project,8);
 std::vector<uintptr_t>vanished;
 bool structural=captured&&track_remove_any_core::removedExactly(nodes(c.before.tree,c.b),nodes(after->tree,c.b),removed,vanishable,vanished);
 std::vector<uintptr_t>gone=removed;gone.insert(gone.end(),vanished.begin(),vanished.end());
 bool survivors=structural&&survivorsExact(c.before,*after,gone);
 bool content=captured&&contentSurvivors(c.before,*after,removed);
 std::vector<uintptr_t>relaxedLinks;bool links=captured&&linkSurvivors(c.before,*after,gone,relaxedLinks);
 const char*e2=nullptr;
 bool history=undoAfter&&undoAfter!=undoBefore&&!redoAfter&&checkedProjectHistory(c.project,&e2)==c.before.history&&partLengthHistoryEntryState(undoAfter,1)&&(!captured||(after->history==c.before.history&&after->undo==undoAfter));
 bool verified=sent.result>0&&ops.tag.success()&&structural&&survivors&&content&&links&&history;
 fprintf(f,"\"ok\":%s,\"Interpret_called\":true,\"CanInterpret_raw\":%d,\"Interpret_raw\":%d,\"single_native_action\":true,\"selection_setter_called\":%s,\"exact_target_selection_verified\":true,\"effect_verified\":%s,"
           "\"structural_removal_verified\":%s,\"survivor_tree_exact\":%s,\"survivor_music_audio_mutes_exact\":%s,\"survivor_Folder_links_exact\":%s,\"one_new_history_top_state1\":%s,"
           "\"undo_entry_before\":\"%llx\",\"redo_entry_before\":\"%llx\",\"undo_entry_after\":\"%llx\",\"redo_entry_after\":\"%llx\",\"receipt_id\":\"0\",\"pending_receipt\":false,\"content_policy\":\"%s\",\"removed_refs\":",
         verified?"true":"false",sent.can,sent.result,selectionCalled?"true":"false",verified?"true":"false",structural?"true":"false",survivors?"true":"false",content?"true":"false",links?"true":"false",history?"true":"false",
         (unsigned long long)(uintptr_t)undoBefore,(unsigned long long)(uintptr_t)redoBefore,(unsigned long long)(uintptr_t)undoAfter,(unsigned long long)(uintptr_t)redoAfter,policyName(req));
 emitRefs(f,removed);fputs(",\"removal_scope\":",f);emitScope(f,c.before.tree,removed,c.b);fputs(",\"vanished_container_refs\":",f);emitRefs(f,vanished);
 fputs(",\"ancestor_Folder_summaries_relaxed\":",f);emitRefs(f,relaxedLinks);
 fputs(",\"after_selected_track_refs\":",f);if(captured)emitRefs(f,selectedTracks(after->tree));else fputs("null",f);
 fputs(",\"native_confirmation\":",f);track_remove_action_tag_native::emit(f,ops.tag.result);
 fprintf(f,",\"non_generic_children_before\":%u,\"non_generic_children_after\":%d",c.before.tree.nonGeneric,captured?(int)after->tree.nonGeneric:-1);
 fputs(",\"after_frame_error\":",f);jsonString(f,captured?nullptr:(after->error?after->error:"after_snapshot_unavailable"));
 fputs(",\"automatic_retry\":false,\"error\":",f);
 jsonString(f,verified?nullptr:!ops.tag.success()?"action_local_NoDialog_cleanup_unverified_reread_no_replay":!captured?"after_snapshot_unavailable_reread_no_replay":!history?"history_top_not_one_new_entry_reread_no_replay":"removal_effect_unverified_reread_no_replay");
 fputc('}',f);
 releasePins();
 (void)requestId;
}
