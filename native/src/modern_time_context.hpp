#pragma once
#include <cstdint>
#include <cstring>
namespace modern_time_context {
struct Adapter {uintptr_t identity=0,vtable=0,c8Method=0,d0Method=0,d8Method=0;};
struct Result {uintptr_t primary=0; Adapter adapters[512]{}; int count=0;const char* error=nullptr;bool selectionAcquired=false;};
// Exact modern MTime +10 interface only. No native calls, lazy getters, or raw input API.
template<class Read> bool acquire(uintptr_t image,uintptr_t discoveredWindowOwner,Read read,Result& out){
 out=Result{};auto word=[&](uintptr_t p,uintptr_t& v){return p&&read(p,&v,8);};uintptr_t vt=0;
 if(!word(discoveredWindowOwner,vt)||vt!=image+0x62c5650||discoveredWindowOwner<16){out.error="not_modern_mtime_interface";return false;}
 uintptr_t primary=discoveredWindowOwner-16;out.primary=primary;
 if(!word(primary,vt)||vt!=image+0x62c53c8){out.error="modern_mtime_primary_mismatch";return false;}
 uintptr_t list=primary+0x448,head=0,tail=0;int count=0;
 if(!word(list,vt)||vt!=image+0x5ede808||!read(list+0x10,&count,4)||!word(list+0x18,head)||!word(list+0x20,tail)||count<0||count>512||((count==0)!=(head==0))||((count==0)!=(tail==0))){out.error="modern_mtime_parts_container_invalid";return false;}
 uintptr_t nodes[512]{},node=head,last=0;
 for(int i=0;i<count;++i){for(int j=0;j<i;++j)if(node==nodes[j]){out.error="modern_mtime_parts_cycle";return false;}nodes[i]=node;
  uintptr_t next=0;Adapter& a=out.adapters[i];if(!word(node,next)||!word(node+8,a.identity)||!word(a.identity,a.vtable)||!word(a.vtable+0xc8,a.c8Method)||!word(a.vtable+0xd0,a.d0Method)||!word(a.vtable+0xd8,a.d8Method)){out.error="modern_mtime_part_adapter_unreadable";return false;}
  last=node;node=next;++out.count;
 }
 uintptr_t afterHead=0,afterTail=0;int afterCount=0;
 if(node||last!=tail||!read(list+0x10,&afterCount,4)||!word(list+0x18,afterHead)||!word(list+0x20,afterTail)||count!=afterCount||head!=afterHead||tail!=afterTail){out.error="modern_mtime_parts_changed";return false;}
 return true;
}
}
