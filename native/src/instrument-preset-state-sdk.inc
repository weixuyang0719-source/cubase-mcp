#pragma once
#include "instrument-preset-state-core.hpp"
// Existing formal instrument_state_reader::NativeOps performs the exact standard IID QIs.
// This adapter owns no permanent interfaces; callers must hold them for this one request.
// Called only with verified IComponent / IEditController pointers on host UI thread.
namespace instrument_preset_state {
struct SdkStateCalls {
 BridgeUnknown*component=nullptr,*controller=nullptr;
 // Keep the actual tresult separate from the stream validation outcome.
 struct RawResult { int value = 0; bool returned = false; };
 static int streamCall(BridgeUnknown*receiver,int sdkSlot,const Bytes&bytes,RawResult*raw=nullptr){
  if(raw)*raw={};
  if(!receiver||bytes.size()>16*1024*1024)return -1;
  auto*s=new StripStateStream;struct ReleaseStream{StripStateStream*p;~ReleaseStream(){p->release();}}release{s};s->bytes=bytes;s->writable=false;s->position=0;
  // One distinct stream for every call: setState consumption must never leave the
  // subsequent setComponentState stream at EOF. Present empty Cont is still called.
  auto result=slot<Result(*)(void*,void*)>(receiver,sdkSlot)(receiver,s);
  if(raw)*raw={int(result),true};
  bool clean=!s->failed&&s->refs==1;return clean?(int)result:-1;
 }
 int setComponent(const Bytes&b,RawResult*raw=nullptr){return streamCall(component,12,b,raw);}
 int setControllerComponent(const Bytes&b,RawResult*raw=nullptr){return streamCall(controller,5,b,raw);}
 int setController(const Bytes&b,RawResult*raw=nullptr){return streamCall(controller,6,b,raw);}
};
}
