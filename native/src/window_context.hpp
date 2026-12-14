#pragma once
#include <cstdint>
#include <cstring>
namespace native_window_context {
struct Row { uintptr_t window=0, windowVt=0, state=0, platform=0, owner=0, ownerVt=0, document=0; bool keyController=false; };
struct Result { Row rows[512]{}; unsigned count=0; const char* error=nullptr; bool hwndBindingVerified=false, selectionAcquired=false; };
// read(address, destination, size) must reject inaccessible spans. Execute on main UI thread.
template<class Read> bool acquire(uintptr_t image,Read read,Result& out) {
 out=Result{};
 auto word=[&](uintptr_t p,uintptr_t& v){return p&&read(p,&v,sizeof(v));};
 uintptr_t manager=0,vt=0,head=0,tail=0; int count=0;
 if(!word(image+0x77c0740,manager)||!word(manager,vt)||vt!=image+0x65c9b08){out.error="native_window_manager_unavailable";return false;}
 uintptr_t list=manager+0x110;
 if(!word(list,vt)||vt!=image+0x5ede808||!read(list+0x10,&count,4)||!word(list+0x18,head)||!word(list+0x20,tail)||count<0||count>512||((count==0)!=(head==0))||((count==0)!=(tail==0))){out.error="native_window_container_invalid";return false;}
 uintptr_t nodes[512]{}, node=head, last=0;
 for(int i=0;i<count;++i){
  for(int j=0;j<i;++j)if(nodes[j]==node){out.error="native_window_cycle";return false;}
  nodes[i]=node; Row& r=out.rows[i];uintptr_t next=0;
  if(!word(node,next)||!word(node+8,r.window)||!word(r.window,r.windowVt)){out.error="native_window_node_invalid";return false;}
  // Derived UWindow classes are possible. Only exact UWindow instances get field decoding.
  if(r.windowVt==image+0x5eeec20||r.windowVt==image+0x5fb6f60){
   uintptr_t back=0;
   if(!word(r.window+0x80,r.state)||!word(r.state,back)||back!=r.window||!word(r.state+0x80,r.platform)||!word(r.window+0x78,r.owner)){out.error="native_window_backreference_invalid";return false;}
   if(r.owner){if(!word(r.owner,r.ownerVt)){out.error="native_window_owner_unreadable";return false;}
    if(r.ownerVt==image+0x5f17668){r.keyController=true;if(!word(r.owner+0x180,r.document)){out.error="key_controller_document_unreadable";return false;}}
   }
  }
  last=node;node=next;++out.count;
 }
 int afterCount=0;uintptr_t afterHead=0,afterTail=0,afterManager=0;
 if(node||last!=tail||!read(list+0x10,&afterCount,4)||!word(list+0x18,afterHead)||!word(list+0x20,afterTail)||!word(image+0x77c0740,afterManager)||afterCount!=count||afterHead!=head||afterTail!=tail||afterManager!=manager){out.error="native_window_container_changed";return false;}
 return true;
}
}
