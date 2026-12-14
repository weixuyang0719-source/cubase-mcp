#pragma once
// Deploy 16: class-agnostic removal plan and structural effect for Project/Remove Selected Tracks on ANY
// track kind (Audio, Instrument, Sampler, MIDI, Folder, Group/FX/VCA channel, Marker, Chord, Tempo,
// Signature, Ruler, Arranger, Video, ...). Pure: no host access, unit-tested offline
// (track_remove_any_core_test.cpp). The native operation supplies the facts per node:
//   track    formal track-compatible node (a row in the Project window)
//   folder   source-proven MFolderTrack
//   channel  generic class shared by Group/FX/VCA/Input/Output channel tracks (rva 61e3fd8, measured live
//            on 15.0.6.139: Cubase files these channel tracks inside auto "container" folders 编组/效果/VCA/输入/输出)
//   content  source-proven MIDI Part, Audio Event or Audio Part
#include <vector>
#include <cstdint>
#include <algorithm>
namespace track_remove_any_core {
struct Node{uintptr_t id=0,parent=0;bool track=false,folder=false,channel=false,content=false;};
enum class Policy{RefuseContents,IncludeContents,IncludeFolderContents};
inline bool has(const std::vector<uintptr_t>&v,uintptr_t id){return std::find(v.begin(),v.end(),id)!=v.end();}
inline const Node*find(const std::vector<Node>&tree,uintptr_t id){const Node*out=nullptr;for(auto&n:tree)if(n.id==id){if(out)return nullptr;out=&n;}return out;}
inline bool childrenOf(const std::vector<Node>&tree,uintptr_t id,std::vector<const Node*>&out){out.clear();for(auto&n:tree)if(n.parent==id)out.push_back(&n);return !out.empty();}
// An auto container folder holds nothing but channel tracks. Removing the container itself would take every
// Group/FX/VCA (or the I/O busses) with it, so it is never a removal target; its channels are.
inline bool channelContainer(const std::vector<Node>&tree,const Node&n){if(!n.track||!n.folder)return false;std::vector<const Node*>kids;if(!childrenOf(tree,n.id,kids))return false;for(auto k:kids)if(!k->track||!k->channel)return false;return true;}
// Targets plus every descendant (any class). Returns nullptr on success, else the refusal reason.
// `vanishable` lists container folders that Cubase may drop once their last channel goes.
inline const char*plan(const std::vector<Node>&tree,const std::vector<uintptr_t>&targets,Policy policy,
                       std::vector<uintptr_t>&removed,std::vector<uintptr_t>&vanishable){
 removed.clear();vanishable.clear();
 if(targets.empty())return "one_or_more_targets_required";   // build 44 (R25): was at most 64 per request
 if(tree.empty())return "complete_tree_required";
 for(size_t i=0;i<targets.size();++i){if(!targets[i])return "nonzero_target_required";for(size_t j=0;j<i;++j)if(targets[j]==targets[i])return "duplicate_target";
  auto n=find(tree,targets[i]);if(!n)return "target_absent_or_not_unique";
  if(!n->track)return "target_is_not_a_track";if(!n->parent||n->id==tree.front().id)return "Project_root_is_not_a_track";
  if(channelContainer(tree,*n))return "auto_channel_container_folder_not_removable_target_its_channels";}
 // Fixed point over parent links: the tree is pre-ordered, but do not rely on it.
 removed=targets;for(bool grew=true;grew;){grew=false;for(auto&n:tree)if(!has(removed,n.id)&&has(removed,n.parent)){removed.push_back(n.id);grew=true;}}
 for(auto&n:tree){if(!has(removed,n.id)||has(targets,n.id))continue;
  if(policy==Policy::RefuseContents&&(n.track||n.content))return "target_has_contents_policy_refuse_contents";}
 if(policy==Policy::IncludeContents)for(auto id:targets){auto t=find(tree,id);if(!t->folder)continue;for(auto&n:tree)if(n.track&&n.id!=id&&has(removed,n.id)){
   // A descendant track of a target Folder (direct or nested) needs the folder policy.
   for(uintptr_t up=n.parent;up;){if(up==id)return "Folder_with_tracks_requires_include_folder_contents";auto p=find(tree,up);if(!p)break;up=p->parent;}}}
 for(auto&n:tree){if(has(removed,n.id)||!n.track||!n.folder)continue;std::vector<const Node*>kids;if(!childrenOf(tree,n.id,kids))continue;bool all=true;for(auto k:kids)if(!has(removed,k->id)||!k->channel)all=false;if(all)vanishable.push_back(n.id);}
 return nullptr;
}
// Structural effect: every removed id is gone, nothing new appeared, every survivor keeps its parent and
// relative order. A vanishable container may disappear (reported in `vanished`) or stay.
inline bool removedExactly(const std::vector<Node>&before,const std::vector<Node>&after,const std::vector<uintptr_t>&removed,
                           const std::vector<uintptr_t>&vanishable,std::vector<uintptr_t>&vanished){
 vanished.clear();if(removed.empty())return false;
 for(auto&a:after)if(has(removed,a.id))return false;
 for(auto id:vanishable)if(!find(after,id)){bool any=false;for(auto&a:after)if(a.id==id)any=true;if(any)return false;vanished.push_back(id);}
 size_t i=0;for(auto&b:before){if(has(removed,b.id)||has(vanished,b.id))continue;if(i>=after.size())return false;auto&a=after[i++];
  if(a.id!=b.id||a.parent!=b.parent||a.track!=b.track||a.folder!=b.folder||a.channel!=b.channel||a.content!=b.content)return false;}
 return i==after.size();
}
}
