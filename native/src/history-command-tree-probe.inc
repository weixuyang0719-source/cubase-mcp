#include "bridge-edit-ambient.hpp"
// Read only, bounded evidence of the host's ACTUAL current native command tree.
// Unknown commands are never invoked, QI'd, retained, or read beyond their vtable pointer.
#include "history-command-tree-pins.hpp"
#include <vector>
namespace history_command_tree {
struct Node{uintptr_t object=0,vt=0;int parent=-1,role=0;uintptr_t methods[6]{};};
struct Frame{uintptr_t root=0,history=0,top=0,redo=0,topVt=0;int state=0;bool complete=false;std::vector<Node>nodes;const char*error=nullptr;};
static bool read(uintptr_t p,void*out,size_t n){return p&&nativeWindowContextRead(p,out,n);}
static bool ptr(uintptr_t p,uintptr_t&v){return read(p,&v,8);}
static bool inImage(uintptr_t p,uintptr_t h,size_t size){return p>=h&&p-h<size;}
static bool visit(Frame&f,uintptr_t object,int parent,int role,uintptr_t h,size_t imageSize,int depth){
 if(!object||depth>4||f.nodes.size()>=128){f.error="command_tree_depth_or_node_cap";return false;}
 for(auto&n:f.nodes)if(n.object==object){f.error="command_tree_duplicate_or_cycle";return false;}
 Node node;node.object=object;node.parent=parent;node.role=role;
 if(!ptr(object,node.vt)||!inImage(node.vt,h,imageSize)||!read(node.vt,node.methods,sizeof(node.methods))){f.error="command_interface_or_image_vtable_unreadable";return false;}
 int index=(int)f.nodes.size();f.nodes.push_back(node);
 uintptr_t main=object;
 if(role==1){ // GUndoEntry owns an undo interface; only this exact aggregate permits -0x10.
  if(node.vt!=h+0x5ee1568)return true;
  if(object<0x10){f.error="aggregate_secondary_underflow";return false;}main=object-0x10;
  uintptr_t primary=0;if(!ptr(main,primary)||primary!=h+0x5ee1460){f.error="aggregate_primary_secondary_role_mismatch";return false;}
 }else if(node.vt!=h+0x5ee1460)return true;
 uintptr_t list=main+0x30,vt=0,head=0,last=0;int count=0;
 if(!ptr(list,vt)||vt!=h+0x5f36738||!read(list+0x10,&count,4)||count<0||count>64||!ptr(list+0x18,head)||!ptr(list+0x20,last)){f.error="aggregate_list_profile_or_count_unavailable";return false;}
 uintptr_t seen[64]{},previous=0;int walked=0;
 while(head){
  if(walked>=count||walked>=64){f.error="aggregate_list_count_or_cycle_mismatch";return false;}
  for(int i=0;i<walked;++i)if(seen[i]==head){f.error="aggregate_list_cycle";return false;}
  seen[walked++]=head;uintptr_t next=0,command=0;
  if(!ptr(head,next)||!ptr(head+8,command)){f.error="aggregate_node_unreadable";return false;}
  if(!visit(f,command,index,2,h,imageSize,depth+1))return false;
  previous=head;head=next;
 }
 if(walked!=count||(count?previous!=last:bool(last))){f.error="aggregate_list_end_or_count_mismatch";return false;}return true;
}
static Frame capture(BridgeUnknown*p,void*history,const unsigned char*image){Frame f;f.root=(uintptr_t)p;f.history=(uintptr_t)history;uintptr_t h=(uintptr_t)image;size_t size=timeSnapshotCandidateImageSize(image);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){f.error="history_inhibited_or_group_active";return f;}f.top=(uintptr_t)bridge_edit::top<Entry>(history);f.redo=(uintptr_t)bridge_edit::redo<Entry>(history);
 if(!f.top){f.complete=true;return f;}uintptr_t vt=0;if(!ptr(f.top,vt)||!(f.topVt=vt)||vt!=h+0x62a6830){f.error="current_top_not_pinned_GUndoEntry";return f;}
 if(!read(f.top+0x40,&f.state,4)){f.error="entry_state_unreadable";return f;}
 uintptr_t array=f.top+0x18,storage=0;int count=0;
 if(!ptr(array,vt)||vt!=h+0x62a67a8||!read(array+0x1c,&count,4)||count<0||count>64||!ptr(array+0x20,storage)||(count&&!storage)){f.error="entry_command_array_profile_or_count_unavailable";return f;}
 for(int i=0;i<count;++i){uintptr_t command=0;if(!ptr(storage+size_t(i)*8,command)||!visit(f,command,-1,1,h,size,0))return f;}
 f.complete=true;return f;
}
static bool same(const Frame&a,const Frame&b){if(a.root!=b.root||a.history!=b.history||a.top!=b.top||a.topVt!=b.topVt||a.redo!=b.redo||a.state!=b.state||a.complete!=b.complete||a.nodes.size()!=b.nodes.size())return false;for(size_t i=0;i<a.nodes.size();++i){auto&x=a.nodes[i];auto&y=b.nodes[i];if(x.object!=y.object||x.vt!=y.vt||x.parent!=y.parent||x.role!=y.role|| compat_pins::compare(x.methods,y.methods,sizeof(x.methods)))return false;}return true;}
}
static void inspectProjectHistoryCommandTree(FILE*f,const char*arg){using namespace history_command_tree;unsigned pid=0;unsigned long long expected=0;int used=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx%n",&pid,&expected,&used)!=2||!used||arg[used]||pid!=GetCurrentProcessId()||!expected){controlError(f,"explicit_current_PID_root_required");return;}char canonical[96];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx",pid,expected);if(strcmp(canonical,arg)){controlError(f,"canonical_PID_root_required");return;}
 auto image=(const unsigned char*)GetModuleHandleW(nullptr);if(!historyCommandTreeBinary(image)){controlError(f,"command_tree_binary_profile_mismatch");return;}auto p=currentProjectOwned();if(!p||(uintptr_t)p!=expected){if(p)p->release();controlError(f,"expected_active_root_mismatch");return;}const char*error=nullptr;auto history=checkedProjectHistory(p,&error);if(!history||!partLengthHistoryTransitionBinary(history)){p->release();controlError(f,error?error:"history_transition_profile_unverified");return;}
 auto a=capture(p,history,image),b=capture(p,history,image);auto fresh=currentProjectOwned();const char*e=nullptr;bool rootSame=fresh==p&&fresh&&checkedProjectHistory(fresh,&e)==history;if(fresh)fresh->release();bool stable=rootSame&&same(a,b);bool ok=stable&&a.complete;uintptr_t h=(uintptr_t)image;size_t size=timeSnapshotCandidateImageSize(image);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"two_observations_equal\":%s,\"active_root_unchanged\":%s,\"undo_entry_token\":\"%llx\",\"redo_entry_token\":\"%llx\",\"entry_vtable_rva\":\"%llx\",\"entry_state\":%d,\"node_count\":%zu,\"nodes\":[",ok?"true":"false",stable?"true":"false",rootSame?"true":"false",(unsigned long long)a.top,(unsigned long long)a.redo,(unsigned long long)(inImage(a.topVt,h,size)?a.topVt-h:0),a.state,a.nodes.size());
 for(size_t i=0;i<a.nodes.size();++i){auto&n=a.nodes[i];if(i)fputc(',',f);fprintf(f,"{\"index\":%zu,\"parent_index\":%d,\"role\":\"%s\",\"object_token\":\"%llx\",\"vtable_rva\":\"%llx\",\"vtable_slot_target_rvas\":[",i,n.parent,n.role==1?"entry_undo_interface":"aggregate_primary_command",(unsigned long long)n.object,(unsigned long long)(n.vt-h));for(int j=0;j<6;++j){if(j)fputc(',',f);if(inImage(n.methods[j],h,size))fprintf(f,"\"%llx\"",(unsigned long long)(n.methods[j]-h));else fputs("null",f);}fputs("]}",f);}fputs("],\"error\":",f);if(ok)fputs("null",f);else jsonString(f,!rootSame?"active_root_changed":!stable?"command_tree_changed":a.error?a.error:"incomplete_command_tree");fputs(",\"recognized_container_layouts_only\":true,\"unknown_command_child_layouts_unassessed\":true,\"unknown_command_methods_invoked\":false,\"unknown_command_payload_dereferenced\":false,\"arbitrary_address_argument\":false,\"history_mutated\":false,\"undo_executed\":false,\"scope\":\"bounded_current_native_command_types_not_stretch_acceptance\"}",f);p->release();
}
