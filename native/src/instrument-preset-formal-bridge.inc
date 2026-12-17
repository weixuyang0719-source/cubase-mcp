#pragma once
#include "instrument-preset-state-sdk.inc"
#include <functional>
#include <chrono>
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
struct SynthWindowTiming {
 using Clock=std::chrono::steady_clock;
 using Us=long long;
 Clock::time_point start=Clock::now();
 unsigned checks=0,reads=0;
 Us selectionUs=0,receiverUs=0;
 Us routeUs=0,deviceUs=0,registryUs=0,historyUs=0,mixerUs=0,transportUs=0;
 Us ownerUs=0,readUs=0,initUs=0,procUs=0,controllerCompUs=0,controllerUs=0,dirtyUs=0,refreshUs=0;
 static Us elapsed(Clock::time_point begin){
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-begin).count();
 }
 template<class Fn>static auto timed(Us& acc,Fn&& fn){
  auto at=Clock::now();auto result=fn();acc+=elapsed(at);return result;
 }
 void emitTiming(FILE*f)const{
  fprintf(f,"\"synth_timing_us\":{\"setup\":%lld,\"owner_checks\":%u,\"owner_total\":%lld,"
    "\"route\":%lld,\"device\":%lld,\"selection\":%lld,\"receiver\":%lld,\"registry\":%lld,\"history\":%lld,\"mixer\":%lld,\"transport\":%lld,"
    "\"state_reads\":%u,\"read_without_owner\":%lld,\"set_processor\":%lld,\"set_controller_component\":%lld,"
    "\"set_controller\":%lld,\"set_dirty_inclusive\":%lld,\"refresh_inclusive\":%lld,\"until_reply\":%lld},",
    initUs,checks,ownerUs,routeUs,deviceUs,selectionUs,receiverUs,registryUs,historyUs,mixerUs,transportUs,reads,readUs,
    procUs,controllerCompUs,controllerUs,dirtyUs,refreshUs,elapsed(start));
 }
};
struct FormalSessionOps:SdkStateCalls {
 SynthWindowTiming meter;
 int setComponent(const Bytes& b,RawResult* raw=nullptr){
  return meter.timed(meter.procUs,[&]{return SdkStateCalls::setComponent(b,raw);});
 }
 int setControllerComponent(const Bytes& b,RawResult* raw=nullptr){
  return meter.timed(meter.controllerCompUs,[&]{return SdkStateCalls::setControllerComponent(b,raw);});
 }
 int setController(const Bytes& b,RawResult* raw=nullptr){
  return meter.timed(meter.controllerUs,[&]{return SdkStateCalls::setController(b,raw);});
 }
 std::function<bool()>guard;
 std::function<bool(instrument_state_reader::Snapshot&)>read;
 Identity identity;
 // Deploy 28: -1 = decide at the first read, 0 = serialized controller state required, 1 = component-only
 // (IEditController::getState cleanly kNotImplemented, no bytes written). Every later read must agree.
 int componentOnlyMode=-1;
 bool current(){return guard&&guard();}
 bool capture(Frame&out){
  instrument_state_reader::Snapshot s;
  // readPair / doubleCapture own the checks before each capture and
  // after its interface releases. read(s) separately checks currentOwner
  // before the official QI and after the last bus read. No extra guard
  // between two adjacent checks, no host state carried to a later call.
  if(!guard||!read||!read(s)||!s.complete||!s.state.componentComplete)return false;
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
