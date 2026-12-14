#pragma once
#include "bridge-collection-ceiling.hpp"
#include <vector>
#include <string>
#include <algorithm>
namespace unified_track_observer {
struct Node {uintptr_t id=0,parent=0,vt=0,primary=0;std::vector<unsigned>path;std::wstring name;std::string role,error;bool track=false,nameKnown=false,iteratorKnown=false,verified=false;};
struct Frame {bool complete=false;std::vector<Node>nodes;};
inline bool sameNode(const Node&a,const Node&b){return a.id==b.id&&a.parent==b.parent&&a.vt==b.vt&&a.primary==b.primary&&a.path==b.path&&a.name==b.name&&a.role==b.role&&a.error==b.error&&a.track==b.track&&a.nameKnown==b.nameKnown&&a.iteratorKnown==b.iteratorKnown&&a.verified==b.verified;}
inline const Node*find(const Frame&f,uintptr_t id){const Node*out=nullptr;for(auto&n:f.nodes)if(n.id==id){if(out)return nullptr;out=&n;}return out;}
inline bool valid(const Frame&f){if(!f.complete||f.nodes.empty()||f.nodes.size()>bridge_ceiling::kProjectNodes)return false;   // build 44 (R25): was 2048
 std::vector<uintptr_t>ids;ids.reserve(f.nodes.size());for(auto&n:f.nodes){if(!n.id)return false;ids.push_back(n.id);}
 std::sort(ids.begin(),ids.end());return std::adjacent_find(ids.begin(),ids.end())==ids.end();}
inline bool same(const Frame&a,const Frame&b){if(!valid(a)||!valid(b)||a.nodes.size()!=b.nodes.size())return false;for(size_t i=0;i<a.nodes.size();++i)if(!sameNode(a.nodes[i],b.nodes[i]))return false;return true;}
struct Result {bool ok=false;std::string error="not_observed";std::vector<uintptr_t>automaticFolders;};
inline Result verify(const Frame&before,const Frame&after,const std::vector<uintptr_t>&targets,const std::vector<std::wstring>&names,bool allowNativeFolder){Result r;auto fail=[&](const char*s){r.error=s;return r;};if(!valid(before)||!valid(after)||targets.empty()||targets.size()!=names.size()||targets.size()>size_t(bridge_ceiling::kMixerChannels))return fail("incomplete_tree_or_target_scope");const uintptr_t root=before.nodes[0].id;if(after.nodes[0].id!=root)return fail("root_changed");
 for(auto&old:before.nodes){auto*now=find(after,old.id);if(!now||!sameNode(old,*now))return fail("preexisting_node_changed");}
 for(size_t i=0;i<targets.size();++i){if(!targets[i]||find(before,targets[i]))return fail("target_preexisted");for(size_t j=0;j<i;++j)if(targets[i]==targets[j])return fail("duplicate_target_scope");auto*n=find(after,targets[i]);if(!n||!n->track||!n->nameKnown||n->name!=names[i]||!n->vt||!n->iteratorKnown)return fail("target_identity_name_or_class_unverified");
  if(n->parent!=root){auto*p=find(after,n->parent);if(!allowNativeFolder||!p||!p->track||!p->verified||p->role!="MFolderTrack"||p->parent!=root||!p->iteratorKnown)return fail("target_not_in_root_or_qualified_native_folder");}}
 for(auto&n:after.nodes){if(find(before,n.id))continue;bool target=false;for(auto id:targets)if(id==n.id)target=true;if(target)continue;
  if(!allowNativeFolder||!n.track||!n.verified||n.role!="MFolderTrack"||n.parent!=root||!n.nameKnown||!n.iteratorKnown)return fail("unexpected_new_non_target_node");unsigned direct=0;for(auto&child:after.nodes)if(child.parent==n.id){bool owned=false;for(auto id:targets)if(id==child.id)owned=true;if(!owned)return fail("new_native_folder_has_non_target_member");++direct;}if(!direct)return fail("empty_extra_native_folder");r.automaticFolders.push_back(n.id);
 }
 r.ok=true;r.error.clear();return r;}
}
