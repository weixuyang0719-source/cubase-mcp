#include "sysex-payload-native.inc"
#pragma once
// Include after existing MIDI read/time/context/channel helpers and family reader.
// No setter/Submit/Undo. All identifiers are current-project/session tokens.
enum MidiUnifiedKind{MidiUnifiedNote=1,MidiUnifiedCC=2,MidiUnifiedProgram=3,MidiUnifiedPressure=4,MidiUnifiedPitchBend=5,MidiUnifiedPolyPressure=6,MidiUnifiedSysex=7};
struct MidiUnifiedEventExtra{uintptr_t eventId=0;int kind=0,channel=-1;unsigned short typedWord=0;double typedNorm=0,releaseNorm=0;int releaseByte=-1,releaseVelocity=-1;std::vector<unsigned char>sysex;};
struct MidiUnifiedSnapshot{MidiNoteRead read;GrowArray<MidiUnifiedEventExtra> extra;GrowIdIndex extraLookup;int extraCount=0;bool complete=false;uintptr_t partId=0;double partStart=0,partDuration=0;};
// R72 (build 49): the mutable lookup hands out the row through CONST access (no generation bump). The index is keyed by
// eventId only; callers write other fields through this pointer, which leaves every index exact. A write of eventId
// through it would need extra.touch() -- the build gate (check_raw_memory_gate.py) refuses `->eventId=` without one.
// Before, `&s.extra[i]` (non-const operator[]) bumped the generation, so the NEXT lookup rebuilt the whole index:
// O(n^2) for a loop of lookups on a non-const snapshot.
static MidiUnifiedEventExtra* midiUnifiedExtra(MidiUnifiedSnapshot&s,uintptr_t id){const auto&c=s.extra;int i=s.extraLookup.find(id,s.extraCount,[&](int k){return c[k].eventId;},c.generation());return i<0?nullptr:const_cast<MidiUnifiedEventExtra*>(&c[i]);}
static const MidiUnifiedEventExtra* midiUnifiedExtra(const MidiUnifiedSnapshot&s,uintptr_t id){int i=s.extraLookup.find(id,s.extraCount,[&](int k){return s.extra[k].eventId;},s.extra.generation());return i<0?nullptr:&s.extra[i];}
static bool midiUnifiedEventExtraRead(const MidiNoteRow&r,const unsigned char*host,MidiUnifiedEventExtra&out,MidiEventChannelReadProfile*profile=nullptr){
 out=MidiUnifiedEventExtra{};out.eventId=r.eventId;if(!r.eventId)return false;
 if(r.vtableMatchesNoteClass||r.isController){
  if((r.vtableMatchesNoteClass&&!r.valuesRead)||(r.isController&&!r.controllerValuesRead))return false;
  MidiEventChannelFields fields;if(!midiEventChannelFields((void*)r.eventId,host,fields,profile))return false;out.channel=fields.channel;
  if(r.vtableMatchesNoteClass){
   if(!fields.note||r.pitch<0||r.pitch>127||!std::isfinite(r.velocityNormalized))return false;out.kind=MidiUnifiedNote;out.typedWord=(unsigned short)r.pitch;out.typedNorm=r.velocityNormalized;out.releaseNorm=fields.releaseNormalized;out.releaseVelocity=fields.releaseVelocity;
   uintptr_t address=r.eventId-0x20+0x70;if(!readableNative((void*)address,1))return false;unsigned char byte=0;memcpy(&byte,(void*)address,1);out.releaseByte=byte;
  }else{if(fields.note||r.controller<0||r.controller>127||!std::isfinite(r.controllerNormalized))return false;out.kind=MidiUnifiedCC;out.typedWord=(unsigned short)r.controller;out.typedNorm=r.controllerNormalized;}
 }else{
  if(r.vtableInHostImage&&r.vtableRva==0x5f3dfc8){auto s=sysexNativeCapture(r.eventId,host);if(!s.available||!s.framed)return false;out.kind=MidiUnifiedSysex;out.sysex=std::move(s.bytes);return true;}
  MidiFamilyReadFields fields;if(!midiFamilyReadCandidate((void*)r.eventId,host,fields))return false;
  out.kind=fields.statusBase==0xc0?MidiUnifiedProgram:fields.statusBase==0xd0?MidiUnifiedPressure:fields.statusBase==0xe0?MidiUnifiedPitchBend:fields.statusBase==0xa0?MidiUnifiedPolyPressure:0;
  if(!out.kind)return false;out.channel=fields.channel;out.typedWord=fields.typedWord;out.typedNorm=fields.typedNormalized;
 }
 return out.channel>=0&&out.channel<=15&&std::isfinite(out.typedNorm)&&out.typedNorm>=0&&out.typedNorm<=1&&std::isfinite(out.releaseNorm);
}
static bool midiUnifiedPopulateExtras(MidiUnifiedSnapshot&out,const unsigned char*host,const char**error=nullptr)try{
 auto fail=[&](const char*e){if(error)*error=e;out.complete=false;return false;};out.extraCount=0;out.complete=false;size_t sysexTotal=0;MidiEventChannelReadProfile channelProfile;
 if(out.read.count<0||out.read.count>midiNoteReadCap||out.read.truncated||out.read.timeUnreadable)return fail("unified_read_incomplete");
 if(out.extra.stored()>size_t(out.read.count))out.extra.v.resize(size_t(out.read.count));   // build 45: drop rows past the count (was: free SysEx of slots count..511)
 std::unordered_set<uintptr_t> seenIds;seenIds.reserve(size_t(out.read.count));   // build 45: hashed duplicate check (was O(n^2))
 for(int i=0;i<out.read.count;++i){const auto&r=out.read.rows[i];if(!r.timeRead||!std::isfinite(r.start)||!std::isfinite(r.duration))return fail("unified_event_time_unreadable");
  if(!seenIds.insert(r.eventId).second)return fail("unified_duplicate_event_identity");
  if(!midiUnifiedEventExtraRead(r,host,out.extra[out.extraCount],&channelProfile))return fail("unified_unknown_or_unreadable_event_payload");sysexTotal+=out.extra[out.extraCount].sysex.size();if(sysexTotal>1048576)return fail("complete_SysEx_snapshot_exceeds_one_MiB");++out.extraCount;
 }
 if(!channelProfile.revalidate())return fail("MIDI_channel_binary_changed_during_complete_snapshot");
 out.complete=true;if(error)*error=nullptr;return true;
}catch(...){out.complete=false;if(error)*error="unified_snapshot_allocation_failed_memory_safety";return false;}
// Build 49 (item c): `base`, when given, is a COMPLETE midiNoteTimeSnapshot of this Part taken by the caller in the same
// UI-thread call with no host write in between; it is adopted instead of reading every event a second time (the second
// read existed only to be compared with the first, and nothing can run between the two on the UI thread). Part
// start/length and every extra field are still read live here.
// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool midiUnifiedPartSnapshotUnguarded(BridgeUnknown*project,uintptr_t partId,const unsigned char*host,MidiUnifiedSnapshot&out,const char**error,const MidiNoteRead*base);
static bool midiUnifiedPartSnapshot(BridgeUnknown*project,uintptr_t partId,const unsigned char*host,MidiUnifiedSnapshot&out,const char**error=nullptr,const MidiNoteRead*base=nullptr){bool r=false;auto body=[&]{r=midiUnifiedPartSnapshotUnguarded(project,partId,host,out,error,base);};if(!nativeGuardedWindow(body,"midiUnifiedPartSnapshot")){out.complete=false;if(error)*error="host_fault_during_cached_read_window_nothing_submitted";return false;}return r;}
static bool midiUnifiedPartSnapshotUnguarded(BridgeUnknown*project,uintptr_t partId,const unsigned char*host,MidiUnifiedSnapshot&out,const char**error,const MidiNoteRead*base){
 NativeRegionCacheScope regions;   // build 48: one read stretch (pins and VirtualQuery answers reused across events)
 out.complete=false;out.extraCount=0;out.partId=0;out.partStart=out.partDuration=0;out.read=MidiNoteRead();
 auto fail=[&](const char*e){if(error)*error=e;return false;};if(!project||!partId||!host)return fail("unified_project_part_host_required");
 if(base)out.read=*base;else if(!midiNoteTimeSnapshot(project,partId,out.read))return fail("unified_base_snapshot_incomplete");
 MidiNoteReadArgument options;options.partId=partId;options.hasPartId=true;MidiCensusFind find;
 if(!midiNoteTimeResolve(project,options,find)){releaseMidiCensusFind(find);return fail("unified_fresh_part_resolution_failed");}
 auto image=midiCensusImage();bool readable=find.event&&(uintptr_t)find.event==partId&&find.parentContext&&midiCensusCallable(image,find.event,20,nullptr)&&midiCensusCallable(image,find.event,22,nullptr);
 if(readable){using Get=double(*)(void*,void*);out.partStart=slot<Get>(find.event,20)(find.event,find.parentContext);out.partDuration=slot<Get>(find.event,22)(find.event,find.parentContext);}
 releaseMidiCensusFind(find);if(!readable||!std::isfinite(out.partStart)||!std::isfinite(out.partDuration))return fail("unified_part_metadata_unreadable");
 out.partId=partId;return midiUnifiedPopulateExtras(out,host,error);
}
static bool midiUnifiedEqual(const MidiUnifiedSnapshot&a,const MidiUnifiedSnapshot&b){
 if(!a.complete||!b.complete||a.partId!=b.partId||a.partStart!=b.partStart||a.partDuration!=b.partDuration||a.extraCount!=b.extraCount||a.extraCount!=a.read.count||b.extraCount!=b.read.count)return false;
 if(!midiNoteTimeEqual(a.read,b.read)||!midiEventValueEqual(a.read,b.read))return false;
 for(int i=0;i<a.extraCount;++i){const auto&x=a.extra[i];const auto*y=midiUnifiedExtra(b,x.eventId);if(!y||x.kind!=y->kind||x.sysex!=y->sysex||x.channel!=y->channel||x.typedWord!=y->typedWord||x.typedNorm!=y->typedNorm||x.releaseNorm!=y->releaseNorm||x.releaseByte!=y->releaseByte||x.releaseVelocity!=y->releaseVelocity)return false;}
 return true;
}
