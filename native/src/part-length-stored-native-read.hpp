#pragma once
#include <iterator>
#include "native-context-inverse-read.hpp"
#include "endpoint-native-addition.hpp"
#include "formal-endpoint-formula.hpp"
#include "endpoint-native-addition-pins.inc"
namespace part_length_stored_read {
inline bool descriptorEqual(const TimeRawDescriptor&a,const TimeRawDescriptor&b){return a.kind==b.kind&&a.payload8==b.payload8&&a.payload16==b.payload16;}
struct EventProof{int kind=0;bool startAvailable=false,endAvailable=false,durationAvailable=false;double storedStart=0,startReadLocal=0,startScalar=0,rowStart=0,formalStart=0,storedLength=0,endReadLocal=0,mappedEnd=0,rowDuration=0,formalDuration=0,formalEnd=0;TimeRawDescriptor child{},duration{};};
inline bool accept(const EventProof&p){using native_time_endpoint::bits;if(p.kind<MidiUnifiedNote||p.kind>MidiUnifiedSysex||!p.startAvailable||!std::isfinite(p.storedStart)||!std::isfinite(p.startScalar)||bits(p.startReadLocal)!=bits(p.storedStart)||bits(p.startScalar)!=bits(p.rowStart)||bits(p.formalStart)!=bits(p.rowStart))return false;if(p.kind!=MidiUnifiedNote)return true;
 auto addition=endpoint_native_addition::add(p.storedStart,p.storedLength);if(!addition.available||!p.endAvailable||!p.durationAvailable||!descriptorEqual(p.child,p.duration)||bits(p.endReadLocal)!=bits(addition.end))return false;
 return formal_endpoint_formula::observe(p.rowStart,p.rowDuration,p.formalStart,p.formalDuration,p.formalEnd,true,p.mappedEnd).validRead();}
struct Result{bool available=false;unsigned checked=0,noncanonicalStarts=0;const char*error=nullptr;};
// Validate the storage actually owned by either the fixed writer frame or the
// dynamic read frame before indexing. The original writer array remains 512.
template<class Frame> static bool storageComplete(const Frame&frame){
 return frame.all.complete&&frame.all.read.count>=0&&
  growHolds(frame.all.read.rows,size_t(frame.all.read.count))&&      // build 45: heap rows hold exactly what was stored
  growHolds(frame.childNativeStart,size_t(frame.all.read.count))&&
  growHolds(frame.childNativeLength,size_t(frame.all.read.count));
}
template<class Frame> static Result capture(BridgeUnknown*context,const Frame&frame,const unsigned char*h){Result out;auto fail=[&](const char*s){out.error=s;return out;};if(!context||!storageComplete(frame)||!endpointAdditionBinary(h))return fail("stored_content_complete_frame_and_original_formal_getter_pins_required");uintptr_t vt=0,fn=0;if(!nativePointerAt(context,0,(void**)&vt)||vt!=(uintptr_t)h+0x61d4d78||!nativePointerAt((void*)vt,0xf0,(void**)&fn)||fn!=(uintptr_t)h+0x3187670||!nativePointerAt((void*)vt,0xf8,(void**)&fn)||fn!=(uintptr_t)h+0x3187b50)return fail("stored_content_formal_context_role_required");
 size_t size=timeSnapshotCandidateImageSize(h);auto before=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)context,(uintptr_t)h,size);if(!before.legacy.available||!before.origin.observed)return fail("stored_content_descriptor_origin_unavailable");
 for(int i=0;i<frame.all.read.count;++i){auto&r=frame.all.read.rows[i];auto*extra=midiUnifiedExtra(frame.all,r.eventId);if(!extra||r.eventId<0x20||(extra->kind==MidiUnifiedNote)!=r.vtableMatchesNoteClass)return fail("stored_content_known_family_and_concrete_Note_role_required");auto start=readVerifiedContextNativeEndpoint((uintptr_t)context,h,frame.childNativeStart[i]);using Get=double(*)(void*,void*);auto primary=(void*)(r.eventId-0x20);EventProof proof;proof.kind=extra->kind;proof.startAvailable=start.available;proof.storedStart=frame.childNativeStart[i];proof.startReadLocal=start.endpoint.local;proof.startScalar=start.endpoint.scalar;proof.rowStart=r.start;proof.formalStart=((Get)(h+0x3187670))(context,primary);proof.child=before.legacy.descriptor58;
  if(proof.kind==MidiUnifiedNote){proof.storedLength=frame.childNativeLength[i];auto add=endpoint_native_addition::add(proof.storedStart,proof.storedLength);if(!add.available)return fail("stored_Note_native_end_addition_unavailable");auto end=readVerifiedContextNativeEndpoint((uintptr_t)context,h,add.end);auto duration=readEffectiveDurationDescriptor((uintptr_t)context,(uintptr_t)primary,h);proof.endAvailable=end.available;proof.endReadLocal=end.endpoint.local;proof.mappedEnd=end.endpoint.scalar;proof.durationAvailable=duration.available;proof.duration=duration.descriptor;proof.rowDuration=r.duration;proof.formalDuration=((Get)(h+0x3187b50))(context,primary);proof.formalEnd=((Get)(h+0x31882c0))(context,primary);}
  if(!accept(proof))return fail("stored_native_event_formal_read_join_unverified");++out.checked;if(!start.endpoint.canonicalIdempotent)++out.noncanonicalStarts;
 }
 auto after=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)context,(uintptr_t)h,size);if(!after.legacy.available||!after.origin.observed||!descriptorEqual(before.legacy.descriptor58,after.legacy.descriptor58)||!descriptorEqual(before.origin.descriptor88,after.origin.descriptor88)||native_time_endpoint::bits(before.origin.coordinate)!=native_time_endpoint::bits(after.origin.coordinate))return fail("stored_content_context_changed_during_formal_read");out.available=true;return out;}
}
