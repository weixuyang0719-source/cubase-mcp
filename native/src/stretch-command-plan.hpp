#pragma once
#ifndef CUBASE_STRETCH_COMMAND_PLAN_HPP
#define CUBASE_STRETCH_COMMAND_PLAN_HPP
// Pure bounded decoder of commands queued by the original MIDI Stretch factory.
// Does not construct musical events, call setters, submit or infer scalar times.
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
namespace stretch_command_plan {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Value {double start=0,length=0,offset=0,factor=0;};
struct Target {uintptr_t object=0,owner=0;bool part=false;Value before{},accepted{};};
struct Command {uintptr_t object=0,target=0,owner=0;uint16_t flags=0;Value value{};};
struct Plan {std::vector<Target>targets;std::vector<Command>commands;std::vector<uintptr_t>visited;bool complete=false,musicChanged=false,partChanged=false;const char*error=nullptr;};
static bool bits(double a,double b){return ! compat_pins::compare(&a,&b,8);}
static bool same(const Value&a,const Value&b){return bits(a.start,b.start)&&bits(a.length,b.length)&&bits(a.offset,b.offset)&&bits(a.factor,b.factor);}
static bool get(Read read,void*cookie,uintptr_t p,void*out,size_t n){return p&&p<=UINTPTR_MAX-n&&read(cookie,p,out,n);}
template<class T>static bool field(Read r,void*c,uintptr_t p,T&v){return get(r,c,p,&v,sizeof(v));}
static bool reject(Plan&p,const char*why){p.error=why;return false;}
static bool visit(Plan&p,Read r,void*c,uintptr_t object,uintptr_t image,int depth){
 if(depth>4||p.visited.size()>=512)return reject(p,"Stretch_command_tree_cap");
 for(auto x:p.visited)if(x==object)return reject(p,"Stretch_command_tree_cycle_or_duplicate");p.visited.push_back(object);
 uintptr_t vt=0;if(!field(r,c,object,vt))return reject(p,"Stretch_command_vtable_unreadable");
 if(vt==image+0x5ee1460){
  uintptr_t list=object+0x30,listvt=0,head=0,last=0;int count=0;
  if(!field(r,c,list,listvt)||listvt!=image+0x5f36738||!field(r,c,list+0x10,count)||count<0||count>256||!field(r,c,list+0x18,head)||!field(r,c,list+0x20,last))return reject(p,"Stretch_MMacroCommand_list_profile");
  std::vector<uintptr_t>seen;uintptr_t previous=0;
  while(head){if(seen.size()>=(size_t)count)return reject(p,"Stretch_macro_count_mismatch");for(auto x:seen)if(x==head)return reject(p,"Stretch_macro_node_cycle");seen.push_back(head);uintptr_t next=0,command=0;if(!field(r,c,head,next)||!field(r,c,head+8,command)||!visit(p,r,c,command,image,depth+1))return false;previous=head;head=next;}
  return seen.size()==(size_t)count&&(count?last==previous:last==0)?true:reject(p,"Stretch_macro_tail_mismatch");
 }
 if(vt!=image+0x61d2110)return reject(p,"Stretch_factory_queued_unsupported_native_command");
 // Pinned MSizeCommand primary; unknown classes never get payload dereferences.
 unsigned char bytes[0x60];if(!get(r,c,object,bytes,sizeof(bytes)))return reject(p,"Stretch_size_command_payload_unreadable");
 Command q;q.object=object;memcpy(&q.flags,bytes+0x20,2);memcpy(&q.value.start,bytes+0x28,8);memcpy(&q.value.length,bytes+0x30,8);memcpy(&q.value.offset,bytes+0x38,8);memcpy(&q.value.factor,bytes+0x40,8);memcpy(&q.target,bytes+0x50,8);memcpy(&q.owner,bytes+0x58,8);
 if(!(q.flags&1)||(q.flags&~0x1f)||!(q.flags&0x1e))return reject(p,"Stretch_size_command_flags_unassessed");
 Target*t=nullptr;for(auto&x:p.targets)if(x.object==q.target)t=&x;if(!t||t->owner!=q.owner)return reject(p,"Stretch_command_target_or_owner_not_in_explicit_frame");
 if(((q.flags&2)&&!std::isfinite(q.value.start))||((q.flags&4)&&(!std::isfinite(q.value.length)||q.value.length<0))||((q.flags&8)&&!std::isfinite(q.value.offset))||((q.flags&16)&&!std::isfinite(q.value.factor)))return reject(p,"Stretch_command_nonfinite_active_payload");
 if(q.flags&2)t->accepted.start=q.value.start;if(q.flags&4)t->accepted.length=q.value.length;if(q.flags&8)t->accepted.offset=q.value.offset;if(q.flags&16)t->accepted.factor=q.value.factor;
 p.commands.push_back(q);return true;
}
static Plan decode(Read r,void*c,uintptr_t macro,uintptr_t image,const std::vector<Target>&before){
 Plan p;p.targets=before;unsigned parts=0;for(size_t i=0;i<p.targets.size();++i){auto&t=p.targets[i];t.accepted=t.before;parts+=t.part;if(!t.object||!t.owner){reject(p,"Stretch_explicit_target_identity_required");return p;}for(size_t j=0;j<i;++j)if(p.targets[j].object==t.object){reject(p,"Stretch_duplicate_before_target");return p;}}
 if(parts!=1||p.targets.size()<2||p.targets.size()>65){reject(p,"Stretch_one_Part_and_1_to_64_children_required");return p;}
 if(!visit(p,r,c,macro,image,0))return p;
 for(auto&t:p.targets){bool changed=!same(t.before,t.accepted);if(t.part)p.partChanged|=changed;else p.musicChanged|=!bits(t.before.start,t.accepted.start)||!bits(t.before.length,t.accepted.length);}
 if(!p.partChanged||!p.musicChanged){reject(p,"Stretch_requires_actual_child_timing_and_Part_change");return p;}p.complete=true;return p;
}
static bool matches(const Plan&p,const std::vector<Target>&after){if(!p.complete||p.targets.size()!=after.size())return false;for(auto&t:p.targets){const Target*a=nullptr;for(auto&x:after)if(x.object==t.object){if(a)return false;a=&x;}if(!a||a->owner!=t.owner||a->part!=t.part||!same(t.accepted,a->before))return false;}return true;}
}
#endif
