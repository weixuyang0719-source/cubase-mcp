namespace track_selection {
using namespace track_folder;
struct Request { track_folder::Request context; std::vector<uintptr_t> target; };
// Track selection has dynamic current and target lists. Keep the standalone
// two-argument refs() contract used by track-view-visibility unchanged.
static bool readRefs(const std::string&s,std::vector<uintptr_t>&out,size_t limit){
 if(s=="-")return true;
 if(s.empty())return false;
 size_t at=0;
 while(at<s.size()){
  auto end=s.find(',',at);if(end==std::string::npos)end=s.size();
  if(end==at||end-at>16||s[at]=='0'||out.size()>=limit)return false;
  uintptr_t v=0;
  for(size_t i=at;i<end;++i){
   const char c=s[i];unsigned d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;
   if(d>15||v>(UINTPTR_MAX-d)/16)return false;
   v=v*16+d;
  }
  if(!v||(!out.empty()&&out.back()>=v))return false;
  out.push_back(v);
  if(end<s.size()&&end+1==s.size())return false;
  at=end+1;
 }
 return true;
}
static bool refs(const std::string&s,std::vector<uintptr_t>&out){return readRefs(s,out,65536);}
static bool parse(const char*a,Request&r,bool apply){
 if(!a||strlen(a)>=bridge_ceiling::kWireBytes)return false;
 unsigned pid=0;unsigned long long root=0,hwnd=0,plan=0;int used=0;
 if(sscanf(a,"expected_pid=%u:expected_root=%llx:hwnd=%llx:current=%n",&pid,&root,&hwnd,&used)!=3||
    !used||!pid||!root||!hwnd)return false;
 char prefix[128]{};
 snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:hwnd=%llx:current=",pid,root,hwnd);
 if((size_t)used!=strlen(prefix)||strncmp(a,prefix,used))return false;
 const char*current=a+used;const char*separator=strchr(current,':');
 if(!separator||strncmp(separator,":target=",8))return false;
 const char*target=separator+8;const char*tail=strchr(target,':');
 if(!tail)return false;
 if(apply){
  int n=0;
  if(sscanf(tail,":expected_plan=%16llx%n",&plan,&n)!=1||!plan||!n)return false;
  char token[48]{};
  snprintf(token,sizeof(token),":expected_plan=%016llx",plan);
  if((size_t)n!=strlen(token)||strncmp(tail,token,n))return false;
  tail+=n;
 }
 if(strcmp(tail,":side_effect_policy=keep_native_behavior"))return false;
 const auto limit=size_t(bridge_ceiling::kRequestItems);
 if(!readRefs(std::string(current,separator),r.context.selected,limit)||
    !readRefs(std::string(target,strchr(target,':')),r.target,limit))return false;
 r.context.pid=pid;r.context.root=root;r.context.hwnd=hwnd;r.context.token=plan;r.context.apply=apply;
 return true;
}
static bool observedSelection(const project_track_tree::Frame&tree,std::vector<uintptr_t>&actual){
 if(!tree.complete||!tree.selectionRequested)return false;
 for(auto&n:tree.nodes)if(n.track){
  if(!n.selection.known)return false;
  if(n.selection.selected)actual.push_back(n.id);
 }
 std::sort(actual.begin(),actual.end());return true;
}
static bool selected(const project_track_tree::Frame&tree,const std::vector<uintptr_t>&expected){
 std::vector<uintptr_t>actual;return observedSelection(tree,actual)&&actual==expected;
}
// A complete current tree, primary QI, pinned GetSelected and the existing
// combined-list row witness are the authority for this operation. Do not route
// the request through a content-edit class list, or through a Mixer label.
static bool targets(const project_track_tree::Frame&tree,const std::vector<uintptr_t>&current,
                    const std::vector<uintptr_t>&requested){
 if(!tree.complete||!tree.selectionRequested)return false;
 std::unordered_map<uintptr_t,unsigned> primaries;
 for(auto&n:tree.nodes)if(n.track)++primaries[n.selection.primary];
 size_t matchedCurrent=0,matchedRequested=0;
 for(auto&n:tree.nodes){
  const bool a=std::binary_search(current.begin(),current.end(),n.id);
  const bool b=std::binary_search(requested.begin(),requested.end(),n.id);
  if(!a&&!b)continue;
  if(!explicit_selection_owner::selectionRow(n)||primaries[n.selection.primary]!=1)return false;
  if(a)++matchedCurrent;
  if(b)++matchedRequested;
 }
 return matchedCurrent==current.size()&&matchedRequested==requested.size();
}
static uint64_t plan(const Context&c,const std::vector<uintptr_t>&target){uint64_t h=fingerprint(c);for(auto id:target){h^=id;h*=1099511628211ull;}h^=target.size();h*=1099511628211ull;return h?h:1;}
static void emitRefs(FILE*f,const std::vector<uintptr_t>&ids){fputc('[',f);bool comma=false;for(auto id:ids){if(comma)fputc(',',f);fprintf(f,"\"%llx\"",(unsigned long long)id);comma=true;}fputc(']',f);}
static void emitObserved(FILE*f,const project_track_tree::Frame*tree){
 std::vector<uintptr_t>actual;
 const bool known=tree&&observedSelection(*tree,actual);
 fprintf(f,",\"observed_selection_complete\":%s,\"observed_selected_track_refs\":",known?"true":"false");
 if(known)emitRefs(f,actual);else fputs("null",f);
}
}
namespace track_selection {
struct Owned {uint64_t serial=0;uintptr_t root=0,hwnd=0;BridgeUnknown*project=nullptr;bool attempted=false,verified=false,restoreAttempted=false,atBefore=false;std::unique_ptr<Snapshot>before,after;std::vector<uintptr_t>beforeRefs,expectedRefs;std::vector<bool>expectedFlags;~Owned(){clear();}void clear(){if(project)project->release();project=nullptr;serial=root=hwnd=0;attempted=verified=restoreAttempted=atBefore=false;before.reset();after.reset();beforeRefs.clear();expectedRefs.clear();expectedFlags.clear();}};
static Owned owned;
static bool contains(const std::vector<uintptr_t>&v,uintptr_t id){return std::find(v.begin(),v.end(),id)!=v.end();}
static bool effective(const Snapshot&before,const std::vector<uintptr_t>&requested,std::vector<uintptr_t>&model,std::vector<bool>&flags,const char*&error){model=requested;for(size_t i=0;i<before.associated.size();++i){auto&a=before.associated[i];if(!a.target)continue;bool touched=contains(requested,a.folder);for(auto&n:before.tree.nodes)if(n.id==a.folder&&n.selection.selected)touched=true;if(touched&&!a.writable){error="participating_Folder_forward_target_not_proven_writable_no_setter";return false;}for(size_t j=0;j<i;++j)if(before.associated[j].target==a.target){bool otherTouched=contains(requested,before.associated[j].folder);for(auto&n:before.tree.nodes)if(n.id==before.associated[j].folder&&n.selection.selected)otherTouched=true;if(touched||otherTouched){error="shared_participating_Folder_forward_target_requires_order_profile_no_setter";return false;}}if(contains(requested,a.folder))for(auto&n:before.tree.nodes)if(n.track&&n.selection.primary==a.target&&!contains(model,n.id))model.push_back(n.id);}std::sort(model.begin(),model.end());for(auto&a:before.associated){bool flag=a.selected,wasSelected=false;for(auto&n:before.tree.nodes)if(n.id==a.folder)wasSelected=n.selection.selected;if(a.target&&(wasSelected||contains(model,a.folder)))flag=contains(model,a.folder);for(auto&n:before.tree.nodes)if(n.track&&n.selection.primary==a.target)flag=contains(model,n.id);flags.push_back(flag);}error=nullptr;return true;}
static bool flagsMatch(const std::vector<track_folder_associated::Row>&rows,const std::vector<bool>&flags){if(rows.size()!=flags.size())return false;for(size_t i=0;i<rows.size();++i)if(rows[i].target&&rows[i].selected!=flags[i])return false;return true;}
static void replaceOriginal(Context&c,const std::vector<uintptr_t>&ids){
 // Preserve the caller's order when assembling the single native replacement.
 std::vector<void*>primary;primary.reserve(ids.size());
 std::unordered_map<uintptr_t,uintptr_t>byID;
 for(const auto&n:c.before.tree.nodes)if(n.track)byID.emplace(n.id,n.selection.primary);
 for(auto id:ids){
  auto row=byID.find(id);if(row==byID.end()||!row->second)return;
  primary.push_back((void*)row->second);
 }
 struct Range{void**begin;void**end;};void*empty=nullptr;void**begin=primary.empty()?&empty:primary.data();Range range{begin,begin+primary.size()};using Set=void(*)(void*,const Range*,bool);((Set)(c.b+0x37ea590))((void*)c.combined,&range,true);}
static bool initialize(Context&c,const track_folder::Request&r,const char*&error,bool currentRows=false){c.explicitSelectionOnly=true;c.req=r;c.b=(uintptr_t)GetModuleHandleW(nullptr);c.project=currentProjectOwned();if(!c.project||(uintptr_t)c.project!=r.root){error="expected_active_root_mismatch";return false;}if(!trackFolderBinderProfile(c.b)||!trackSelectionSetterProfile(c.b)||!repeat_receiver::profile(c.b,nativeWindowContextRead)||!repeat_recipient::profile(c.b,nativeWindowContextRead)){error="original_selection_binder_receiver_profile_unverified";return false;}using Lookup=Result(*)(void*,const unsigned char*,void**);if(!liveBroker||slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,(void**)&c.service)!=OK||!c.service){error="formal_command_service_required";return false;}c.receiver=repeat_receiver::inspect(c.b,(uintptr_t)c.service,nativeWindowContextRead);if(!c.receiver.ok){error="formal_receiver_unverified";return false;}if(!(currentRows?beginCurrentRowSelection(c.project,c.b,c.before,c.requiredRows):captureSelection(c.project,c.b,c.before))){error=c.before.error;return false;}if(!c.bind()){error=c.bindStage;return false;}error=nullptr;return true;}
}
static bool trackSelectionPending(){return track_selection::owned.project!=nullptr;}
static BridgeUnknown*trackSelectionOwnerRoot(){return track_selection::owned.project;}
static uint64_t trackSelectionSerial(){return track_selection::owned.serial;}
static uint64_t trackSelectionRevision(){auto&r=track_selection::owned;return uint64_t(r.attempted)|(uint64_t(r.verified)<<1)|(uint64_t(r.restoreAttempted)<<2);}
static void trackSelectionCleanup(const char*why){if(why&&!strcmp(why,"bridge_stop"))track_selection::owned.clear();}
static void trackSelectionProjectChanged(uintptr_t){/* Preserve owned/unknown state until explicit qualified resolution. */}
static void verifySingleAudioImportSelection(FILE*f,track_folder::Context&c,const track_selection::Request&req,
        const std::vector<uintptr_t>&model,const std::vector<bool>&flags,const NativeTransportState&initial){
 using namespace track_selection;
 if(req.target.size()!=1||req.context.selected!=req.target||model!=req.target){controlError(f,"exact_single_audio_import_row_required");return;}
 const project_track_tree::Node*row=nullptr;
 for(const auto&n:c.before.tree.nodes)if(n.id==req.target.front())row=&n;
 if(!row||!row->track||!row->type.verified||strcmp(row->type.type->name,"MAudioTrackEvent")||!row->type.primary){controlError(f,"verified_audio_track_event_required");return;}
 const bool matches=selected(c.before.tree,model)&&flagsMatch(c.before.associated,flags);
 if(!c.active()||collectNativeActivationPending().any()||!c.bind()){controlError(f,"current_Project_binding_changed_zero_setters");return;}
 auto receiver=repeat_receiver::inspect(c.b,(uintptr_t)c.service,nativeWindowContextRead);
 auto after=std::make_unique<track_folder::Snapshot>();
 const char*why=nullptr;NativeTransportState final;
 if(!receiver.ok||receiver.receiver!=c.receiver.receiver||
    !track_folder::beginCurrentRowSelection(c.project,c.b,*after,req.target)||
    !track_folder::sameSelectionBoundary(c.before,*after)||!c.active()||!c.bind()||
    !readNativeTransport(final,&why)||!transportHeld(final,initial)){
  controlError(f,"current_Audio_selection_context_or_transport_changed_zero_setters");return;
 }
 fprintf(f,"\"ok\":true,\"read_only\":true,\"current_audio_selection_ready\":%s,\"track_ref\":\"%llx\",\"track_primary_ref\":\"%llx\",\"active_root\":\"%llx\",\"hwnd\":\"%llx\",\"two_selection_boundaries_stable\":true,\"bulk_selection_calls\":0,\"receipt_id\":\"0\",\"full_music_payload_compared\":false,\"record_enable_or_monitor_observed\":false}",matches?"true":"false",(unsigned long long)row->id,(unsigned long long)row->type.primary,(unsigned long long)req.context.root,(unsigned long long)req.context.hwnd);
}

// Pure direct row selection protects the complete current tree/selection/Folder
// boundary. Music payload is not its write target and is not rescanned here.
static bool preflightPlainCurrentTrackSelection(track_folder::Context&c){
 if(!c.active()||collectNativeActivationPending().any()||!c.bind())return false;
 auto receiver=repeat_receiver::inspect(c.b,(uintptr_t)c.service,nativeWindowContextRead);
 if(!receiver.ok||receiver.receiver!=c.receiver.receiver)return false;
 auto now=std::make_unique<track_folder::Snapshot>();
 if(!track_folder::beginCurrentRowSelection(c.project,c.b,*now,c.requiredRows)||
    !track_folder::sameSelectionBoundary(c.before,*now)||!c.active()||!c.bind())return false;
 c.before=std::move(*now);return true;
}
static bool plainCurrentTrackTreePreserved(const track_folder::Snapshot&a,const track_folder::Snapshot&b){
 auto before=a.tree,after=b.tree;
 for(auto&n:before.nodes)n.selection.selected=false;
 for(auto&n:after.nodes)n.selection.selected=false;
 return project_track_tree::same(before,after);
}

enum class TrackSelectionMode { Preview, ApplyPreview, ResolveAndApply, InspectCurrentAudio };
static void inspectOrSetProjectTrackSelection(FILE*f,unsigned long long requestId,const char*arg,TrackSelectionMode mode){
 const bool apply=mode!=TrackSelectionMode::Preview;
 const bool suppliedPlan=mode==TrackSelectionMode::ApplyPreview;
 const bool inspectAudio=mode==TrackSelectionMode::InspectCurrentAudio;
 const bool direct=mode==TrackSelectionMode::ResolveAndApply||inspectAudio;
 using namespace track_selection;track_selection::Request req;if(!parse(arg,req,suppliedPlan)){controlError(f,"canonical_PID_root_Project_HWND_current_target_and_plan_required");return;}if(inspectAudio&&(req.target.size()!=1||req.context.selected!=req.target)){controlError(f,"one_identical_current_and_target_row_required");return;}if(req.context.pid!=GetCurrentProcessId()){controlError(f,"expected_pid_mismatch_zero_track_setters");return;}if(collectNativeOrdinaryEditPending().any()){controlError(f,"pending_tool_receipts_require_resolution_zero_track_setters");return;}track_folder::Context c;const char*why=nullptr;auto fail=[&](const char*e){fputs("\"ok\":false,\"bulk_selection_calls\":0,\"error\":",f);jsonString(f,e);fputs(",\"requested_track_refs\":",f);emitRefs(f,req.target);emitObserved(f,nullptr);emitBindingDiagnostic(f,c);fputs(",\"automatic_retry\":false}",f);};c.requiredRows=req.target;if(!initialize(c,req.context,why,direct)){fail(why);return;}if(!selected(c.before.tree,req.context.selected)){fail("expected_complete_current_track_selection_changed");return;}if(!targets(c.before.tree,req.context.selected,req.target)){fail("current_or_target_track_class_or_identity_unavailable");return;}std::vector<uintptr_t>effectiveRefs;std::vector<bool>expectedFlags;if(!effective(c.before,req.target,effectiveRefs,expectedFlags,why)){fail(why);return;}NativeTransportState transport;if(!readNativeTransport(transport,&why)){fail("transport_unreadable");return;}if(inspectAudio){verifySingleAudioImportSelection(f,c,req,effectiveRefs,expectedFlags,transport);return;}if(!apply&&!c.preflight(false)){fail("fresh_Project_selection_association_music_history_or_route_changed");return;}uint64_t token=plan(c,req.target);if(suppliedPlan&&token!=req.context.token){fail("expected_selection_plan_conflict_repreview_required");return;}if(!apply){fprintf(f,"\"ok\":true,\"read_only\":true,\"bulk_selection_calls\":0,\"plan_token\":\"%016llx\",\"current_selected_track_refs\":",(unsigned long long)token);emitRefs(f,req.context.selected);emitObserved(f,&c.before.tree);fputs(",\"requested_track_refs\":",f);emitRefs(f,req.target);fputs(",\"effective_model_target_refs\":",f);emitRefs(f,effectiveRefs);fputs(",\"native_Folder_forward_targets\":",f);track_folder_associated::emit(f,c.before.associated);fputs(",\"tree\":",f);project_track_tree::emit(f,c.before.tree);emitBindingAvailability(f,c);fputs(",\"property_query_cache_maintenance_allowed\":true,\"stored_property_presence_not_inferred_from_null\":true}",f);return;}
 bool noop=selected(c.before.tree,effectiveRefs)&&flagsMatch(c.before.associated,expectedFlags);bool retainScope=false;for(auto&a:c.before.associated)if(a.target&&(contains(req.context.selected,a.folder)||contains(req.target,a.folder)))retainScope=true;const bool plainDirect=direct&&!c.before.complete;NativeTransportState last;if(!(plainDirect?preflightPlainCurrentTrackSelection(c):c.preflight(false,direct))||!readNativeTransport(last,&why)||!transportHeld(last,transport)){fail("fresh_pre_set_context_or_transport_changed");return;}if(direct){
  fprintf(f,"\"selection_full_prewrite_frames\":%u,",plainDirect?0u:2u);
  fprintf(f,"\"selection_plan_resolved_in_callback\":\"%016llx\",",(unsigned long long)token);
 }
 const Snapshot*before=&c.before;if(!noop&&retainScope){owned.clear();owned.serial=requestId;owned.root=c.req.root;owned.hwnd=c.req.hwnd;owned.project=c.project;c.project->addRef();owned.attempted=true;owned.beforeRefs=req.context.selected;owned.expectedRefs=effectiveRefs;owned.expectedFlags=expectedFlags;owned.before=std::make_unique<Snapshot>(std::move(c.before));before=owned.before.get();}
 if(!noop){if(retainScope){c.before.tree=before->tree;replaceOriginal(c,req.target);}else replaceOriginal(c,req.target);}auto after=std::make_unique<Snapshot>();bool captured=c.active()&&(plainDirect?beginCurrentRowSelection(c.project,c.b,*after,effectiveRefs):captureSelection(c.project,c.b,*after));bool identitySame=captured&&track_folder_associated::same(before->associated,after->associated,false);bool membership=captured&&selected(after->tree,effectiveRefs);bool associated=identitySame&&flagsMatch(after->associated,expectedFlags);bool unchanged=captured&&(plainDirect?plainCurrentTrackTreePreserved(*before,*after):restoredKnown(*before,*after))&&before->history==after->history&&before->undo==after->undo&&before->redo==after->redo;bool verified=membership&&associated&&unchanged;if(owned.project){owned.after=std::move(after);owned.verified=verified;}const Snapshot*observed=owned.project?owned.after.get():after.get();fprintf(f,"\"ok\":%s,\"bulk_selection_calls\":%u,\"noop\":%s,\"formal_model_selection_effect_verified\":%s,\"native_Folder_forward_selection_effect_verified\":%s,\"known_tree_music_native_CCshape_mutes_history_preserved\":%s,\"full_music_payload_compared\":%s,\"selection_tree_and_history_preserved\":%s,\"selection_proof_scope\":\"%s\",\"before_selected_track_refs\":",verified?"true":"false",noop?0:1,noop?"true":"false",membership?"true":"false",associated?"true":"false",!plainDirect&&unchanged?"true":"false",!plainDirect&&captured?"true":"false",unchanged?"true":"false",plainDirect?"current_track_and_Folder_boundary":"complete_known_music_and_selection");emitRefs(f,req.context.selected);fputs(",\"requested_track_refs\":",f);emitRefs(f,req.target);fputs(",\"effective_model_target_refs\":",f);emitRefs(f,effectiveRefs);emitObserved(f,captured?&observed->tree:nullptr);fputs(",\"before_Folder_forward_targets\":",f);track_folder_associated::emit(f,before->associated);fputs(",\"after_Folder_forward_targets\":",f);if(captured)track_folder_associated::emit(f,observed->associated);else fputs("null",f);fputs(",\"after_tree\":",f);if(captured)project_track_tree::emit(f,observed->tree);else fputs("null",f);fprintf(f,",\"selection_receipt_preserved\":%s,\"restore_available\":%s,\"receipt_id\":\"%llx\",\"native_music_Undo_called\":false,\"automatic_retry\":false,\"current_main_track_scroll_Mixer_follow_autoarm_event_selection_observed\":false,\"settled_UI_observer_effects_verified\":false,\"error\":",owned.project?"true":"false",owned.project&&verified?"true":"false",(unsigned long long)owned.serial);jsonString(f,verified?nullptr:!captured?"post_selection_frame_unavailable_inspect_no_replay":!identitySame?"Folder_forward_target_identity_changed_inspect_no_replay":!membership?"effective_model_selection_differs_inspect_no_replay":!associated?"Folder_forward_selection_differs_inspect_no_replay":plainDirect?"track_selection_boundary_or_history_changed_inspect_no_replay":"known_tree_music_or_history_changed_inspect_no_replay");fputc('}',f);}
static void inspectTrackSelectionReceipt(FILE*f){using namespace track_selection;auto&r=owned;bool fresh=false,effect=false,original=false;const char*why=nullptr;std::unique_ptr<Snapshot>observed;if(r.project&&r.before){track_folder::Request q;q.pid=GetCurrentProcessId();q.root=r.root;q.hwnd=r.hwnd;track_folder::Context c;c.requiredRows=r.beforeRefs;if(initialize(c,q,why)&&c.project==r.project){observed=std::make_unique<Snapshot>();fresh=c.active()&&captureSelection(c.project,c.b,*observed)&&same(c.before,*observed)&&c.bind();if(fresh){bool protectedState=restoredKnown(*r.before,*observed)&&r.before->history==observed->history&&r.before->undo==observed->undo&&r.before->redo==observed->redo&&track_folder_associated::same(r.before->associated,observed->associated,false);effect=protectedState&&selected(observed->tree,r.expectedRefs)&&flagsMatch(observed->associated,r.expectedFlags);original=same(*r.before,*observed);r.verified=effect||original;if(effect||original){r.after=std::move(observed);r.atBefore=original;}}}}fprintf(f,"\"ok\":true,\"read_only\":true,\"current_live_state_observed\":%s,\"two_full_native_frames_stable\":%s,\"fresh_expected_effect_verified\":%s,\"fresh_original_state_verified\":%s,\"attempted\":%s,\"verified\":%s,\"restore_attempted\":%s,\"restore_available\":%s,\"retain_available\":%s,\"expected_pid\":%u,\"owner_root\":\"%llx\",\"receipt_id\":\"%llx\",\"selection_setters_called\":false,\"automatic_retry\":false,\"error\":",fresh?"true":"false",fresh?"true":"false",effect?"true":"false",original?"true":"false",r.attempted?"true":"false",r.verified?"true":"false",r.restoreAttempted?"true":"false",fresh&&(effect||original)&&(!r.restoreAttempted||original)?"true":"false",fresh&&(effect||original)?"true":"false",GetCurrentProcessId(),(unsigned long long)r.root,(unsigned long long)r.serial);jsonString(f,!r.project?nullptr:!fresh?why?why:"current_selection_full_frame_unavailable_no_requalification":effect||original?nullptr:"current_state_differs_from_both_owned_expected_and_original_no_requalification");emitObserved(f,fresh?(observed?&observed->tree:(r.after?&r.after->tree:nullptr)):nullptr);fputc('}',f);}

static void restoreOrRetainTrackSelection(FILE*f,const char*arg,bool restore){using namespace track_selection;unsigned pid=0;unsigned long long root=0,serial=0;int n=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:receipt_id=%llx%n",&pid,&root,&serial,&n)!=3||arg[n]||pid!=GetCurrentProcessId()||!root||!serial){controlError(f,"explicit_PID_root_selection_receipt_required");return;}auto&r=owned;if(!r.project||r.root!=root||r.serial!=serial||!r.before||!r.after||!r.verified){controlError(f,"selection_receipt_not_current_verified_result_no_replay");return;}auto pending=collectNativeOrdinaryEditPending();if(pending.overflow||pending.count!=1||strcmp(pending.names[0],"project_track_selection_owned_or_unknown")||pending.receiptIds[0]!=serial){controlError(f,"other_pending_receipts_require_resolution_no_selection_control");return;}track_folder::Request request;request.pid=pid;request.root=root;request.hwnd=r.hwnd;track_folder::Context c;const char*why=nullptr;c.requiredRows=r.beforeRefs;if(!initialize(c,request,why)){controlError(f,why);return;}if(c.project!=r.project||!same(*r.after,c.before)){controlError(f,"selection_Folder_association_tree_music_or_history_changed_no_restore_or_release");return;}NativeTransportState t;if(!readNativeTransport(t,&why)){controlError(f,"transport_unreadable_no_restore");return;}if(restore&&r.atBefore){r.clear();fputs("\"ok\":true,\"already_original_exact\":true,\"restore_attempted\":false,\"bulk_selection_calls\":0,\"original_notified_association_compensation_calls\":0,\"complete_model_and_Folder_forward_selection_restored\":true,\"known_tree_music_history_restored\":true,\"receipt_preserved\":false,\"history_command_called\":false}",f);return;}if(!restore){r.clear();fputs("\"ok\":true,\"receipt_released\":true,\"selection_setters_called\":false,\"history_command_called\":false}",f);return;}
 if(r.restoreAttempted){controlError(f,"native_selection_restore_already_attempted_no_replay");return;}
 // One complete native replacement, then original typed notified setters restore
 // the exact captured hidden forward-target flags. Never use raw bit writes.
 auto fresh=std::make_unique<Snapshot>();if(!c.active()||!c.bind()||!captureSelection(c.project,c.b,*fresh)||!same(c.before,*fresh)){controlError(f,"fresh_pre_restore_full_selection_frame_changed_zero_setters");return;}NativeTransportState last;if(!readNativeTransport(last,&why)||!transportHeld(last,t)){controlError(f,"transport_changed_before_selection_restore_zero_setters");return;}r.restoreAttempted=true;replaceOriginal(c,r.beforeRefs);unsigned compensated=0;bool settersValid=true;for(auto&a:r.before->associated)if(a.target){auto mid=std::make_unique<Snapshot>();if(!c.active()||!captureSelection(c.project,c.b,*mid)||!restoredKnown(*r.before,*mid)||mid->history!=r.before->history||mid->undo!=r.before->undo||mid->redo!=r.before->redo||!track_folder_associated::same(r.before->associated,mid->associated,false)||!c.bind()){settersValid=false;break;}const track_folder_associated::Row*observed=nullptr;for(auto&x:mid->associated)if(x.folder==a.folder&&x.target==a.target)observed=&x;if(!observed){settersValid=false;break;}bool current=observed->selected;if(current!=a.selected){if(!a.writable){settersValid=false;break;}uintptr_t vt=0,setter=0;if(!nativeWindowContextRead(a.target,&vt,8)||!nativeWindowContextRead(vt+0x138,&setter,8)||setter!=c.b+0x31e9fd0){settersValid=false;break;}using Set=void(*)(void*,bool);((Set)setter)((void*)a.target,a.selected);++compensated;}}
 auto after=std::make_unique<Snapshot>();bool captured=c.active()&&captureSelection(c.project,c.b,*after);bool restored=settersValid&&captured&&same(*r.before,*after);r.verified=restored;fprintf(f,"\"ok\":%s,\"restore_attempted\":true,\"bulk_selection_calls\":1,\"original_notified_association_compensation_calls\":%u,\"raw_flag_writes\":0,\"history_command_called\":false,\"complete_model_and_Folder_forward_selection_restored\":%s,\"known_tree_music_history_restored\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"full_UI_observer_restoration_verified\":false,\"after_Folder_forward_targets\":",restored?"true":"false",compensated,restored?"true":"false",restored?"true":"false",restored?"false":"true");if(captured)track_folder_associated::emit(f,after->associated);else fputs("null",f);fputs(",\"error\":",f);jsonString(f,restored?nullptr:"native_selection_restore_unknown_or_different_inspect_no_replay");emitObserved(f,captured?&after->tree:nullptr);fputc('}',f);if(restored)r.clear();}
