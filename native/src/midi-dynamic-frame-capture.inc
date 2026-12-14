#pragma once
#include "midi-dynamic-frame.hpp"
// Leases cover every allocation performed while host interfaces are held.
struct MidiDynamicRef {
 BridgeUnknown*value=nullptr;
 explicit MidiDynamicRef(BridgeUnknown*p):value(p){}
 ~MidiDynamicRef(){if(value)value->release();}
 MidiDynamicRef(const MidiDynamicRef&)=delete;MidiDynamicRef&operator=(const MidiDynamicRef&)=delete;
};
struct MidiDynamicFindLease {MidiCensusFind&value;~MidiDynamicFindLease(){releaseMidiCensusFind(value);}};
static bool epiCaptureCurve(uintptr_t event,const unsigned char*host,CcEnvelopeContent&out);
enum class MidiDynamicCaptureScope { FullGeometry, UnifiedPayload };
struct MidiDynamicNativeReader {
 BridgeUnknown*iterator,*context;MidiCensusImage image;const unsigned char*host;
 bool rawLayout,controllerLayout;MidiDynamicCaptureScope scope=MidiDynamicCaptureScope::FullGeometry;
 MidiEventChannelReadProfile channelProfile;
 bool ended(){using End=bool(*)(void*);return slot<End>(iterator,4)(iterator);}
 bool read(MidiDynamicRead&out,MidiNoteRow&row,MidiUnifiedEventExtra&extra,CcEnvelopeContent&curve,bool&hasCurve,
           unsigned long long&nativeStart,unsigned long long&nativeLength,const char**error){
  auto fail=[&](const char*e){if(error)*error=e;return false;};
  using Next=BridgeUnknown*(*)(void*);auto child=slot<Next>(iterator,3)(iterator);if(!child)return fail("complete_MIDI_iterator_ended_without_End");
  BridgeUnknown*g=nullptr;bool qi=child->query(genericEventID,(void**)&g)==OK&&g;MidiDynamicRef genericLease(g);
  if(!qi)return fail("complete_MIDI_child_generic_unreadable");
  midiNoteDecodeChild(context,child,g,image,const_cast<unsigned char*>(host)+0x5f3bcc8,
    const_cast<unsigned char*>(host)+0x5f3bdd0,rawLayout,controllerLayout,&out,row);
  if(!midiUnifiedEventExtraRead(row,host,extra,&channelProfile))return fail("unified_unknown_or_unreadable_event_payload");
  // The census protects the original unified payload, not CC curve geometry
  // or raw storage time. Keep that read scope without adding new prerequisites.
  if(scope==MidiDynamicCaptureScope::UnifiedPayload){hasCurve=false;nativeStart=nativeLength=0;return true;}
  if(row.eventId<0x20||!ccEnvelopeRead(nullptr,row.eventId-0x20+0x58,&nativeStart,8)||
    (row.vtableMatchesNoteClass&&!ccEnvelopeRead(nullptr,row.eventId-0x20+0xb8,&nativeLength,8)))return fail("complete_MIDI_native_time_unreadable");
  hasCurve=extra.kind>=2&&extra.kind<=6;
  if(hasCurve&&!epiCaptureCurve(row.eventId,host,curve))return fail("all_cc_shape_snapshot_required");
  return true;
 }
};
// Borrowed interfaces must belong to a freshly resolved Part or the current
// retained graph walk. No cross-request cache and no payload/curve fields omitted.
static bool midiDynamicPartSnapshotResolved(BridgeUnknown*event,BridgeUnknown*parentContext,BridgeUnknown*partContext,
 const unsigned char*host,MidiDynamicFrame&out,const char**error,MidiDynamicCaptureScope scope=MidiDynamicCaptureScope::FullGeometry)try{
 out=MidiDynamicFrame{};auto fail=[&](const char*e){out.complete=false;if(error)*error=e;return false;};
 const uintptr_t part=(uintptr_t)event;
 if(!event||!parentContext||!partContext||!host||!midiPartConcreteLayout(host)||!midiPartConcreteRole(event,host))return fail("unified_fresh_part_contexts_required");
 auto image=midiCensusImage();if(!event||(uintptr_t)event!=part||!parentContext||!partContext||
   !midiCensusCallable(image,event,20,nullptr)||!midiCensusCallable(image,event,22,nullptr))return fail("unified_part_metadata_unreadable");
 using Get=double(*)(void*,void*);out.partStart=slot<Get>(event,20)(event,parentContext);
 out.partDuration=slot<Get>(event,22)(event,parentContext);out.partId=part;
 if(!std::isfinite(out.partStart)||!std::isfinite(out.partDuration))return fail("unified_part_metadata_unreadable");
 if(scope==MidiDynamicCaptureScope::FullGeometry&&(part<0x20||!ccEnvelopeRead(nullptr,part-0x20+0x48,out.nativePart,sizeof(out.nativePart))))return fail("unified_part_metadata_unreadable");
 using Iterator=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(event,28)(event);MidiDynamicRef iteratorLease(it);
 if(!it)return fail("complete_MIDI_iterator_unavailable");
 MidiDynamicNativeReader reader{it,partContext,image,host,midiNoteRawLayout(host),midiControllerRawLayout(host),scope};
 if(!midiDynamicCollect(reader,out,error))return false;
 // Recheck code qualification at this snapshot boundary; all object fields were fresh reads.
 if(!reader.channelProfile.revalidate())return fail("MIDI_channel_binary_changed_during_complete_snapshot");
 return true;
}catch(const std::bad_alloc&){out.complete=false;if(error)*error="complete_MIDI_allocation_failed";return false;}
 catch(const std::length_error&){out.complete=false;if(error)*error="complete_MIDI_size_unrepresentable";return false;}

// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool midiDynamicPartSnapshotUnguarded(BridgeUnknown*project,uintptr_t part,const unsigned char*host,MidiDynamicFrame&out,const char**error,MidiDynamicCaptureScope scope);
static bool midiDynamicPartSnapshot(BridgeUnknown*project,uintptr_t part,const unsigned char*host,MidiDynamicFrame&out,const char**error,MidiDynamicCaptureScope scope=MidiDynamicCaptureScope::FullGeometry){bool r=false;auto body=[&]{r=midiDynamicPartSnapshotUnguarded(project,part,host,out,error,scope);};if(!nativeGuardedWindow(body,"midiDynamicPartSnapshot")){out.complete=false;if(error)*error="host_fault_during_cached_read_window_nothing_submitted";return false;}return r;}
static bool midiDynamicPartSnapshotUnguarded(BridgeUnknown*project,uintptr_t part,const unsigned char*host,MidiDynamicFrame&out,const char**error,MidiDynamicCaptureScope scope)try{
 NativeRegionCacheScope regions;   // build 48: one read stretch per Part capture (inserts, family edits, batch edits)
 out=MidiDynamicFrame{};auto fail=[&](const char*e){out.complete=false;if(error)*error=e;return false;};
 if(!project||!part||!host)return fail("unified_project_part_host_required");
 MidiNoteReadArgument options;options.hasPartId=true;options.partId=part;MidiCensusFind find;MidiDynamicFindLease findLease{find};
 if(!midiNoteTimeResolve(project,options,find)||(uintptr_t)find.event!=part)return fail("unified_fresh_part_resolution_failed");
 return midiDynamicPartSnapshotResolved(find.event,find.parentContext,find.partContext,host,out,error,scope);
}catch(const std::bad_alloc&){out.complete=false;if(error)*error="complete_MIDI_allocation_failed";return false;}
 catch(const std::length_error&){out.complete=false;if(error)*error="complete_MIDI_size_unrepresentable";return false;}
