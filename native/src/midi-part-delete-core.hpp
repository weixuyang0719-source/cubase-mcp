#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
namespace midi_part_delete_core {
template<class Rows,class Targets> bool removalPaths(const Rows&before,const Rows&after,const Targets&targets){
 if(targets.empty()||before.size()!=after.size()+targets.size())return false;
 auto removed=[&](uintptr_t id){for(auto&t:targets)if(t.id==id)return true;return false;};
 size_t j=0;
 for(auto&old:before){
  if(removed(old.id))continue;
  if(j>=after.size())return false;
  auto&now=after[j++];if(now.id!=old.id||now.parent!=old.parent)return false;
  auto path=old.path;
  for(auto&t:targets){if(t.path.empty())return false;size_t depth=t.path.size()-1;
   bool same=old.path.size()>depth;for(size_t k=0;same&&k<depth;++k)if(old.path[k]!=t.path[k])same=false;
   if(same&&old.path[depth]>t.path[depth]){if(!path[depth])return false;--path[depth];}
  }
  if(now.path!=path)return false;
 }
 return j==after.size();
}
inline bool ownControl(const char*op){
 if(!op)return false;auto end=strchr(op,':');size_t n=end?(size_t)(end-op):strlen(op);
 for(auto name:{"inspect_deleted_midi_parts_receipt","control_deleted_midi_parts"})if(strlen(name)==n&&! compat_pins::compare(op,name,n))return true;
 return false;
}
}
