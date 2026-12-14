#pragma once
#include "delete-order-native-pins.inc"
#include <vector>
#include "delete-order-transaction-core.hpp"
// Formal command only: no native event storage/list links are written here.
static BridgeUnknown*deleteOrderPrimary(BridgeUnknown*v,const unsigned char*h){UID id;memcpy(id,h+0x7794438,16);BridgeUnknown*p=nullptr;if(v->query(id,(void**)&p)!=OK){if(p)p->release();return nullptr;}return p;}
static bool stageDeleteNativeBulk(BridgeUnknown*edit,BridgeUnknown*context,const std::vector<BridgeUnknown*>&events,const unsigned char*h){
 if(events.empty()||!deleteOrderBinary(h)||!existingDeleteBinary(h)||!midiNoteTimeEditModeZero(edit,h))return false;
 auto probe=probeMidiTimeContext(context,h);if(probe.error||!probe.owner_id)return false;auto cp=deleteOrderPrimary(context,h),ep=deleteOrderPrimary(edit,h);std::vector<BridgeUnknown*>primaries;
 auto done=[&]{for(auto v:primaries)v->release();if(cp)cp->release();if(ep)ep->release();};
 if(!cp||!ep||(uintptr_t)cp!=probe.primary_id||(uintptr_t)ep+0x10!=(uintptr_t)edit){done();return false;}
 try{primaries.reserve(events.size());}catch(const std::bad_alloc&){done();return false;}catch(const std::length_error&){done();return false;}
 for(auto g:events){auto n=deleteOrderPrimary(g,h);if(!n){done();return false;}primaries.push_back(n);}
 using Init=void*(*)(void*,int,int);using Append=bool(*)(void*,void*);using Destroy=void(*)(void*);using Alloc=void*(*)(size_t);using Ctor=void*(*)(void*,void*,void*,bool);using Queue=void(*)(void*,void*);
 alignas(16) unsigned char list[0x28]={};((Init)(h+0x45509f0))(list,(int)events.size(),-1);uint16_t listMode=0;memcpy(&listMode,list+0x14,2);bool okay=listMode==0;
 for(auto n:primaries)if(okay&&!((Append)(h+0x4550e00))(list,n)){okay=false;break;}
 void*memory=nullptr,*command=nullptr;if(okay){memory=((Alloc)(h+0x4ccb324))(0x58);if(memory)command=((Ctor)(h+0x316ee10))(memory,list,(void*)probe.owner_id,true);}
 ((Destroy)(h+0x4550bd0))(list);
 uintptr_t vt=0,owner=0;uint16_t flags=0,copyMode=99;if(command){memcpy(&vt,command,8);memcpy(&owner,(char*)command+0x50,8);memcpy(&flags,(char*)command+0x20,2);memcpy(&copyMode,(char*)command+0x3c,2);}
 okay=okay&&command==memory&&command&&vt==(uintptr_t)h+0x61d1758&&owner==probe.owner_id&&(flags&1)&&copyMode==0&&midiNoteTimeEditModeZero(edit,h);
 if(!okay){if(command)((BridgeUnknown*)command)->release();done();return false;}
 ((Queue)(h+0x3183740))(ep,command);done();return true;
}
// Same objects, one bulk remove followed by Add of every survivor, all still mode0 queued.
// Add receives one extra event reference, transferred on success exactly like factory Add.
static bool stageDeleteOrderPreserving(BridgeUnknown*edit,BridgeUnknown*context,const std::vector<BridgeUnknown*>&all,const ExistingDeleteRequest&r,const unsigned char*h){
 struct Backend{BridgeUnknown*edit,*context;const std::vector<BridgeUnknown*>&all;const ExistingDeleteRequest&r;const unsigned char*h;
 bool removeWhole(){return stageDeleteNativeBulk(edit,context,all,h);}int size(){return(int)all.size();}bool target(int i){return existingDeleteContains(r,(uintptr_t)all[i]);}
 bool addSurvivor(int i){using Add=Result(*)(void*,void*,void*);auto g=all[i];g->addRef();if(slot<Add>(edit,5)(edit,context,g)!=OK){g->release();return false;}return true;}
 } backend{edit,context,all,r,h};return runDeleteOrderStage(backend);
}
template<class Frame>static bool acquireDeleteOrderWholePart(const MidiCensusFind&find,const Frame&before,std::vector<BridgeUnknown*>&out){using It=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<It>(find.event,28)(find.event);if(!it)return false;bool okay=true;int i=0;
 while(!slot<End>(it,4)(it)){if(i>=before.native.all.read.count){okay=false;break;}auto child=slot<Next>(it,3)(it);BridgeUnknown*g=nullptr;if(!child||child->query(genericEventID,(void**)&g)!=OK||!g){if(g)g->release();okay=false;break;}out.push_back(g);if((uintptr_t)g!=before.native.all.read.rows[i++].eventId){okay=false;break;}}
 it->release();return okay&&i==before.native.all.read.count;
}
