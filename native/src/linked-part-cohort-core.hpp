#pragma once
#include <cstdint>
#include <vector>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include "bridge-collection-ceiling.hpp"
namespace linked_part_cohort {
struct Identity{uintptr_t part=0,data=0,dataVT=0;std::vector<int>path;};
struct Group{std::vector<size_t>members;uintptr_t data=0,dataVT=0;bool complete=false;const char*error=nullptr;};
// build 45: hashed (was O(n^2) over every MIDI Part of the project); same result: each row of a has exactly one row of b with its Part id, equal in backing and path.
static bool sameIdentities(const std::vector<Identity>&a,const std::vector<Identity>&b){if(a.size()!=b.size())return false;std::unordered_map<uintptr_t,size_t> at;const size_t dup=size_t(-1);for(size_t k=0;k<b.size();++k){auto ins=at.emplace(b[k].part,k);if(!ins.second)ins.first->second=dup;}for(auto&x:a){auto hit=at.find(x.part);if(hit==at.end()||hit->second==dup)return false;auto&y=b[hit->second];if(x.data!=y.data||x.dataVT!=y.dataVT||x.path!=y.path)return false;}return true;}
static Group group(const std::vector<Identity>&rows,uintptr_t part,const std::vector<int>&path){Group g;if(rows.empty()||rows.size()>size_t(bridge_ceiling::kProjectNodes)){g.error="complete_project_MIDI_Part_census_memory_safety_ceiling";return g;} /* build 45: was 64 Parts per project */size_t target=rows.size();std::unordered_set<uintptr_t> seenParts;std::set<std::vector<int>> seenPaths;for(size_t i=0;i<rows.size();++i){auto&r=rows[i];if(!r.part||!r.data||!r.dataVT||r.path.size()<2||r.path.size()>size_t(bridge_ceiling::kNestingDepth)){g.error="formal_Part_backing_identity_and_path_required";return g;}if(!seenParts.insert(r.part).second||!seenPaths.insert(r.path).second){g.error="duplicate_Part_identity_or_path";return g;}if(r.part==part){if(r.path!=path){g.error="fresh_target_ID_path_mismatch";return g;}target=i;}}
 if(target==rows.size()){g.error="explicit_target_not_in_fresh_project_census";return g;}g.data=rows[target].data;g.dataVT=rows[target].dataVT;for(size_t i=0;i<rows.size();++i)if(rows[i].data==g.data){if(rows[i].dataVT!=g.dataVT){g.error="same_backing_identity_with_changed_role";return g;}g.members.push_back(i);}g.complete=true;return g;}
}
