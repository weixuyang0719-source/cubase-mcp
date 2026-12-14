#pragma once
#include <vector>
#include <cstdint>
namespace linked_note_cc_values {
struct Item{uintptr_t id=0;bool cc=false;int expected=0,value=0;};
static bool validItems(const std::vector<Item>&v){if(v.empty()||v.size()>size_t(bridge_ceiling::kRequestItems))return false;for(size_t i=0;i<v.size();++i){auto&t=v[i];if(!t.id||t.expected<0||t.expected>127||t.value<0||t.value>127)return false;for(size_t j=0;j<i;++j)if(v[j].id==t.id)return false;}return true;}
template<class Frame,class Apply>static bool projectCohort(Frame&f,uintptr_t target,uintptr_t backing,const std::vector<uintptr_t>&members,Apply apply){
 if(f.container!=backing||members.size()<2||members.size()>16)return false;unsigned targetHits=0;for(size_t i=0;i<members.size();++i){auto id=members[i];if(!id)return false;for(size_t j=0;j<i;++j)if(members[j]==id)return false;if(id==target){++targetHits;continue;}unsigned found=0;for(auto&p:f.peers)if(p.id==id){if(p.container!=backing)return false;++found;}if(found!=1)return false;}if(targetHits!=1)return false;
 if(!apply(f))return false;for(auto&p:f.peers){bool linked=false;for(auto id:members)linked|=id==p.id;if(linked&&!apply(p.frame))return false;}return true;
}
}
