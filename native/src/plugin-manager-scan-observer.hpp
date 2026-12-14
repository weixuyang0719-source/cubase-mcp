#pragma once
#include <cstdint>
namespace plugin_manager_scan {
// Explicit native ABI: dtor, start(), finish(int,int,int), listChanged(), stateChanged().
// No IUnknown layout and no fabricated retain/release slots.
struct Observer {
 struct VTable {void(*destroy)(Observer*,unsigned);void(*start)(Observer*);void(*finish)(Observer*,int32_t,int32_t,int32_t);void(*list)(Observer*);void(*state)(Observer*);};
 const VTable*vt; unsigned starts=0,finishes=0,lists=0,states=0,violations=0;int32_t deltas[3]{};bool alive=true;
 static void destroy(Observer*s,unsigned){++s->violations;}
 static void start(Observer*s){if(!s->alive||s->starts||s->finishes)++s->violations;++s->starts;}
 static void finish(Observer*s,int32_t a,int32_t b,int32_t c){if(!s->alive||s->starts!=1||s->finishes)++s->violations;++s->finishes;s->deltas[0]=a;s->deltas[1]=b;s->deltas[2]=c;}
 static void list(Observer*s){if(!s->alive)++s->violations;++s->lists;}
 static void state(Observer*s){if(!s->alive)++s->violations;++s->states;}
 Observer():vt(table()){} static const VTable*table(){static const VTable t={destroy,start,finish,list,state};return &t;}
 bool complete()const{return starts==1&&finishes==1&&lists>=1&&!violations;}
};
static_assert(sizeof(void*)==8,"Pinned Win64 ABI only");
struct View {uintptr_t manager=0,begin=0,end=0,capacity=0,progress=0;uint32_t dispatchDepth=0;};
// The manager owns a virtual-base signal at +68. Dispatch's +a8 is the SAME
// collection: dispatcher loads begin from rcx-30 => manager+78, end from +80.
template<class Read>bool view(uintptr_t base,uintptr_t owner,Read read,View&v){
 uintptr_t ov=0,mv=0,add=0,remove=0,scan=0;
 if(!read(owner,&ov,8)||ov!=base+0x60e51b8||!read(owner+0x60,&v.manager,8)||v.manager!=base+0x7738040||!read(v.manager,&mv,8)||mv!=base+0x60e2730)return false;
 if(!read(mv+0x78,&add,8)||add!=base+0x2888090||!read(mv+0x80,&remove,8)||remove!=base+0x28880a0||!read(mv+0x60,&scan,8)||scan!=base+0x2887e80)return false;
 if(!read(v.manager+0x78,&v.begin,8)||!read(v.manager+0x80,&v.end,8)||!read(v.manager+0x88,&v.capacity,8)||!read(v.manager+0x94,&v.dispatchDepth,4)||!read(owner+0x88,&v.progress,8))return false;
 return v.begin<=v.end&&v.end<=v.capacity&&(v.end-v.begin)%16==0&&(v.capacity-v.begin)%16==0&&v.capacity-v.begin<=16*4096;
}
template<class Read>bool membership(const View&v,uintptr_t observer,Read read,bool&present){present=false;for(auto p=v.begin;p<v.end;p+=16){uintptr_t x=0;uint8_t tombstone=0;if(!read(p,&x,8)||!read(p+8,&tombstone,1))return false;if(x==observer&&!tombstone)present=true;}return true;}
// Caller keeps observer storage alive even if detach verification fails.
// This runner is deliberately not a public native action yet: profile pins,
// formal binding, no-replay lease and output plumbing belong to its adapter.
struct Outcome {bool attempted=false,returned=false,attached=false,detached=false,complete=false;};
template<class Attach,class Action,class Detach>Outcome run(Observer&o,Attach attach,Action action,Detach detach){
 Outcome r;r.attached=attach(&o);if(!r.attached)return r;
 r.attempted=true;r.returned=action();r.detached=detach(&o);
 r.complete=r.returned&&r.detached&&o.complete();if(r.detached)o.alive=false;return r;
}
}
