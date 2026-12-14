#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
namespace linked_note_mute {
struct Desired{uintptr_t id=0;bool muted=false;};
template<class States>static bool projectExpected(const States&source,const std::vector<uintptr_t>&members,const std::vector<Desired>&wanted,const char*mode,States&out){
 if(members.size()<2||members.size()>16||wanted.empty()||wanted.size()>size_t(bridge_ceiling::kRequestItems))return false;
 for(size_t i=0;i<members.size();++i){if(!members[i])return false;for(size_t j=0;j<i;++j)if(members[i]==members[j])return false;}
 bool toggle=!strcmp(mode,"toggle"),mute=!strcmp(mode,"mute");if(!toggle&&!mute&&strcmp(mode,"unmute"))return false;
 for(size_t i=0;i<wanted.size();++i){auto&w=wanted[i];if(!w.id)return false;for(size_t j=0;j<i;++j)if(w.id==wanted[j].id)return false;for(auto part:members){unsigned count=0;for(auto&s:source)if(s.part==part&&s.id==w.id){++count;if(s.muted!=w.muted)return false;}if(count!=1)return false;}}
 out=source;for(auto&s:out){bool linked=false;for(auto p:members)linked|=s.part==p;if(!linked)continue;for(auto&w:wanted)if(s.id==w.id)s.muted=toggle?!w.muted:mute;}return true;
}
}
