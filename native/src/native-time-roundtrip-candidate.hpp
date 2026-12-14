#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
// Include after same probe/QI and corrected-time-snapshot-readonly.hpp. Called on host GUI thread.
enum class NativeTimeInput { Seconds, AbsoluteNative, PartLocalNative };
struct NativeTimeRoundtrip {bool available=false,called=false,firstPositionUnchanged=false,fastMode=false;double request=0,native=0,seconds=0,secondNative=0;float fastBpm=0;double contextOriginNative=0,contextLocalNative=0;const char*error="not_queried";};
using NativeTimeCall=double(*)(void*,double);
#include "native-time-roundtrip-binary-pins.inc"
// A capture-local qualification of immutable mapping code only. Live context,
// provider, tempo mode and values are always read again by each query below.
// No instance may outlive its frame or be reused across requests/phases.
struct NativeTimeReadProfile {
 void* readerContext=nullptr;TimeSnapshotRead reader=nullptr;uintptr_t host=0;
 bool checked=false,available=false;
 bool qualify(void*rc,TimeSnapshotRead rd,uintptr_t h){
  if(!checked){readerContext=rc;reader=rd;host=h;available=rd&&h&&nativeTimeRoundtripBinary(rc,rd,h);checked=true;}
  return rc==readerContext&&rd==reader&&h==host&&available;
 }
 bool revalidate()const{return !checked||(available&&nativeTimeRoundtripBinary(readerContext,reader,host));}
};
// Injectable call seams only for private TU; production must use the verified native function pointer.
struct NativeTimeQueryCalls {NativeTimeCall fromScalar=nullptr,toScalar=nullptr;void*(*firstEvent)(void*,int32_t)=nullptr;};
static NativeTimeRoundtrip queryVerifiedNativeTimeRoundtrip(void*rc,TimeSnapshotRead rd,uintptr_t primary,uintptr_t host,size_t imageSize,double seconds,NativeTimeQueryCalls calls,NativeTimeInput input=NativeTimeInput::Seconds,NativeTimeReadProfile*profile=nullptr){
 NativeTimeRoundtrip o;o.request=seconds;if(!std::isfinite(seconds)){o.error="nonfinite_input_coordinate";return o;}
 if(!(profile?profile->qualify(rc,rd,host):nativeTimeRoundtripBinary(rc,rd,host))){o.error="unsupported_native_mapping_binary";return o;}
 auto s=readCorrectedTimeSnapshot(rc,rd,primary,host,imageSize);if(!s.legacy.available||!s.origin.observed||s.legacy.descriptor58.kind!=0||!s.descriptor58Payload8.observed){o.error="fresh_typed_time_context_required";return o;}
 if(s.origin.descriptor88.kind!=s.legacy.descriptor58.kind||s.origin.descriptor88.payload8!=s.legacy.descriptor58.payload8||s.origin.descriptor88.payload16!=s.legacy.descriptor58.payload16){o.error="origin_descriptor_conversion_unassessed";return o;}o.contextOriginNative=s.origin.coordinate;
 uintptr_t map=(uintptr_t)s.legacy.descriptor58.payload8,vt=0,fwd=0,back=0;
 if(map<0x1a8||!rd(rc,map,&vt,8)||vt!=host+0x61dd1d0||!rd(rc,vt+0x28,&fwd,8)||fwd!=host+0x31dc430||!rd(rc,vt+0x30,&back,8)||back!=host+0x31dc850){o.error="mapping_interface_profile_mismatch";return o;}
 uintptr_t owner=map-0x1a8,ov=0,collection=0,cv=0,firstFn=0;
 if(!rd(rc,owner,&ov,8)||ov!=host+0x61dcb80||!rd(rc,owner+0x58,&collection,8)||!collection||!rd(rc,collection,&cv,8)||cv!=host+0x61dd658||!rd(rc,cv+0xe0,&firstFn,8)||firstFn!=host+0x3168af0){o.error="tempo_owner_collection_profile_mismatch";return o;}
 unsigned char flag=0;if(!rd(rc,map+0x14,&flag,1)||!rd(rc,map+0x10,&o.fastBpm,4)){o.error="mapping_mode_unreadable";return o;}o.fastMode=flag!=0;
 if(!calls.firstEvent||!calls.fromScalar||!calls.toScalar){o.error="query_dispatch_unavailable";return o;}
 // Collection index getter uses native read locking; result borrowed under retained owner/context.
 void*first=calls.firstEvent((void*)collection,0);uintptr_t fv=0;double firstBefore=0;
 if(!first||!rd(rc,(uintptr_t)first,&fv,8)||fv!=host+0x61dc6a0||!rd(rc,(uintptr_t)first+0x58,&firstBefore,8)||firstBefore!=0){o.error="first_tempo_position_not_zero_or_unavailable";return o;}
 // Prevent unknown duration auxiliary provider; descriptor+88 conversion is handled separately.
 if(!s.legacy.providerAbsent){o.error="auxiliary_quantizer_unassessed";return o;}
 double absoluteInput=seconds;
 if(input==NativeTimeInput::PartLocalNative)absoluteInput=seconds+o.contextOriginNative;
 if(!std::isfinite(absoluteInput)){o.error="native_origin_addition_overflow";return o;}
 o.called=true;
 o.native=input==NativeTimeInput::Seconds?calls.fromScalar((void*)map,seconds):absoluteInput;
 o.contextLocalNative=o.native-o.contextOriginNative;
 o.seconds=calls.toScalar((void*)map,o.native);
 o.secondNative=calls.fromScalar((void*)map,o.seconds);
 double firstAfter=0;o.firstPositionUnchanged=rd(rc,(uintptr_t)first+0x58,&firstAfter,8)&&firstAfter==firstBefore;
 if(!o.firstPositionUnchanged){o.error="tempo_first_position_changed";return o;}
 if(!std::isfinite(o.native)||!std::isfinite(o.seconds)||!std::isfinite(o.secondNative)){o.error="nonfinite_native_conversion";return o;}
 o.available=true;o.error=nullptr;return o;
}
// Native bindings are NOT an arbitrary caller-provided ABI: wrapper first checks actual PE hash/signatures,
// map/table addresses and GUI-thread identity. No setter/history command is submitted.
static NativeTimeQueryCalls nativeTimeVerifiedCalls(uintptr_t host){NativeTimeQueryCalls c;c.fromScalar=reinterpret_cast<NativeTimeCall>(host+0x31dc430);c.toScalar=reinterpret_cast<NativeTimeCall>(host+0x31dc850);c.firstEvent=reinterpret_cast<void*(*)(void*,int32_t)>(host+0x3168af0);return c;}
// One synchronous, retained-context read capture. No result survives a write or
// capture boundary; callers must revalidate before admitting the full frame.
// Native endpoint conversions remain repeated per coordinate. Only context
// qualification and its zero-coordinate guard move to the capture bracket.
struct NativeTimeContextReadScope {
 size_t imageSize=0;void*readerContext=nullptr;TimeSnapshotRead reader=nullptr;
 uintptr_t primary=0,host=0;NativeTimeQueryCalls calls{};NativeTimeReadProfile*profile=nullptr;
 bool checked=false,available=false;CorrectedTimeSnapshot snapshot;NativeTimeRoundtrip guard;
 const char*error="not_qualified";
 explicit NativeTimeContextReadScope(size_t size):imageSize(size){}
 static bool descriptorSame(const TimeRawDescriptor&a,const TimeRawDescriptor&b){return a.kind==b.kind&&a.payload8==b.payload8&&a.payload16==b.payload16;}
 static bool sameContext(const CorrectedTimeSnapshot&a,const CorrectedTimeSnapshot&b){return a.legacy.available&&b.legacy.available&&a.origin.observed&&b.origin.observed&&a.legacy.primary==b.legacy.primary&&a.legacy.provider==b.legacy.provider&&a.legacy.providerAbsent==b.legacy.providerAbsent&&descriptorSame(a.legacy.descriptor58,b.legacy.descriptor58)&&descriptorSame(a.origin.descriptor88,b.origin.descriptor88)&& compat_pins::compare(&a.origin.coordinate,&b.origin.coordinate,sizeof(double))==0;}
 bool qualify(void*rc,TimeSnapshotRead rd,uintptr_t p,uintptr_t h,NativeTimeQueryCalls dispatch,NativeTimeReadProfile*codeProfile){
  if(checked)return available&&rc==readerContext&&rd==reader&&p==primary&&h==host&&dispatch.fromScalar==calls.fromScalar&&dispatch.toScalar==calls.toScalar&&dispatch.firstEvent==calls.firstEvent&&codeProfile==profile;
  checked=true;readerContext=rc;reader=rd;primary=p;host=h;calls=dispatch;profile=codeProfile;
  guard=queryVerifiedNativeTimeRoundtrip(rc,rd,p,h,imageSize,0.0,calls,NativeTimeInput::Seconds,profile);
  if(!guard.available){error=guard.error;return false;}
  snapshot=readCorrectedTimeSnapshot(rc,rd,p,h,imageSize);
  available=snapshot.legacy.available&&snapshot.origin.observed&&snapshot.origin.coordinate==guard.contextOriginNative&&snapshot.legacy.descriptor58.kind==0&&snapshot.descriptor58Payload8.observed&&snapshot.legacy.providerAbsent&&descriptorSame(snapshot.legacy.descriptor58,snapshot.origin.descriptor88);
  error=available?nullptr:"retained_context_changed_before_inverse";return available;
 }
 NativeTimeRoundtrip query(double seconds)const{
  NativeTimeRoundtrip out;out.request=seconds;if(!available){out.error=error;return out;}if(!std::isfinite(seconds)){out.error="nonfinite_input_coordinate";return out;}
  out.contextOriginNative=snapshot.origin.coordinate;out.fastMode=guard.fastMode;out.fastBpm=guard.fastBpm;
  auto*map=(void*)(uintptr_t)snapshot.legacy.descriptor58.payload8;out.called=true;
  out.native=calls.fromScalar(map,seconds);out.contextLocalNative=out.native-out.contextOriginNative;out.seconds=calls.toScalar(map,out.native);out.secondNative=calls.fromScalar(map,out.seconds);
  // This fact is provisional until revalidate() closes the owning capture.
  out.firstPositionUnchanged=true;
  if(!std::isfinite(out.native)||!std::isfinite(out.seconds)||!std::isfinite(out.secondNative)){out.error="nonfinite_native_conversion";return out;}
  out.available=true;out.error=nullptr;return out;
 }
 // Build 53 (A5): the same retained-context conversion for NATIVE input (absolute or Part-local), exactly as
 // queryVerifiedNativeTimeRoundtrip computes it after its checks: native = input (+ origin for Part-local), then
 // toScalar / fromScalar on the qualified map. Provisional until revalidate() closes the capture.
 NativeTimeRoundtrip queryNative(double value,NativeTimeInput input)const{
  if(input==NativeTimeInput::Seconds)return query(value);
  NativeTimeRoundtrip out;out.request=value;if(!available){out.error=error;return out;}if(!std::isfinite(value)){out.error="nonfinite_input_coordinate";return out;}
  out.contextOriginNative=snapshot.origin.coordinate;out.fastMode=guard.fastMode;out.fastBpm=guard.fastBpm;
  const double absoluteInput=input==NativeTimeInput::PartLocalNative?value+out.contextOriginNative:value;
  if(!std::isfinite(absoluteInput)){out.error="native_origin_addition_overflow";return out;}
  auto*map=(void*)(uintptr_t)snapshot.legacy.descriptor58.payload8;out.called=true;
  out.native=absoluteInput;out.contextLocalNative=out.native-out.contextOriginNative;out.seconds=calls.toScalar(map,out.native);out.secondNative=calls.fromScalar(map,out.seconds);
  out.firstPositionUnchanged=true;
  if(!std::isfinite(out.seconds)||!std::isfinite(out.secondNative)){out.error="nonfinite_native_conversion";return out;}
  out.available=true;out.error=nullptr;return out;
 }
 bool revalidate(){
  if(!checked)return true;if(!available)return false;
  auto close=queryVerifiedNativeTimeRoundtrip(readerContext,reader,primary,host,imageSize,0.0,calls,NativeTimeInput::Seconds,profile);
  auto after=readCorrectedTimeSnapshot(readerContext,reader,primary,host,imageSize);
  bool stable=close.available&&close.firstPositionUnchanged&&close.fastMode==guard.fastMode&&close.fastBpm==guard.fastBpm&&close.contextOriginNative==guard.contextOriginNative&&sameContext(snapshot,after);
  if(!stable){available=false;error=close.error?close.error:"retained_time_context_changed_during_read_capture";}return stable;
 }
};
