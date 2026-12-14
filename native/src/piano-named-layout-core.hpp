#pragma once
#include <cstdint>
#include <vector>
namespace piano_named_layout {
struct Identity {uintptr_t project=0,window=0,owner=0,unit=0,part=0;int contextIndex=-1;unsigned count=0;std::vector<uintptr_t> contexts,classes;   /* build 46: was [128] */bool complete=false;};
inline bool sameOwnedPart(const Identity&a,const Identity&b){
 if(!a.complete||!b.complete||!a.project||!a.window||!a.owner||!a.unit||!a.part||a.contextIndex<0||!a.count||a.contexts.size()!=a.count||b.contexts.size()!=b.count||a.classes.size()!=a.count||b.classes.size()!=b.count||(unsigned)a.contextIndex>=a.count||a.project!=b.project||a.window!=b.window||a.owner!=b.owner||a.unit!=b.unit||a.part!=b.part||a.contextIndex!=b.contextIndex||a.count!=b.count)return false;
 for(unsigned i=0;i<a.count;++i)if(a.contexts[i]!=b.contexts[i]||a.classes[i]!=b.classes[i])return false;return true;
}
inline bool canRebind(bool layoutSetterSubmitted,unsigned exactKeyViewMatches,const Identity&before,const Identity&after){return layoutSetterSubmitted&&exactKeyViewMatches==1&&sameOwnedPart(before,after);}
}
