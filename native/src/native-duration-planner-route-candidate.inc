#include "native-duration-planner-candidate.hpp"
// Dispatch inspect_midi_duration_staging:<Part selector>:index=n:start=s:duration=d
// Include after native duration planner; parser and fresh resolver are production helpers.
static void inspectMidiDurationStaging(FILE*f,const char*args){
 MidiNoteTimeRequest req;if(!parseMidiNoteTimeRequest(args,req)||!req.hasStart||!req.hasDuration){controlError(f,req.error?req.error:"start_and_duration_required");return;}
 BridgeUnknown*project=currentProjectOwned();BridgeUnknown*note=nullptr;BridgeUnknown*primary=nullptr;MidiCensusFind find;
 auto release=[&](){if(primary)primary->release();if(note)note->release();releaseMidiCensusFind(find);if(project)project->release();};
 auto fail=[&](const char*e){controlError(f,e);release();};
 if(!project){fail("no_current_project");return;}if(!midiNoteTimeResolve(project,req.part,find)){fail("fresh_part_resolution_failed");return;}
 static MidiNoteRead before;before=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,before)){fail("complete_note_snapshot_required");return;}
 const MidiNoteRow*target=nullptr;for(int i=0;i<before.count;++i){auto&r=before.rows[i];if((!req.hasIndex||req.index==i)&&(!req.hasEvent||req.eventId==r.eventId)){target=&r;break;}}
 if(!target||!target->vtableMatchesNoteClass){fail("fresh_stored_note_required");return;}
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto it=slot<Iterator>(find.event,28)(find.event);int n=0;
 if(it){while(n++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);if((uintptr_t)child==target->eventId){if(child)child->query(genericEventID,reinterpret_cast<void**>(&note));break;}}it->release();}
 if(!note||(uintptr_t)note!=target->eventId){fail("fresh_note_identity_changed");return;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);unsigned char iid[16];if(!readableNative(h+0x7794438,16)){fail("context_iid_unreadable");return;}memcpy(iid,h+0x7794438,16);
 if(find.partContext->query(iid,reinterpret_cast<void**>(&primary))!=OK||!primary){fail("retained_primary_context_required");return;}
 auto r=planVerifiedNativeDuration((uintptr_t)primary,(uintptr_t)note-0x20,h,target->start,req.start,req.start+req.duration);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"history_command_submitted\":false,\"event_setter_called\":false,\"error\":",r.available?"true":"false");jsonString(f,r.error);
 fprintf(f,",\"effective_descriptor\":{\"available\":%s,\"fallback_to_context58\":%s,\"pointer\":\"%llx\",\"provider\":\"%llx\",\"associated_object\":\"%llx\",\"associated_vtable\":\"%llx\",\"descriptor_getter\":\"%llx\"}",r.effective.available?"true":"false",r.effective.fallback?"true":"false",(unsigned long long)r.effective.pointer,(unsigned long long)r.effective.provider,(unsigned long long)r.effective.associated,(unsigned long long)r.effective.associatedVtable,(unsigned long long)r.effective.getter);
 if(r.endpointsQueried)fprintf(f,",\"before_start_seconds\":%.17g,\"desired_start_seconds\":%.17g,\"desired_end_seconds\":%.17g,\"desired_native_length\":%.17g,\"staging_duration_seconds\":%.17g,\"native_staged_length\":%.17g",r.beforeStart,r.desiredStart,r.desiredEnd,r.desiredNativeLength,r.stagingSeconds,r.stagedNativeLength);
 fprintf(f,",\"diagnostic_v2\":{\"endpoints_queried\":%s,\"staging_queried\":%s,\"before_native\":%.17g,\"start_native\":%.17g,\"end_native\":%.17g,\"before_anchor_base_seconds\":%.17g,\"before_anchor_end_seconds\":%.17g,\"base_reproject_native\":%.17g,\"end_reproject_native\":%.17g,\"reproject_native_span\":%.17g,\"converted_minus_target_native\":%.17g}",r.endpointsQueried?"true":"false",r.stagingQueried?"true":"false",r.beforeNative,r.startNative,r.endNative,r.stageBaseSeconds,r.stageEndSeconds,r.stageBaseReprojectNative,r.stageEndReprojectNative,r.stageReprojectSpan,r.disagreementNative);
 fputs(",\"policy\":\"plan_only; desired canonical target and before-anchor staging duration are distinct; canonical endpoint identity exact; raw target span and staged length remain distinct\"}",f);release();
}
