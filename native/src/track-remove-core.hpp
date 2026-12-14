#pragma once
#include <vector>
#include <cstdint>
namespace track_remove_core {
struct Node {uintptr_t id=0,parent=0;bool track=false,midi=false,selected=false,part=false,folder=false;};
inline bool selectedEmptyMidi(const std::vector<Node>&tree,const std::vector<uintptr_t>&ids){
 if(ids.empty()||ids.size()>64||tree.empty())return false;
 for(size_t i=0;i<ids.size();++i){if(!ids[i])return false;for(size_t j=0;j<i;++j)if(ids[j]==ids[i])return false;
  unsigned found=0;for(auto&n:tree)if(n.id==ids[i]){++found;if(!n.track||!n.midi||!n.selected||n.parent!=tree.front().id)return false;}
  if(found!=1)return false;for(auto&n:tree)if(n.parent==ids[i])return false;
 }
 for(auto&n:tree)if(n.track&&n.selected){bool found=false;for(auto id:ids)if(id==n.id)found=true;if(!found)return false;}
 return true;
}

inline bool selectedMidiParts(const std::vector<Node>&tree,const std::vector<uintptr_t>&ids,bool include,std::vector<uintptr_t>&removed){
 removed.clear();if(ids.empty()||ids.size()>64||tree.empty())return false;
 for(size_t i=0;i<ids.size();++i){if(!ids[i])return false;for(size_t j=0;j<i;++j)if(ids[j]==ids[i])return false;unsigned found=0;for(auto&n:tree)if(n.id==ids[i]){++found;if(!n.track||!n.midi||!n.selected||n.parent!=tree.front().id)return false;}if(found!=1)return false;}
 for(auto&n:tree){bool selected=false;for(auto id:ids)selected|=id==n.id;if(n.track&&n.selected&&!selected)return false;bool child=false;for(auto id:ids)child|=id==n.parent;if(child&&(!include||n.track||!n.part))return false;if(selected||child)removed.push_back(n.id);}
 for(auto&n:tree)for(auto id:removed)if(n.parent==id){bool root=false;for(auto track:ids)root|=track==id;if(!root)return false;}
 return removed.size()>=ids.size();
}
inline bool removedNodes(const std::vector<Node>&before,const std::vector<Node>&after,const std::vector<uintptr_t>&removed){
 if(removed.empty()||before.size()!=after.size()+removed.size())return false;size_t i=0;for(auto&n:before){bool gone=false;for(auto id:removed)gone|=id==n.id;if(gone)continue;if(i==after.size())return false;auto&x=after[i++];if(x.id!=n.id||x.parent!=n.parent||x.track!=n.track||x.midi!=n.midi||x.part!=n.part||x.folder!=n.folder)return false;}return i==after.size();
}
inline bool removedOnly(const std::vector<Node>&before,const std::vector<Node>&after,const std::vector<uintptr_t>&ids){
 if(!selectedEmptyMidi(before,ids)||after.size()+ids.size()!=before.size())return false;
 size_t at=0;for(auto&n:before){bool removed=false;for(auto id:ids)if(id==n.id)removed=true;if(removed)continue;
  if(at>=after.size())return false;auto&a=after[at++];if(a.id!=n.id||a.parent!=n.parent||a.track!=n.track||a.midi!=n.midi)return false;
 }return at==after.size();
}
}
