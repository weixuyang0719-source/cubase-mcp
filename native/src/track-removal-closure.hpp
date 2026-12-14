#pragma once
#include "bridge-collection-ceiling.hpp"
#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
namespace track_removal_closure {
enum class Kind {Root,Folder,Midi,Instrument,Part,Unsupported};
struct Node {uintptr_t id=0,parent=0;Kind kind=Kind::Unsupported;};
// Adapter input must come from the existing complete formal Track tree. No UI names.
inline bool closure(const std::vector<Node>&tree,const std::vector<uintptr_t>&targets,
                    std::vector<uintptr_t>&removed,std::string&error){
 removed.clear();auto fail=[&](const char*e){error=e;removed.clear();return false;};
 // build 44 (R25): were 64 targets / 4096 tree nodes; the tree is indexed once (duplicates stay detected)
 if(targets.empty()||targets.size()>tree.size()||tree.size()>bridge_ceiling::kProjectNodes)return fail("explicit_track_targets_within_the_complete_tree_required");
 std::unordered_map<uintptr_t,const Node*>index;index.reserve(tree.size());std::unordered_set<uintptr_t>dup;
 for(auto&n:tree)if(!index.emplace(n.id,&n).second)dup.insert(n.id);
 auto find=[&](uintptr_t id)->const Node*{if(dup.count(id))return nullptr;auto k=index.find(id);return k==index.end()?nullptr:k->second;};
 for(auto&n:tree){if(!n.id||!find(n.id))return fail("unique_nonzero_formal_tree_identities_required");if(n.parent&&!find(n.parent))return fail("parent_missing_from_complete_tree");std::vector<uintptr_t>seen;auto*p=&n;while(p->parent){if(std::find(seen.begin(),seen.end(),p->id)!=seen.end())return fail("cyclic_formal_tree");seen.push_back(p->id);p=find(p->parent);}}
 std::vector<uintptr_t>unique;
 for(auto id:targets){auto*n=find(id);if(!n||n->kind==Kind::Root||n->kind==Kind::Part||n->kind==Kind::Unsupported)return fail("explicit_supported_track_targets_required");if(std::find(unique.begin(),unique.end(),id)!=unique.end())return fail("duplicate_target");unique.push_back(id);}
 for(auto id:targets){auto*n=find(id);while(n->parent){n=find(n->parent);if(std::find(targets.begin(),targets.end(),n->id)!=targets.end())return fail("ancestor_descendant_targets_overlap");}}
 for(auto&n:tree){auto*p=&n;bool within=false;for(;;){if(std::find(targets.begin(),targets.end(),p->id)!=targets.end()){within=true;break;}if(!p->parent)break;p=find(p->parent);}if(!within)continue;
  if(n.kind==Kind::Unsupported||n.kind==Kind::Root)return fail("unsupported_descendant_in_removal_closure");
  if(n.kind==Kind::Part){auto*parent=find(n.parent);if(!parent||(parent->kind!=Kind::Midi&&parent->kind!=Kind::Instrument))return fail("Part_parent_not_formal_MIDI_or_Instrument_track");}
  removed.push_back(n.id);
 }
 error.clear();return true;
}
}
