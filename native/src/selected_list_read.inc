// Concrete GSelectionList readonly decoder. No vtable calls or selection mutation.
// Selection instance acquisition from the current editor is NOT established here.
static bool selectionSpan(const void* pointer,size_t bytes){
    uintptr_t cursor=(uintptr_t)pointer;if(!cursor||bytes>~(uintptr_t)0-cursor)return false;uintptr_t end=cursor+bytes;
    while(cursor<end){MEMORY_BASIC_INFORMATION m={};if(!VirtualQuery((void*)cursor,&m,sizeof(m))||m.State!=MEM_COMMIT||(m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        DWORD p=m.Protect&0xff;if(p!=PAGE_READONLY&&p!=PAGE_READWRITE&&p!=PAGE_WRITECOPY&&p!=PAGE_EXECUTE_READ&&p!=PAGE_EXECUTE_READWRITE&&p!=PAGE_EXECUTE_WRITECOPY)return false;
        uintptr_t next=(uintptr_t)m.BaseAddress+m.RegionSize;if(next<=cursor)return false;cursor=next<end?next:end;
    }return true;
}
#include "selection_binary_gates.inc"
static bool selectionWord(const void* address,uintptr_t& out){if(!selectionSpan(address,sizeof(out)))return false;memcpy(&out,address,sizeof(out));return true;}
#include "bridge-grow-array.hpp"
#include "bridge-collection-ceiling.hpp"
#include <unordered_map>
#include <unordered_set>
struct SelectedGraphBinding{uintptr_t nativeObject=0,genericEvent=0,partId=0;int role=0;}; // 1 Part, 2 Note, 3 CC; caller verified fresh graph
struct SelectedNativeListRead{GrowVec<uintptr_t> items,eventIds,partIds;GrowVec<int> roles;int count=0;   /* build 46: was [512] */bool typedBindingComplete=false,liveContextVerified=false;const char* error=nullptr;};
static bool readConcreteSelectedList(const void* selection,const unsigned char* host,const SelectedGraphBinding* graph,int graphCount,SelectedNativeListRead& out){
    out=SelectedNativeListRead();if(!host||!selectionListBinary(host)){out.error="unsupported_selection_list_binary";return false;}
    uintptr_t vt=0,listvt=0,head=0,tail=0;
    const unsigned char* s=(const unsigned char*)selection;
    if(!selectionSpan(s,0x50)||!selectionWord(s,vt)||vt!=(uintptr_t)host+0x65ce6f8||!selectionWord(s+0x28,listvt)||listvt!=(uintptr_t)host+0x5f36738){out.error="not_concrete_gselectionlist";return false;}
    int count=0,outerCount=0;memcpy(&outerCount,s+0x10,4);memcpy(&count,s+0x38,4);selectionWord(s+0x40,head);selectionWord(s+0x48,tail);
    if(outerCount!=count||count<0||(size_t)count>bridge_ceiling::kProjectNodes||((count==0)!=(head==0))||((count==0)!=(tail==0))){out.error="selection_list_count_or_endpoints_invalid";return false;}
    if(graphCount<0||(size_t)graphCount>bridge_ceiling::kProjectNodes||(!graph&&graphCount)){out.error="invalid_fresh_graph_bindings";return false;}
    std::vector<uintptr_t> nodes,links;std::unordered_set<uintptr_t> seenItems;std::unordered_multimap<uintptr_t,int> graphAt;
    try{nodes.assign((size_t)count,0);links.assign((size_t)count,0);for(int j=0;j<graphCount;++j)graphAt.emplace(graph[j].nativeObject,j);}catch(...){out.error="selection_list_allocation_failed";return false;}
    uintptr_t node=head,previous=0;bool mapped=true;
    for(int i=0;i<count;++i){
        uintptr_t next=0,item=0,prev=0;
        if(!node||!selectionSpan((void*)node,0x18)||!selectionWord((void*)node,next)||!selectionWord((void*)(node+8),item)||!selectionWord((void*)(node+0x10),prev)||prev!=previous||!item){out.error="selection_node_chain_invalid";return false;}
        if(!seenItems.insert(item).second){out.error="duplicate_selected_native_identity";return false;}
        nodes[i]=node;links[i]=next;out.items[i]=item;int matches=0;
        out.eventIds[i]=0;out.partIds[i]=0;out.roles[i]=0;{auto range=graphAt.equal_range(item);for(auto g=range.first;g!=range.second;++g){++matches;out.eventIds[i]=graph[g->second].genericEvent;out.partIds[i]=graph[g->second].partId;out.roles[i]=graph[g->second].role;}}
        if(matches!=1||!out.eventIds[i]||out.roles[i]<1||out.roles[i]>3)mapped=false;
        previous=node;node=next;++out.count;
    }
    int afterCount=0,afterOuter=0;memcpy(&afterOuter,s+0x10,4);uintptr_t afterHead=0,afterTail=0;memcpy(&afterCount,s+0x38,4);selectionWord(s+0x40,afterHead);selectionWord(s+0x48,afterTail);
    if(node||previous!=tail||afterOuter!=outerCount||afterCount!=count||afterHead!=head||afterTail!=tail){out.error="selection_list_changed_or_incomplete";return false;}
    for(int i=0;i<count;++i){uintptr_t next=0,item=0,prev=0;if(!selectionWord((void*)nodes[i],next)||next!=links[i]||!selectionWord((void*)(nodes[i]+8),item)||item!=out.items[i]||!selectionWord((void*)(nodes[i]+0x10),prev)||prev!=(i?nodes[i-1]:0)){out.error="selection_nodes_changed_during_read";return false;}}
    out.typedBindingComplete=mapped;
    // The list may be a detached clone; decoder success never proves editor source.
    out.liveContextVerified=false;return true;
}
