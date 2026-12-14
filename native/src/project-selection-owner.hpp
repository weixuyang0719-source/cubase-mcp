#pragma once
#include <unordered_map>

// Explicit selection only. Never use this witness for command/menu dispatch.
namespace explicit_selection_owner {
using IDs=std::vector<uintptr_t>;
inline bool reject(const char**reason,const char*value){if(reason)*reason=value;return false;}
inline bool contains(const IDs& ids,uintptr_t value){return std::find(ids.begin(),ids.end(),value)!=ids.end();}
// Selecting a Project row uses trackCompatible + primary QI + the pinned
// GetSelected implementation. A named concrete subtype is evidence for payload
// edits, not required for this host row operation (Group, FX, Marker, VCA, ...).
// Reject a known class whose constructor or primary failed its own checks.
inline bool selectionRow(const project_track_tree::Node&n){
 return n.track&&n.id&&n.selection.known&&n.selection.primary&&n.selection.vt&&n.selection.getter&&
        (!n.type.type||(n.type.verified&&n.type.primary==n.selection.primary));
}
inline bool anchors(const project_track_tree::Frame&tree,const IDs&tracks,const IDs&parts,IDs&required,const char**reason=nullptr){
 if(!tree.complete||tree.nodes.empty())return reject(reason,"selection_owner_target_tree_incomplete_or_empty");
 required=tracks;
 std::unordered_map<uintptr_t,const project_track_tree::Node*> partRows;
 if(!parts.empty())for(const auto&n:tree.nodes)if(!n.track)partRows.emplace(n.id,&n);
 for(auto id:parts){
  auto it=partRows.find(id);const auto*part=it==partRows.end()?nullptr:it->second;
  if(!part||!part->type.verified||!part->type.type||strcmp(part->type.type->kind,"midi_part")||!part->parent)return reject(reason,"selection_owner_target_Part_type_or_parent_unqualified");
  required.push_back(part->parent);
 }
 std::sort(required.begin(),required.end());required.erase(std::unique(required.begin(),required.end()),required.end());
 if(required.empty())return reject(reason,"selection_owner_target_anchor_empty");
 if(parts.empty()){
  // The Project row witnesses below still resolve and match the actual primary.
  // A shared primary cannot identify one requested row.
  std::unordered_map<uintptr_t,const project_track_tree::Node*> byRef;
  std::unordered_map<uintptr_t,unsigned> counts;
  for(auto&n:tree.nodes)if(n.track){
   if(!byRef.emplace(n.id,&n).second)return reject(reason,"selection_owner_target_track_not_unique");
   ++counts[n.selection.primary];
  }
  for(auto id:required){
   auto row=byRef.find(id);
   if(row==byRef.end()||!selectionRow(*row->second))return reject(reason,"selection_owner_target_track_type_or_formal_primary_unqualified");
   if(counts[row->second->selection.primary]!=1)return reject(reason,"selection_owner_target_primary_not_unique");
  }
 }else for(auto id:required){
  auto n=std::find_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto&row){return row.id==id;});
  if(n==tree.nodes.end()||!n->track||!n->type.verified||!n->selection.known||!n->type.primary||n->selection.primary!=n->type.primary)return reject(reason,"selection_owner_target_track_type_or_formal_primary_unqualified");
  if(std::count_if(tree.nodes.begin(),tree.nodes.end(),[&](const auto&row){return row.track&&row.type.primary==n->type.primary;})!=1)return reject(reason,"selection_owner_target_primary_not_unique");
 }
 return true;
}
inline bool disjoint(const project_track_tree::Frame&foreign,const IDs&tracks,const IDs&parts,const IDs&primaries,const char**reason=nullptr){
 if(!foreign.complete||foreign.nodes.empty())return reject(reason,"selection_owner_foreign_tree_incomplete_or_empty");
 for(const auto&n:foreign.nodes){
  // Exclusion needs formal identity, not the foreign channel's writable concrete class.
  const uintptr_t primary=n.track?n.selection.primary:n.type.primary;
  if(n.track&&(!n.selection.known||!primary))return reject(reason,"selection_owner_foreign_formal_primary_unqualified");
  if(contains(tracks,n.id)||contains(parts,n.id)||(primary&&contains(primaries,primary)))return reject(reason,"selection_owner_foreign_generic_or_primary_overlap");
 }
 return true;
}
static void emit(FILE*f,const IDs&proof){
 fputs(",\"selection_window_ownership_basis\":",f);
 jsonString(f,proof.empty()?"unresolved":proof.front()?"explicit_active_project_unique_track_primary_in_owned_arrange_rows":"existing_priority1_or_single_project_priority2");
}
template<class RowLookup>static bool bindObserved(uintptr_t image,BridgeUnknown*project,uintptr_t focus,uintptr_t unit,uintptr_t expectView,uintptr_t expectStore,
                  const IDs&tracks,const IDs&parts,unsigned priority,IDs&proof,RowLookup lookup,const char**reason=nullptr){
 if(reason)*reason=nullptr;proof.clear();if(!project)return reject(reason,"selection_owner_target_project_absent");
 // Preserve the original foreground path, including the two-project #151 result.
 // Only the additional background route needs the independent row-ownership witness.
 if(priority==1||(priority==2&&explicitProjectSoleRegistry(project))){proof={0,(uintptr_t)project};return true;}
 NativeProjectActivationRuntime registry;auto roots=registry.snapshot();auto root=(uintptr_t)project;
 if(!roots.available||roots.busy||roots.blocked||roots.activeRoot!=root||roots.count<1||
    registry.brokerRoot()!=root||!registry.brokerAvailable()||!trackFolderBinderProfile(image))return reject(reason,"selection_owner_active_registry_or_binder_profile_unqualified");
 auto tree=project_track_tree::capture(project,true);IDs required,primaries;
 if(!anchors(tree,tracks,parts,required,reason))return false;
 for(const auto&n:tree.nodes)if(std::binary_search(required.begin(),required.end(),n.id))primaries.push_back(n.selection.primary);
 UnitOwnedList views,lists;const char*why=nullptr;
 if(!project_arrange_views::read(image,unit,focus,nativeWindowContextRead,views,why))return reject(reason,"selection_owner_arrange_views_unavailable");
 uintptr_t view=0;
 for(int i=0;i<views.count;++i)if(views.rows[i].vtable==image+0x62e7038){if(view)return reject(reason,"selection_owner_track_view_not_unique");view=views.rows[i].object;}
 if(!view||(expectView&&view!=expectView))return reject(reason,"selection_owner_track_view_absent_or_changed");
 auto meta=project_part_selection::trackMetadata(image,view,nativeWindowContextRead);
 if(!meta.ownerBinding||!meta.model||!meta.store||(expectStore&&meta.store!=expectStore))return reject(reason,"selection_owner_track_model_or_selection_store_unqualified");
 uintptr_t cm=0,vt=0;
 if(!nativeWindowContextRead(unit+0x1d8,&cm,8)||!cm||!nativeWindowContextRead(cm,&vt,8)||vt!=image+0x62cf5a0||
    !readUnitExactCmList(image,cm+0x18,nativeWindowContextRead,lists)||!lists.count)return reject(reason,"selection_owner_combined_owner_or_list_unqualified");
 IDs witness={1,root,roots.activeObject,focus,unit,view,meta.model,meta.store,cm};
 for(int i=0;i<lists.count;++i){
  auto&list=lists.rows[i];uintptr_t back=0;
  if(list.vtable!=image+0x62cf398||!nativeWindowContextRead(list.object+0x168,&back,8)||back!=cm)return reject(reason,"selection_owner_divided_list_owner_unqualified");
  witness.push_back(list.object);
 }
 for(const auto&n:tree.nodes)if(std::binary_search(required.begin(),required.end(),n.id)){
  unsigned hits=0;witness.push_back(n.id);witness.push_back(n.selection.primary);
  for(int i=0;i<lists.count;++i){
   auto list=lists.rows[i].object;
   auto row=lookup(list,n.selection.primary);
   if(!row)continue;
   uintptr_t rowVT=0,owner=0,primary=0;
   if(!nativeWindowContextRead(row,&rowVT,8)||rowVT!=image+0x62cf460||
      !nativeWindowContextRead(row+0x20,&owner,8)||owner!=list||
      !nativeWindowContextRead(row+0x50,&primary,8)||primary!=n.selection.primary)return reject(reason,"selection_owner_target_row_owner_or_primary_unqualified");
   ++hits;witness.push_back(list);witness.push_back(row);
  }
  if(!hits)return reject(reason,"selection_owner_target_authoritative_row_absent");
 }
 unsigned activeCount=0;
 for(int i=0;i<roots.count;++i){
  const auto&entry=roots.rows[i];witness.push_back(entry.root);witness.push_back(entry.object);
  if(entry.root==root){if(!entry.active||entry.object!=roots.activeObject)return reject(reason,"selection_owner_active_registry_entry_changed");++activeCount;continue;}
  NativeProjectActivationRuntime pin;
  if(!entry.root||entry.active||!pin.pin(roots.manager,entry.root,root))return reject(reason,"selection_owner_foreign_project_pin_unqualified");
  // Same retained foreign hierarchy, plus source-pinned formal primary QI/GetSelected.
  // No music payload, activation, command receiver or inferred writable class.
  auto other=project_track_tree::capture((BridgeUnknown*)entry.root,true);
  if(!disjoint(other,required,parts,primaries,reason))return false;
 }
 if(activeCount!=1||!nativeActivationSameRegistry(roots,registry.snapshot())||registry.brokerRoot()!=root||!registry.brokerAvailable())return reject(reason,"selection_owner_registry_changed_after_ownership_observation");
 proof.swap(witness);return true;
}
static bool bind(uintptr_t image,BridgeUnknown*project,uintptr_t focus,uintptr_t unit,uintptr_t expectView,uintptr_t expectStore,
                 const IDs&tracks,const IDs&parts,unsigned priority,IDs&proof,const char**reason=nullptr){
 using Lookup=void*(*)(void*,void*);
 return bindObserved(image,project,focus,unit,expectView,expectStore,tracks,parts,priority,proof,[&](uintptr_t list,uintptr_t primary){
  return (uintptr_t)((Lookup)(image+0x37deaa0))((void*)list,(void*)primary);
 },reason);
}
}
