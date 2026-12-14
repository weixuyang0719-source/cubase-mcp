#pragma once
#include "tempo-owner-context-binding-candidate.hpp"
#include "tempo-node-snapshot-v2-core.inc"
struct FreshPartTempoScope {BridgeUnknown*project=nullptr;MidiCensusFind part;TempoOwnerContextBinding binding;uintptr_t tempoOwner=0;const char*error="not_resolved";};
static void releaseFreshPartTempoScope(FreshPartTempoScope&s){releaseTempoOwnerBinding(s.binding);releaseMidiCensusFind(s.part);if(s.project)s.project->release();s.project=nullptr;}
static bool acquireFreshPartTempoScope(const char*partArgument,const unsigned char*h,FreshPartTempoScope&s){MidiNoteReadArgument opts;if(!midiNoteReadArgument(partArgument,&opts)){s.error=opts.error?opts.error:"invalid_part_selector";return false;}s.project=currentProjectOwned();if(!s.project){s.error="no_current_project";return false;}if(!midiNoteTimeResolve(s.project,opts,s.part)){s.error="fresh_part_resolution_failed";return false;}
 auto cp=probeMidiTimeContext(s.part.partContext,h);if(cp.error){s.error=cp.error;return false;}auto&snap=cp.time_snapshot;if(!snap.legacy.available||snap.legacy.descriptor58.kind!=0||snap.legacy.descriptor58.payload8<0x1a8){s.error="verified_native_mapper_required";return false;}
 // Existing full query guard checks mapper, owner, collection and first tempo position0.
 auto q=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,cp.primary_id,(uintptr_t)h,timeSnapshotCandidateImageSize(h),0,nativeTimeVerifiedCalls((uintptr_t)h));if(!q.available){s.error=q.error;return false;}s.tempoOwner=(uintptr_t)snap.legacy.descriptor58.payload8-0x1a8;
 s.binding=acquireFreshTempoOwnerContext(s.project,s.tempoOwner,h);s.error=s.binding.error;return !s.error&&s.binding.generic&&s.binding.context;
}
// Dispatch inspect_midi_tempo_owner_context:<existing fresh Part selector>
static void inspectMidiTempoOwnerContext(FILE*f,const char*partArgument){auto h=(const unsigned char*)GetModuleHandleW(nullptr);FreshPartTempoScope s;bool ok=acquireFreshPartTempoScope(partArgument,h,s);fprintf(f,"\"ok\":%s,\"read_only\":true,\"history_command_submitted\":false,\"tempo_edit_called\":false,\"error\":",ok?"true":"false");jsonString(f,s.error);
 fprintf(f,",\"tempo_owner_primary\":\"%llx\",\"tree\":{\"walked\":%d,\"matches\":%d,\"truncated\":%s,\"cycle\":%s,\"query_failed\":%s}",(unsigned long long)s.tempoOwner,s.binding.walked,s.binding.matches,s.binding.truncated?"true":"false",s.binding.cycle?"true":"false",s.binding.queryFailed?"true":"false");
 fprintf(f,",\"observed_context_interface\":\"%llx\",\"observed_context_vtable\":\"%llx\",\"observed_context_primary\":\"%llx\",\"observed_context_owner\":\"%llx\",\"context_probe_error\":",(unsigned long long)s.binding.observedContext,(unsigned long long)s.binding.observedContextVtable,(unsigned long long)s.binding.observedContextPrimary,(unsigned long long)s.binding.observedContextOwner);jsonString(f,s.binding.contextError);
 if(s.binding.context){void*cv=nullptr;nativePointerAt(s.binding.context,0,&cv);fprintf(f,",\"owner_context_interface_vtable\":\"%llx\",\"owner_context\":",(unsigned long long)cv);auto cp=probeMidiTimeContext(s.binding.context,h);fputc('{' ,f);emitMidiTimeContextProbe(f,"probe",cp);fputc('}',f);}
 static TempoNativeFrame frame;if(ok){bool read=captureTempoNativeFrame(s.binding.generic,h,frame);fputs(",\"full_tempo_nodes\":",f);emitTempoNativeFrame(f,frame);fprintf(f,",\"complete_node_read\":%s",read?"true":"false");}fputs(",\"binding_runtime_status\":\"candidate_requires_actual_project_tree_observation\"}",f);releaseFreshPartTempoScope(s);}

