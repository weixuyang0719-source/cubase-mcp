// Include after production midi_note_time_edit.inc and window/modern_time_context readers.
// API argument uses existing part= / part_id= / part_path= selectors; no address input.
#include "diagnostic_association_roles.hpp"
#include "diagnostic_association_binary.hpp"
static MidiNoteRead editorFreshPartSnapshotRoleDiag,editorFreshPartAfterSnapshotRoleDiag;
static void inspectEditorFreshPartAssociationRoleDiagnostic(FILE* f,const char* argument){
 MidiNoteReadArgument req;if(!midiNoteReadArgument(argument,&req)){controlError(f,req.error);return;}
 if(!(req.hasPart||req.hasPartId||req.hasPartPath)){controlError(f,"explicit_fresh_part_selector_required");return;}
 uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr);
 if(!nativeWindowContextBinary(image)){controlError(f,"unsupported_native_window_binary");return;}
 unsigned char primaryId[16]={};if(!nativeWindowContextRead(image+0x7794438,primaryId,16)){controlError(f,"primary_interface_id_unreadable");return;}
 BridgeUnknown* project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
 MidiCensusFind find;BridgeUnknown *primary=nullptr,*freshContextPrimary=nullptr,*parentContextPrimary=nullptr;
 auto cleanup=[&](){if(parentContextPrimary)parentContextPrimary->release();if(primary)primary->release();if(freshContextPrimary)freshContextPrimary->release();releaseMidiCensusFind(find);project->release();};
 if(!midiNoteTimeResolve(project,req,find)){controlError(f,find.targetError?find.targetError:"fresh_part_resolution_failed");cleanup();return;}
 if(find.event->query(primaryId,(void**)&primary)!=OK||!primary||find.partContext->query(primaryId,(void**)&freshContextPrimary)!=OK||!freshContextPrimary){controlError(f,"fresh_part_primary_qi_failed");cleanup();return;}
 if(!diagnosticEditorAssociationChildRoleBinary((const unsigned char*)image)){controlError(f,"unsupported_editor_child_role_binary");cleanup();return;}
 auto freshTimeProbe=probeMidiTimeContext(find.partContext,(const unsigned char*)image);
 auto parentTimeProbe=probeMidiTimeContext(find.parentContext,(const unsigned char*)image);
 if(freshTimeProbe.error||parentTimeProbe.error){controlError(f,freshTimeProbe.error?freshTimeProbe.error:parentTimeProbe.error);cleanup();return;}
 if(find.parentContext->query(primaryId,(void**)&parentContextPrimary)!=OK||!parentContextPrimary){controlError(f,"parent_context_primary_qi_failed");cleanup();return;}
 auto captureRoles=[&](BridgeUnknown* owned,DiagnosticAssociationContextRoles& roles){
  void* vt=nullptr;roles.context=(uintptr_t)owned;
  return owned&&nativePointerAt(owned,0,&vt)&&vt==(void*)(image+0x61d4d78)&&
   nativeWindowContextRead(roles.context+0x20,&roles.anchor20,8)&&
   nativeWindowContextRead(roles.context+0x28,&roles.held28,8)&&
   nativeWindowContextRead(roles.context+0x30,&roles.owner30,8);
 };
 DiagnosticAssociationContextRoles freshRole,parentRole;
 if(!captureRoles(freshContextPrimary,freshRole)||!captureRoles(parentContextPrimary,parentRole)||
    freshTimeProbe.primary_id!=freshRole.context||parentTimeProbe.primary_id!=parentRole.context){controlError(f,"fresh_or_parent_context_identity_mismatch");cleanup();return;}
 if(const char* why=diagnosticValidateFreshChildRoles(freshRole,parentRole,(uintptr_t)primary)){controlError(f,why);cleanup();return;}
 editorFreshPartSnapshotRoleDiag=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,editorFreshPartSnapshotRoleDiag)){controlError(f,"fresh_part_content_snapshot_incomplete");cleanup();return;}
 native_window_context::Result windows;if(!native_window_context::acquire(image,nativeWindowContextRead,windows)){controlError(f,windows.error);cleanup();return;}
 struct RoleDiag{unsigned window=0;int adapter=0;uintptr_t identity=0,vtable=0,anchor20=0,held28=0,owner30=0;bool fieldsRead=false;};RoleDiag roleRows[512]{};unsigned roleCount=0;bool rolesTruncated=false;
 struct Association{unsigned windowIndex=0;int adapterIndex=0;uintptr_t viewContext=0,track=0;bool sameContext=false;};Association associations[512]{};unsigned count=0;
 for(unsigned w=0;w<windows.count;++w){
  uintptr_t ownerVt=0;if(!windows.rows[w].owner||!nativeWindowContextRead(windows.rows[w].owner,&ownerVt,8)||ownerVt!=image+0x62c5650)continue;
  modern_time_context::Result context;if(!modern_time_context::acquire(image,windows.rows[w].owner,nativeWindowContextRead,context)){controlError(f,context.error);cleanup();return;}
  for(int i=0;i<context.count;++i){auto&a=context.adapters[i];
   RoleDiag* diag=nullptr;if(roleCount<512){diag=&roleRows[roleCount++];diag->window=w;diag->adapter=i;diag->identity=a.identity;diag->vtable=a.vtable;}else rolesTruncated=true;
   if(a.vtable!=image+0x61d4d78)continue;
   if(a.c8Method!=image+0x1ba84c0||a.d0Method!=image+0x1b72c50||a.d8Method!=image+0x1f64110){controlError(f,"meditcontext_getter_identity_changed");cleanup();return;}
   uintptr_t nativePart=0,heldPart=0,track=0;if(!nativeWindowContextRead(a.identity+0x20,&nativePart,8)||!nativeWindowContextRead(a.identity+0x28,&heldPart,8)||!nativeWindowContextRead(a.identity+0x30,&track,8)){controlError(f,"view_part_context_unreadable");cleanup();return;}
   if(diag){diag->anchor20=nativePart;diag->held28=heldPart;diag->owner30=track;diag->fieldsRead=true;}
   // Preserve association behavior while exposing the previously skipped rows.
   if(nativePart!=(uintptr_t)primary)continue;
   // C8 and D8 are the SAME native primary Part, not the generic-event interface.
   if(diagnosticValidateViewPartRoles({a.identity,nativePart,heldPart,track},freshRole,(uintptr_t)primary)){controlError(f,"view_part_context_role_mismatch");cleanup();return;}
   BridgeUnknown* viewOwned=nullptr;BridgeUnknown* eventOwned=nullptr;
   if(((BridgeUnknown*)a.identity)->query(primaryId,(void**)&viewOwned)!=OK||!viewOwned||viewOwned!=(BridgeUnknown*)a.identity||primary->query(genericEventID,(void**)&eventOwned)!=OK||!eventOwned||eventOwned!=find.event){if(viewOwned)viewOwned->release();if(eventOwned)eventOwned->release();controlError(f,"view_context_or_part_event_qi_role_mismatch");cleanup();return;}
   bool same=viewOwned==freshContextPrimary;viewOwned->release();eventOwned->release();
   if(count>=512){controlError(f,"editor_part_association_capacity_exceeded");cleanup();return;}
   associations[count++]={w,i,a.identity,track,same};
  }
 }
 BridgeUnknown* current=currentProjectOwned();bool stable=current==project;if(current)current->release();
 if(!stable){controlError(f,"current_project_changed_during_editor_association");cleanup();return;}
 editorFreshPartAfterSnapshotRoleDiag=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,editorFreshPartAfterSnapshotRoleDiag)||!midiEventValueEqual(editorFreshPartSnapshotRoleDiag,editorFreshPartAfterSnapshotRoleDiag)){controlError(f,"fresh_part_content_changed_during_editor_association");cleanup();return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"part_id\":\"%llx\",\"fresh_part_primary_token\":\"%llx\",\"fresh_factory_context_token\":\"%llx\",\"association_count\":%u,\"hwnd_binding_verified\":false,\"active_verified\":false,\"selection_acquired\":false,\"associations\":[",(unsigned long long)(uintptr_t)find.event,(unsigned long long)(uintptr_t)primary,(unsigned long long)(uintptr_t)freshContextPrimary,count);
 for(unsigned i=0;i<count;++i){auto&a=associations[i];if(i)fputc(',',f);fprintf(f,"{\"native_window_token\":\"%llx\",\"modern_mtime_primary_token\":\"%llx\",\"adapter_index\":%d,\"view_context_token\":\"%llx\",\"native_part_primary_token\":\"%llx\",\"parent_track_token\":\"%llx\",\"same_factory_context_identity\":%s,\"context_alias_allowed\":true,\"fresh_project_part_association_verified\":true}",(unsigned long long)windows.rows[a.windowIndex].window,(unsigned long long)(windows.rows[a.windowIndex].owner-16),a.adapterIndex,(unsigned long long)a.viewContext,(unsigned long long)(uintptr_t)primary,(unsigned long long)a.track,a.sameContext?"true":"false");}
 fputs("],\"role_diagnostic\":{\"association_policy_changed\":false,\"selection_verified\":false,\"factory\":",f);
 auto emitRole=[&](const DiagnosticAssociationContextRoles&r){fprintf(f,"{\"context\":\"%llx\",\"anchor20\":\"%llx\",\"held28\":\"%llx\",\"owner30\":\"%llx\"}",(unsigned long long)r.context,(unsigned long long)r.anchor20,(unsigned long long)r.held28,(unsigned long long)r.owner30);};
 emitRole(freshRole);fputs(",\"parent\":",f);emitRole(parentRole);
 fprintf(f,",\"adapters_truncated\":%s,\"adapters\":[",rolesTruncated?"true":"false");
 for(unsigned d=0;d<roleCount;++d){const auto&r=roleRows[d];if(d)fputc(',',f);
  fprintf(f,"{\"window_index\":%u,\"adapter_index\":%d,\"identity\":\"%llx\",\"vtable\":\"%llx\",\"fields_read\":%s,\"roles\":",r.window,r.adapter,(unsigned long long)r.identity,(unsigned long long)r.vtable,r.fieldsRead?"true":"false");
  if(r.fieldsRead){emitRole({r.identity,r.anchor20,r.held28,r.owner30});fprintf(f,",\"anchor_matches_part\":%s,\"held_matches_part\":%s,\"owner_matches_factory\":%s,\"anchor_matches_factory\":%s",r.anchor20==(uintptr_t)primary?"true":"false",r.held28==(uintptr_t)primary?"true":"false",r.owner30==freshRole.owner30?"true":"false",r.anchor20==freshRole.anchor20?"true":"false");}
  else fputs("null,\"roles_null_reason\":\"adapter_not_exact_meditcontext\"",f);
  fputc('}',f);
 }
 fputs("]}}",f);cleanup();
}
