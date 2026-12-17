#pragma once
#include <cstdint>
#include <string>
// Official IComponentHandler2 : FUnknown, setDirty(TBool) is slot 3.
// Windows COM-compatible INLINE_UID; never infer this interface from a component.
namespace instrument_preset_dirty {
static const unsigned char unknownID[16]={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
static const unsigned char handlerID[16]={0xa3,0xbe,0xa0,0x93,0xd0,0x0b,0xdb,0x45,0x8e,0x89,0x0b,0x0c,0xc1,0xe4,0x6a,0xc6};
static const unsigned char handler2ID[16]={0xb3,0xb4,0x40,0xf0,0x60,0xa3,0xec,0x45,0xab,0xcd,0xc0,0x45,0xb4,0xd5,0xa2,0xcc};
// The same official interface returned by query(handlerID) above setDirty.
// Only value and title invalidation. No component reload, I/O change,
// parameter gestures, automation, selection, or state resubmission.
struct ValueHandler:BridgeUnknown{
 virtual int32_t beginEdit(uint32_t)=0;
 virtual int32_t performEdit(uint32_t,double)=0;
 virtual int32_t endEdit(uint32_t)=0;
 virtual int32_t restartComponent(int32_t)=0;
};
constexpr int32_t presetChangeFlags=(1<<2)|(1<<4); // kParamValuesChanged | kParamTitlesChanged
struct Handler2:BridgeUnknown{virtual int32_t setDirty(uint8_t state)=0;};
struct Lease {
 BridgeUnknown*handler=nullptr;Handler2*extended=nullptr;BridgeUnknown*deviceIdentity=nullptr;
 Lease()=default;Lease(const Lease&)=delete;Lease&operator=(const Lease&)=delete;
 ~Lease(){if(extended)extended->release();if(handler)handler->release();if(deviceIdentity)deviceIdentity->release();}
};
struct Observation{bool qualified=false,called=false,accepted=false,unknown=false;int32_t result=-1;std::string error;};
// A failed QI output has no ownership guarantee: do not use or release it.
inline BridgeUnknown*query(BridgeUnknown*p,const unsigned char*i){void*out=nullptr;if(!p||p->query(i,&out)!=0||!out)return nullptr;return static_cast<BridgeUnknown*>(out);}
template<class Current>Observation acquire(BridgeUnknown*device,Current&&current,Lease&lease){
 Observation z;
 try{
  if(!current()){z.error="dirty_probe_owner_changed";return z;}
  lease.deviceIdentity=query(device,unknownID);if(!lease.deviceIdentity||!current()){z.error="dirty_device_standard_identity_unavailable";return z;}
  lease.handler=query(device,handlerID);if(!lease.handler||!current()){z.error="formal_device_IComponentHandler_unavailable";return z;}
  auto*identity=query(lease.handler,unknownID);bool match=identity&&identity==lease.deviceIdentity;if(identity)identity->release();
  if(!match||!current()){z.error="handler_standard_owner_identity_mismatch";return z;}
  lease.extended=static_cast<Handler2*>(query(lease.handler,handler2ID));if(!lease.extended||!current()){z.error="formal_host_IComponentHandler2_unavailable";return z;}
  identity=query(lease.extended,unknownID);match=identity&&identity==lease.deviceIdentity;if(identity)identity->release();
  if(!match||!current()){z.error="handler2_standard_owner_identity_mismatch";return z;}
  z.qualified=true;
 }catch(...){z.error="dirty_interface_probe_exception_no_notification";}
 return z;
}
template<class Current>Observation invalidateValues(Lease&lease,Current&&current){
 Observation z;z.qualified=lease.extended&&lease.deviceIdentity&&lease.handler;
 if(!z.qualified||!current()){z.error="current_owner_unavailable_no_refresh";return z;}
 z.called=true;
 try{
    z.result=static_cast<ValueHandler*>(lease.handler)->restartComponent(presetChangeFlags);
    z.accepted=z.result==0;
    if(!z.accepted)z.error="parameter_invalidation_declined_no_retry";
 }catch(...){z.unknown=true;z.error="parameter_invalidation_exception_no_retry";return z;}
 if(!current()){z.accepted=false;z.unknown=true;z.error="owner_changed_after_parameter_invalidation";}
 return z;
}
template<class Current>Observation notify(Lease&lease,Current&&current){
 Observation z;z.qualified=lease.extended&&lease.deviceIdentity&&lease.handler;
 if(!z.qualified||!current()){z.error="qualified_current_host_handler_required_no_dirty_call";return z;}
 z.called=true;
 try{z.result=lease.extended->setDirty(uint8_t{1});z.accepted=z.result==0;if(!z.accepted)z.error="host_setDirty_rejected_state_not_replayed";}
 catch(...){z.unknown=true;z.error="host_setDirty_exception_no_retry";return z;}
 if(!current()){z.accepted=false;z.unknown=true;z.error="owner_changed_after_host_setDirty_no_retry";}
 return z;
}
}
