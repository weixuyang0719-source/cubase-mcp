#pragma once
#include <functional>
// Include after existing StripSdkStateBlob / bounded stream and formal Instrument core.
#include "instrument-state-reader-core.hpp"
namespace instrument_state_reader {
struct NativeOps {
 BridgeUnknown*component=nullptr,*controller=nullptr;std::function<bool()>ownerCurrent;
 explicit NativeOps(std::function<bool()>current):ownerCurrent(std::move(current)){}
 NativeOps(const NativeOps&)=delete;NativeOps&operator=(const NativeOps&)=delete;
 ~NativeOps(){releaseInterfaces();}
 bool acquireOfficial(const Roles&r,uintptr_t&c,uintptr_t&e){
  static const unsigned char componentIID[16]={0x31,0xff,0x31,0xe8,0xd5,0xf2,1,0x43,0x92,0x8e,0xbb,0xee,0x25,0x69,0x78,2};
  static const unsigned char editIID[16]={0xe3,0xbb,0xd7,0xdc,0x42,0x77,0x8d,0x44,0xa8,0x74,0xaa,0xcc,0x97,0x9c,0x75,0x9e};
  void*p=nullptr;auto rc=((BridgeUnknown*)r.componentBorrowed)->query(componentIID,&p);if(rc!=OK||!p)return false;component=(BridgeUnknown*)p;
  p=nullptr;rc=((BridgeUnknown*)r.controllerBorrowed)->query(editIID,&p);if(rc!=OK||!p)return false;controller=(BridgeUnknown*)p;c=(uintptr_t)component;e=(uintptr_t)controller;return true;
 }
 bool controllerUnsupportedClean=false;
 StripSdkStateBlob captureState(){
  controllerUnsupportedClean=false;auto out=captureStripSdkState(component,nullptr,true,false);
  auto*stream=new StripStateStream;out.controllerResult=slot<Result(*)(void*,void*)>(controller,7)(controller,stream);
  bool clean=!stream->failed&&stream->refs==1;
  out.controllerComplete=out.controllerResult==OK&&clean;
  controllerUnsupportedClean=out.controllerResult==static_cast<Result>(0x80004001u)&&clean&&stream->bytes.empty()&&stream->position==0;
  if(out.controllerComplete)out.controller=std::move(stream->bytes);stream->release();return out;
 }
 int busCount(int media,int direction){return slot<int32_t(*)(void*,int32_t,int32_t)>(component,7)(component,media,direction);}
 bool busInfo(int media,int direction,int index,BusInfo&info){return slot<Result(*)(void*,int32_t,int32_t,int32_t,BusInfo*)>(component,8)(component,media,direction,index,&info)==OK;}
 // Logical plugin input->output bus relation only. Not a host Mixer return identity.
 Result routingInfo(RoutingInfo&input,RoutingInfo&output){return slot<Result(*)(void*,RoutingInfo*,RoutingInfo*)>(component,9)(component,&input,&output);}
 bool currentOwner(){return ownerCurrent&&ownerCurrent();}
 void releaseInterfaces(){if(controller)controller->release();if(component)component->release();controller=component=nullptr;}
};
}
