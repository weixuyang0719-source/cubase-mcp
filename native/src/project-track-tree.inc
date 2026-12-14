#include "bridge-edit-ambient.hpp"
#include <set>
#include <climits>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
#include "project-track-type-map.hpp"
// Reuse validated genericEvent/trackCompatible QI and iterator ABI. Never read
// generic time getters or descend into non-track contents (Notes/CC/Audio).
namespace project_track_tree {
struct RowSelection {uintptr_t primary=0,vt=0,getter=0;bool known=false,selected=false;const char*error="not_requested";};
static RowSelection readSelection(BridgeUnknown*generic){RowSelection o;auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto primary=normalLeftPrimary(generic,h);if(!primary){o.error="formal_primary_QI_unavailable";return o;}o.primary=(uintptr_t)primary;void*vt=nullptr;void*fn=nullptr;static constexpr const auto& pin = ::compat_pins::tokens.k204;unsigned char bytes[sizeof(pin)]{};
 if(!nativePointerAt(primary,0,&vt)||!vt||!nativeWindowContextRead((uintptr_t)vt+0x140,&fn,sizeof(fn))){o.error="formal_primary_GetSelected_slot_unreadable";}else{o.vt=(uintptr_t)vt;o.getter=(uintptr_t)fn;if(fn!=(void*)(h+0x31a5bb0)||!nativeWindowContextRead((uintptr_t)fn,bytes,sizeof(bytes))|| compat_pins::compare(bytes,pin,sizeof(pin)))o.error="GetSelected_implementation_not_source_pinned";else{using Getter=bool(*)(void*);o.selected=((Getter)fn)(primary);void*after=nullptr;if(!nativePointerAt(primary,0,&after)||after!=vt)o.error="primary_vtable_changed_during_GetSelected";else{o.known=true;o.error=nullptr;}}}primary->release();return o;}
static bool sameSelection(const RowSelection&a,const RowSelection&b){return a.primary==b.primary&&a.vt==b.vt&&a.getter==b.getter&&a.known==b.known&&a.selected==b.selected&&((!a.error&&!b.error)||(a.error&&b.error&&!strcmp(a.error,b.error)));}
struct Node {RowSelection selection;project_track_type::Identity type;uintptr_t id=0,parent=0;std::vector<unsigned>path;std::wstring name;bool nameKnown=false,track=false,iteratorKnown=false;uintptr_t vt=0;};
// Deploy 17: a Ruler track is track-compatible but exposes no child iterator (measured live on 15.0.6.139,
// generic class rva 62cdcf8: every Project holding a Ruler track failed formal_track_iterator_unavailable).
// It holds no events, so exactly this class is read as a leaf; any other iterator-less track still refuses.
static constexpr uintptr_t rulerTrackGenericVT=0x62cdcf8;
static bool iteratorlessLeaf(const Node&n){return n.track&&n.vt&&n.vt==(uintptr_t)GetModuleHandleW(nullptr)+rulerTrackGenericVT;}
struct Frame {bool selectionRequested=false;std::vector<Node>nodes;std::unordered_set<uintptr_t>seen;/*build 44: O(1) repeat check*/unsigned nonGeneric=0,visited=0;bool complete=true;const char*error=nullptr;};
static bool same(const Frame&a,const Frame&b){
 if(a.selectionRequested!=b.selectionRequested||!a.complete||!b.complete||a.nonGeneric!=b.nonGeneric||a.visited!=b.visited||a.nodes.size()!=b.nodes.size())return false;
 for(size_t i=0;i<a.nodes.size();++i){auto&x=a.nodes[i];auto&y=b.nodes[i];if(!sameSelection(x.selection,y.selection)||x.id!=y.id||x.parent!=y.parent||x.path!=y.path||x.name!=y.name||x.nameKnown!=y.nameKnown||x.track!=y.track||x.iteratorKnown!=y.iteratorKnown||x.vt!=y.vt||!project_track_type::same(x.type,y.type))return false;}return true;
}
static Node observeNode(BridgeUnknown* event,uintptr_t parent,const std::vector<unsigned>& path,bool root,bool selectionRequested,bool trackConfirmed=false){
 Node node;node.id=(uintptr_t)event;node.parent=parent;node.path=path;wchar_t name[256]{};node.nameKnown=copiedEventName(event,name);if(node.nameKnown)node.name=name;
 BridgeUnknown*track=nullptr;node.track=trackConfirmed||(!root&&event->query(trackCompatibleID,(void**)&track)==OK&&track);if(track)track->release();
 void*vt=nullptr;if(nativePointerAt(event,0,&vt))node.vt=(uintptr_t)vt;
 node.type=project_track_type::inspect((uintptr_t)GetModuleHandleW(nullptr),node.id,node.vt,nativeWindowContextRead);
 if(selectionRequested&&node.track){node.selection=readSelection(event);if(node.type.verified&&node.selection.primary&&node.selection.primary!=node.type.primary){node.selection.known=false;node.selection.error="formal_primary_QI_and_source_class_primary_differ";}}
 return node;
}
static void walk(BridgeUnknown*event,uintptr_t parent,std::vector<unsigned>path,Frame&f,unsigned depth,bool root=false,const ConcreteMidiPartVisitor*visitor=nullptr,BridgeUnknown*ownContext=nullptr,BridgeUnknown*parentContext=nullptr){
 using Iter=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
 // build 44 (R25): no project-size cap; named memory/stack-safety ceilings only (bridge-collection-ceiling.hpp).
 if(!f.complete)return;
 if(depth>bridge_ceiling::kNestingDepth){f.complete=false;f.error="track_nesting_exceeds_stack_safety_ceiling_" BRIDGE_CEILING_DEPTH_TEXT "_levels";return;}
 if(f.nodes.size()>=bridge_ceiling::kProjectNodes){f.complete=false;f.error="track_tree_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_NODES_TEXT "_nodes";return;}
 if(!root&&!f.seen.insert((uintptr_t)event).second){f.complete=false;f.error="repeated_generic_event_identity_no_inferred_tree";return;}
 Node node=observeNode(event,parent,path,root,f.selectionRequested);
 size_t index=f.nodes.size();f.nodes.push_back(node);
 if(visitor&&midiPartConcreteRole(event,(const unsigned char*)GetModuleHandleW(nullptr))){
  if(!node.type.verified||!node.type.type||strcmp(node.type.type->kind,"midi_part")||!ownContext||!parentContext||!(*visitor)(event,parentContext,ownContext,node.path)){
   f.complete=false;f.error="complete_resolved_MIDI_Part_peer_frame_unavailable";return;
  }
 }
 // Direct non-track children remain explicit unclassified references. Their
 // payload and nested containers are deliberately not traversed or classified.
 if(!root&&!node.track)return;
 auto it=slot<Iter>(event,28)(event);f.nodes[index].iteratorKnown=it!=nullptr;
 if(!it){if(iteratorlessLeaf(f.nodes[index]))return;f.complete=false;f.error="formal_track_iterator_unavailable";return;}
 MidiDynamicRef iteratorLease(it);
 unsigned childIndex=0;while(!slot<End>(it,4)(it)){
  if(childIndex>=bridge_ceiling::kChildrenPerNode||f.visited>=bridge_ceiling::kProjectNodes){f.complete=false;f.error="track_children_exceed_memory_safety_ceiling_" BRIDGE_CEILING_CHILDREN_TEXT;break;}
  auto child=slot<Next>(it,3)(it);++f.visited;auto next=path;next.push_back(childIndex++);BridgeUnknown*generic=nullptr;
  if(!child||child->query(genericEventID,(void**)&generic)!=OK||!generic){if(generic)generic->release();++f.nonGeneric;f.complete=false;f.error="unclassified_non_generic_child";break;}
  // The iterator retains the current child; both queried interfaces are
  // leased until its payload and geometry have been read, including exceptions.
  MidiDynamicRef genericLease(generic);
  using Context=BridgeUnknown*(*)(void*,void*);
  auto context=visitor&&ownContext?slot<Context>(ownContext,3)(ownContext,child):nullptr;
  MidiDynamicRef contextLease(context);
  walk(generic,(uintptr_t)event,next,f,depth+1,false,visitor,context,ownContext);if(!f.complete)break;
 }
}
static Frame captureFreshTree(BridgeUnknown*project,bool selection,const ConcreteMidiPartVisitor*visitor){
 Frame f;f.selectionRequested=selection;BridgeUnknown*generic=nullptr;
 if(project->query(genericEventID,(void**)&generic)!=OK||!generic){if(generic)generic->release();f.complete=false;f.error="project_generic_event_unavailable";return f;}
 MidiDynamicRef genericLease(generic);using Context=BridgeUnknown*(*)(void*,void*);
 auto context=visitor?slot<Context>(project,16)(project,nullptr):nullptr;MidiDynamicRef contextLease(context);
 if(visitor&&!context){f.complete=false;f.error="project_context_unavailable_for_MIDI_peer_capture";return f;}
 walk(generic,0,{},f,0,true,visitor,context,nullptr);return f;
}
// D94. Plug-in, preset, instrument, routing and editing paths all use the
// recursive reader. Keep every observation independent: read each object anew,
// share only page-region metadata for this single non-pumping walk. Never put
// a caller's arbitrary MIDI visitor, getState/setState or writes in this scope.
// Existing guarded readers own their scope; a suspended outer scope stays off.
static Frame capture(BridgeUnknown*project,bool selection=false,const ConcreteMidiPartVisitor*visitor=nullptr){
 if(visitor||nativeRegionCache.depth!=0)return captureFreshTree(project,selection,visitor);
 Frame frame;
 auto read=[&]{
  NativeRegionCacheScope regions;
  frame=captureFreshTree(project,selection,nullptr);
 };
 if(!nativeGuardedWindow(read,"project_tree_observation")){
  frame.complete=false;
  frame.selectionRequested=selection;
  frame.error="track_tree_read_window_fault";
 }
 return frame;
}
static void emit(FILE*f,const Frame&frame){auto base=(uintptr_t)GetModuleHandleW(nullptr);fputs("[",f);for(size_t i=0;i<frame.nodes.size();++i){auto&n=frame.nodes[i];if(i)fputc(',',f);fprintf(f,"{\"event_ref\":\"%llx\",\"parent_event_ref\":\"%llx\",\"event_path\":[",(unsigned long long)n.id,(unsigned long long)n.parent);for(size_t j=0;j<n.path.size();++j)fprintf(f,"%s%u",j?",":"",n.path[j]);fputs("],\"name\":",f);emitRenameWideJson(f,n.nameKnown?n.name.c_str():nullptr);fprintf(f,",\"name_complete\":%s,\"formal_track_compatible\":%s,\"iterator_observed\":%s,\"native_class_rva\":",n.nameKnown?"true":"false",n.track?"true":"false",n.iteratorKnown?"true":"false");if(n.vt>=base&&n.vt-base<0x8000000)fprintf(f,"\"%llx\"",(unsigned long long)(n.vt-base));else fputs("null",f);fputs(",\"subtype\":null,\"native_concrete_class_verified\":",f);fputs(n.type.verified?"true":"false",f);fputs(",\"native_concrete_class\":",f);jsonString(f,n.type.verified?n.type.type->name:nullptr);fputs(",\"native_class_family\":",f);jsonString(f,n.type.verified?n.type.type->kind:nullptr);fputs(",\"native_primary_ref\":",f);if(n.type.verified)fprintf(f,"\"%llx\"",(unsigned long long)n.type.primary);else fputs("null",f);fputs(",\"type_evidence_error\":",f);jsonString(f,n.type.error);fputs(",\"typed_content_identity\":",f);if(n.type.verified&&!n.track&&(!strcmp(n.type.type->kind,"midi_part")||!strcmp(n.type.type->kind,"audio_event")||!strcmp(n.type.type->kind,"audio_part"))){fputs("{\"kind\":",f);jsonString(f,n.type.type->kind);fprintf(f,",\"generic_event_id\":\"%llx\",\"parent_event_ref\":\"%llx\",\"identity_only_not_payload_or_edit_eligibility\":true}",(unsigned long long)n.id,(unsigned long long)n.parent);}else fputs("null",f);fputs(",\"nontrack_payload_read\":false}",f);}fputs("]",f);}
// Scope by complete formal Track identities without a recursion-depth limit.
// Non-track rows stay visible but their content iterators are never invoked.

// D94. Bind the selected *identity* once, not the contents of unrelated tracks.
// Hints contain values only. Every use obtains the current project root,
// ancestors and target again via the formal iterator, with each parent held
// until its child has been checked. Never dereference a stored identity.
// Any movement, deletion, rename or changed ownership on this route fails.
// The caller separately checks project, history, transport and device state.
struct TrackRoute {
 std::vector<Node> chain;
 mutable bool faulted=false;
 bool selection=false;
 bool bind(const Frame& first,uintptr_t track){
  chain.clear();selection=first.selectionRequested;
  if(first.error&&!strcmp(first.error,"track_tree_read_window_fault"))faulted=true;
  if(faulted||!first.complete||!track||first.nodes.size()<2)return false;
  const Node* target=nullptr;
  for(const auto& node:first.nodes)if(node.id==track){
   if(target||!node.track||node.path.empty()||node.path.size()>bridge_ceiling::kNestingDepth)return false;
   target=&node;
  }
  if(!target)return false;
  std::vector<Node> route;
  uintptr_t next=target->id;
  for(auto it=first.nodes.rbegin();it!=first.nodes.rend()&&next;++it){
   if(it->id!=next)continue;
   if(!route.empty()&&(it->path.size()+1!=route.back().path.size()||
       !std::equal(it->path.begin(),it->path.end(),route.back().path.begin())))return false;
   if(!it->iteratorKnown||(!it->path.empty()&&!it->track))return false;
   route.push_back(*it);next=it->parent;
  }
  if(next||route.size()!=target->path.size()+1||route.back().id!=first.nodes.front().id)return false;
  std::reverse(route.begin(),route.end());chain=std::move(route);
  return true;
 }
 bool verify(BridgeUnknown* event,size_t depth)const{
  using Iter=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
  const Node& expected=chain[depth];
  if(!event||uintptr_t(event)!=expected.id)return false;
  Node live=observeNode(event,depth?chain[depth-1].id:0,expected.path,!depth,selection);
  if(live.parent!=expected.parent||live.vt!=expected.vt||live.track!=expected.track||
     live.nameKnown!=expected.nameKnown||live.name!=expected.name||
     !sameSelection(live.selection,expected.selection)||!project_track_type::same(live.type,expected.type))return false;
  auto it=slot<Iter>(event,28)(event);MidiDynamicRef iteratorLease(it);
  if(!it)return false;
  if(depth+1==chain.size())return true;
  const auto index=chain[depth+1].path[depth];
  for(unsigned i=0;;++i){
   if(slot<End>(it,4)(it))return false;
   auto child=slot<Next>(it,3)(it);if(!child)return false;
   if(i!=index)continue;
   BridgeUnknown* generic=nullptr;
   auto result=child->query(genericEventID,(void**)&generic);MidiDynamicRef lease(generic);
   return result==OK&&generic&&verify(generic,depth+1);
  }
 }
 bool instrument(uintptr_t track,uintptr_t& primary)const{
  if(faulted||chain.empty())return false;
  const auto& n=chain.back();
  if(n.id!=track||!n.track||!n.type.verified||!n.type.type||!n.type.primary||
     strcmp(n.type.type->kind,"native_instrument_track_event"))return false;
  primary=n.type.primary;
  return true;
 }
 bool current(BridgeUnknown* project,bool* windowFault=nullptr)const{
  if(windowFault)*windowFault=faulted;
  if(faulted||!project||chain.size()<2)return false;
  bool matched=false;
  auto observe=[&]{
   NativeRegionCacheScope regions;
   BridgeUnknown* root=nullptr;
   auto result=project->query(genericEventID,(void**)&root);MidiDynamicRef lease(root);
   matched=result==OK&&root&&verify(root,0);
  };
  if(!nativeGuardedWindow(observe,"instrument_owner_route")){
   faulted=true;if(windowFault)*windowFault=true;
  }
  return !faulted&&matched;
 }
};


static Frame captureTrackRows(BridgeUnknown* project, bool selection, bool ownersOnly=false) try {
 using Iter=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
 auto release=[](BridgeUnknown* p){p->release();};
 using Lease=std::unique_ptr<BridgeUnknown,decltype(release)>;
 struct Cursor {Lease iterator;size_t row;unsigned next=0;};
 Frame f;f.selectionRequested=selection;
 auto fail=[&](const char* error){f.complete=false;f.error=error;return std::move(f);};
 BridgeUnknown* raw=nullptr;
 const auto result=project->query(genericEventID,(void**)&raw);
 Lease root(raw,release);
 if(result!=OK||!root)return fail("project_generic_event_unavailable");
 f.nodes.push_back(observeNode(root.get(),0,{},true,selection));
 std::unordered_set<uintptr_t> seen{(uintptr_t)root.get()};
 std::vector<Cursor> stack;
 auto descend=[&](BridgeUnknown* event,size_t row){
  Lease iterator(slot<Iter>(event,28)(event),release);
  f.nodes[row].iteratorKnown=bool(iterator);
  if(!iterator)return false;
  stack.push_back({std::move(iterator),row});
  return true;
 };
 if(!descend(root.get(),0))return fail("formal_track_iterator_unavailable");
 while(!stack.empty()){
  auto& cursor=stack.back();
  auto iterator=cursor.iterator.get();
  if(slot<End>(iterator,4)(iterator)){stack.pop_back();continue;}
  if(cursor.next==UINT_MAX||f.visited==UINT_MAX)return fail("track_tree_index_unrepresentable");
  auto child=slot<Next>(iterator,3)(iterator);
  raw=nullptr;
  const auto qualified=child?child->query(genericEventID,(void**)&raw):NO_INTERFACE;
  Lease generic(raw,release);
  if(qualified!=OK||!generic){++f.nonGeneric;return fail("unclassified_non_generic_child");}
  if(!seen.insert((uintptr_t)generic.get()).second)return fail("repeated_generic_event_identity_no_inferred_tree");
  const unsigned ordinal=cursor.next++;
  ++f.visited;
  if(ownersOnly){
   // Retain the real sibling index: a track can be preceded by plain events.
   BridgeUnknown* track=nullptr;
   const bool qualifies=generic->query(trackCompatibleID,(void**)&track)==OK&&track;
   if(track)track->release();
   if(!qualifies)continue;
  }
  auto path=f.nodes[cursor.row].path;
  path.push_back(ordinal);
  f.nodes.push_back(observeNode(generic.get(),f.nodes[cursor.row].id,path,false,selection,ownersOnly));
  if(f.nodes.back().track&&!descend(generic.get(),f.nodes.size()-1)&&!iteratorlessLeaf(f.nodes.back()))return fail("formal_track_iterator_unavailable");
 }
 return f;
}catch(const std::bad_alloc&){Frame f;f.complete=false;f.error="track_tree_allocation_failed";return f;}
 catch(const std::length_error&){Frame f;f.complete=false;f.error="track_tree_size_unrepresentable";return f;}

// D92. Share only VirtualQuery region metadata during ONE synchronous observation.
// The iterator, paths, roles, names and selection are freshly read. A callback fault
// fails this observation; the normal fault handler resets the cache. Never wrap a
// mutation, history transition or arbitrary MIDI visitor in this window.
static Frame captureTracksIteratively(BridgeUnknown* project, bool selection = false) {
 Frame result;
 auto scan=[&]{NativeRegionCacheScope regions;result=captureTrackRows(project,selection);};
 if(!nativeGuardedWindow(scan,"project_track_rows")){
  result.complete=false;result.error="track_tree_read_window_fault";
 }
 return result;
}
// Private owner directory only. No event field or selection is served by
// this projection; full callers retain their complete fresh captures.
static Frame captureOwners(BridgeUnknown* project){
 Frame result;
 auto scan=[&]{NativeRegionCacheScope regions;result=captureTrackRows(project,true,true);};
 if(!nativeGuardedWindow(scan,"instrument_owners")){
  result.complete=false;result.error="track_tree_read_window_fault";
 }
 return result;
}
static Frame channelSettingsTree(BridgeUnknown* project) {
 Frame result;
 auto scan=[&]{NativeRegionCacheScope regions;result=capture(project);};
 if(!nativeGuardedWindow(scan,"track_channel_settings_rows")){
  result.complete=false;result.error="channel_tree_read_window_fault";
 }
 return result;
}
static void operation(FILE*f,const char*arg){unsigned pid=0;unsigned long long root=0;int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx%n",&pid,&root,&n)!=2||!n||arg[n]||!pid||!root||pid!=GetCurrentProcessId()){controlError(f,"explicit_current_PID_root_required");return;}
 auto project=currentProjectOwned();if(!project||(uintptr_t)project!=(uintptr_t)root){if(project)project->release();controlError(f,"expected_active_root_mismatch_no_tree_read");return;}
 const char*error=nullptr;void*h=checkedProjectHistory(project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto undo=h?bridge_edit::top<Entry>(h):nullptr;auto redo=h?bridge_edit::redo<Entry>(h):nullptr;bool busy=h?bridge_edit::historyBusy(slot<Flag>(h,14)(h)):true;
 auto first=captureTracksIteratively(project);auto second=captureTracksIteratively(project);auto active=currentProjectOwned();bool rootSame=active&&active==project;if(active)active->release();bool historySame=h&&checkedProjectHistory(project,&error)==h&&bridge_edit::top<Entry>(h)==undo&&bridge_edit::redo<Entry>(h)==redo&&bridge_edit::historyBusy(slot<Flag>(h,14)(h))==busy;bool stable=same(first,second);bool ok=rootSame&&historySame&&stable;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"active_root_unchanged\":%s,\"history_unchanged\":%s,\"two_track_snapshots_stable\":%s,\"formal_track_children_traversal_complete\":%s,\"all_Track_View_objects_classified\":false,\"persistent_identity\":false,\"UI_visibility_or_selection_observed\":false,\"known_part_payload_census_required\":false,\"node_count\":%u,\"nodes\":",ok?"true":"false",pid,root,rootSame?"true":"false",historySame?"true":"false",stable?"true":"false",first.complete?"true":"false",(unsigned)first.nodes.size());emit(f,first);fputs(",\"error\":",f);const char*why=!rootSame?"active_project_changed":!historySame?"native_history_changed":first.error?first.error:second.error?second.error:!stable?"track_hierarchy_changed":nullptr;if(why)jsonString(f,why);else fputs("null",f);fputs(",\"scope\":\"project_root_formal_tracks_and_direct_unclassified_children_no_nontrack_descent\",\"native_edit_calls\":0,\"time_getter_calls\":0,\"selection_changed\":false}",f);project->release();
}
}

// Complete concrete Part directory for shared writer peer protection. This is
// the same formal tree scope as project_part_repeat; no payload/display cap.
template<class IsPart>static bool concreteMidiPartDirectoryFromTree(const project_track_tree::Frame&tree,IsPart isPart,std::vector<uintptr_t>&out)try{
 out.clear();if(!tree.complete)return false;
 for(const auto&node:tree.nodes){if(!isPart(node))continue;if(!node.id||!node.type.verified||!node.type.type||strcmp(node.type.type->kind,"midi_part")||std::find(out.begin(),out.end(),node.id)!=out.end()){out.clear();return false;}out.push_back(node.id);}
 return true;
}catch(const std::bad_alloc&){out.clear();return false;}catch(const std::length_error&){out.clear();return false;}
static bool captureConcreteMidiPartDirectory(BridgeUnknown*p,const unsigned char*h,std::vector<uintptr_t>&out)try{
 if(!p||!midiPartConcreteLayout(h))return false;auto tree=project_track_tree::capture(p);
 return concreteMidiPartDirectoryFromTree(tree,[&](const project_track_tree::Node&n){return midiPartConcreteRole((BridgeUnknown*)n.id,h);},out);
}catch(const std::bad_alloc&){out.clear();return false;}catch(const std::length_error&){out.clear();return false;}

// Same concrete-Part directory and full peer frames as the former per-ID loop.
// Only interface discovery is shared within this one current boundary capture.
static bool captureConcreteMidiPartPeers(BridgeUnknown*p,const unsigned char*h,uintptr_t target,
        std::vector<MidiPartTargetCandidate>& observedParts,const ConcreteMidiPartVisitor&visitor)try{
 if(!p||!target||!midiPartConcreteLayout(h))return false;
 // The existing target resolver also sees generic branches outside the
 // formal track tree. Preserve its exact-ID uniqueness guard for each peer.
 std::sort(observedParts.begin(),observedParts.end(),[](const auto& left,const auto& right){
  return left.objectId<right.objectId;
 });
 unsigned targetMatches=0;
 ConcreteMidiPartVisitor collect=[&](BridgeUnknown*event,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<unsigned>& path){
  const auto id=(uintptr_t)event;
  const auto end=observedParts.end();
  auto match=std::lower_bound(observedParts.begin(),end,id,[](const auto& row,uintptr_t value){
   return row.objectId<value;
  });
  if(match==end||match->objectId!=id||(match+1!=end&&(match+1)->objectId==id))return false;
  if(static_cast<size_t>(match->pathLength)!=path.size()||
     !std::equal(path.begin(),path.end(),match->path,[](unsigned treeIndex,int resolverIndex){
      return static_cast<int>(treeIndex)==resolverIndex;
     }))return false;
  if(id==target){++targetMatches;return true;}
  return visitor(event,parent,own,path);
 };
 auto tree=project_track_tree::capture(p,false,&collect);
 return tree.complete&&targetMatches==1;
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
