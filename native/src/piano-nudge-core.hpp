#pragma once
#include <cstring>
namespace piano_nudge_core {
// Original3763b90 branches and37647a0 cache groups; no PPQ scale inferred.
inline int group(int format){return format==0?0:format==1?1:(format>=2&&format<=7)||(format>=11&&format<=16)?2:format==8||format==9?3:format==10?4:-1;}
struct Model{int cells[9]{};unsigned char link=0,follow=0;};
inline int memoIndex(int g){return g==0?4:g==1?1:g==2?2:g==3?3:g==4?5:-1;}
inline bool same(const Model&a,const Model&b){return ! compat_pins::compare(a.cells,b.cells,sizeof(a.cells))&&a.link==b.link&&a.follow==b.follow;}
inline void flush(Model&m){int i=memoIndex(m.cells[0]);if(i>=0&&m.cells[6]!=-1)m.cells[i]=m.cells[6];}
inline bool format(Model&m,int f,bool force){int g=group(f);if(g<0)return false;if(!force&&m.cells[7]==f)return true;flush(m);m.cells[7]=f;m.cells[0]=g;if(!m.link)m.cells[6]=m.cells[memoIndex(g)];return true;}
inline bool choice(const Model&before,int id,Model&after){after=before;
 if(id<1000){after.link=0;after.cells[6]=id;return true;}
 if(id==1000){if(!before.link)flush(after);after.link=!before.link;if(!after.link){int i=memoIndex(after.cells[0]);after.cells[6]=i<0?-1:after.cells[i];}return true;}
 if(id==1001){after.follow=!before.follow;if(after.follow&&after.cells[8]!=18)return format(after,after.cells[8],true);return true;}
 if(id>=2000&&id<3000){int f=id-2000;if(after.cells[7]!=f){after.follow=0;return format(after,f,false);}return true;}
 return false;
}
inline bool ready(const Model&m){return group(m.cells[7])>=0&&group(m.cells[7])==m.cells[0]&&m.link<=1&&m.follow<=1&&m.cells[6]>=-1;}
// Original flush ignores active -1. Uninitialized group memories are legitimate;
// no ordinary menu action can reconstruct a lost -1 memory after a positive
// active index has been flushed into it. Protect that reachability boundary.
inline bool restorable(const Model&m){if(!ready(m))return false;for(int g=0;g<5;++g)if(m.cells[memoIndex(g)]<-1)return false;int i=memoIndex(m.cells[0]);if(m.link&&m.cells[6]!=-1&&m.cells[6]!=m.cells[i])return false;return !m.follow||m.cells[8]==18||m.cells[8]==m.cells[7];}
inline bool preservesUninitialized(const Model&before,const Model&after){for(int g=0;g<5;++g){int i=memoIndex(g);if(before.cells[i]<0&&before.cells[i]!=after.cells[i])return false;}return true;}
inline bool needsPendingFlushProtection(const Model&m){int i=memoIndex(m.cells[0]);return i>=0&&m.cells[6]>=0&&m.cells[6]!=m.cells[i];}

}
