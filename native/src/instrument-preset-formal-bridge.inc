#pragma once
#include "instrument-preset-state-sdk.inc"
#include <functional>
// Include after instrument-state-return-operation.inc. No raw-object address public API.
// Existing formal Instrument session supplies read/current target closures and verified
// selection-service NativePluginUID; it remains alive for the complete synchronous call.
namespace instrument_preset_state {
static bool formalProcessorFuid(const NativePluginUID&uid,std::string&out){
 char text[33]{};instrumentLoadUidText(uid,text,33);
 if(!validFuid(text))return false;NativePluginUID roundtrip{};
 if(!parsePluginCID(text,&roundtrip)||!pluginUIDEqual(uid,roundtrip))return false;
 // Source proof: official funknown.cpp COM_COMPATIBLE toString/fromString and
 // fplatform.h _WIN32 BYTEORDER little-endian; existing helpers use exactly
 // [3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15], NOT direct hex->raw.
 out=text;return true;
}
struct FormalSessionOps:SdkStateCalls {
 std::function<bool()>guard;
 std::function<bool(instrument_state_reader::Snapshot&)>read;
 Identity identity;
 // Deploy 28: -1 = decide at the first read, 0 = serialized controller state required, 1 = component-only
 // (IEditController::getState cleanly kNotImplemented, no bytes written). Every later read must agree.
 int componentOnlyMode=-1;
 bool current(){return guard&&guard();}
 bool capture(Frame&out){
  instrument_state_reader::Snapshot s;
  if(!current()||!read||!read(s)||!s.complete||!s.state.componentComplete||!current())return false;
  const int absent=!s.state.controllerComplete&&s.controllerOptionalUnsupported?1:s.state.controllerComplete&&!s.controllerOptionalUnsupported?0:-1;
  if(absent<0||(componentOnlyMode>=0&&absent!=componentOnlyMode))return false;
  componentOnlyMode=absent;
  out.identity=identity;out.identity.component=s.component;out.identity.controller=s.controller;
  // Require the same verified official interfaces which this request acquired for
  // all setters. Merely exposing a controllerAccess pointer is not enough.
  if(s.component!=(uintptr_t)component||s.controller!=(uintptr_t)controller)return false;
  out.state={s.state.component,absent?Bytes{}:s.state.controller,true};return true;
 }
};
}
