// Include after production midi_note_time_edit.inc and window/modern_time_context readers.
// API argument uses existing part= / part_id= / part_path= selectors; no address input.
#include "association_roles_v3.hpp"
#include "association_binary_v3.hpp"
static MidiNoteRead editorFreshPartSnapshotV3,editorFreshPartAfterSnapshotV3;
static void inspectEditorFreshPartAssociation(FILE* f,const char* argument){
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
 if(!editorAssociationChildRoleBinaryV3((const unsigned char*)image)){controlError(f,"unsupported_editor_child_role_binary");cleanup();return;}
 auto freshTimeProbe=probeMidiTimeContext(find.partContext,(const unsigned char*)image);
 auto parentTimeProbe=probeMidiTimeContext(find.parentContext,(const unsigned char*)image);
 if(freshTimeProbe.error||parentTimeProbe.error){controlError(f,freshTimeProbe.error?freshTimeProbe.error:parentTimeProbe.error);cleanup();return;}
 if(find.parentContext->query(primaryId,(void**)&parentContextPrimary)!=OK||!parentContextPrimary){controlError(f,"parent_context_primary_qi_failed");cleanup();return;}
 auto captureRoles=[&](BridgeUnknown* owned,AssociationContextRolesV3& roles){
  void* vt=nullptr;roles.context=(uintptr_t)owned;
  return owned&&nativePointerAt(owned,0,&vt)&&vt==(void*)(image+0x61d4d78)&&
   nativeWindowContextRead(roles.context+0x20,&roles.anchor20,8)&&
   nativeWindowContextRead(roles.context+0x28,&roles.held28,8)&&
   nativeWindowContextRead(roles.context+0x30,&roles.owner30,8);
 };
 AssociationContextRolesV3 freshRole,parentRole;
 if(!captureRoles(freshContextPrimary,freshRole)||!captureRoles(parentContextPrimary,parentRole)||
    freshTimeProbe.primary_id!=freshRole.context||parentTimeProbe.primary_id!=parentRole.context){controlError(f,"fresh_or_parent_context_identity_mismatch");cleanup();return;}
 if(const char* why=validateFreshChildRolesV3(freshRole,parentRole,(uintptr_t)primary)){controlError(f,why);cleanup();return;}
 editorFreshPartSnapshotV3=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,editorFreshPartSnapshotV3)){controlError(f,"fresh_part_content_snapshot_incomplete");cleanup();return;}
 native_window_context::Result windows;if(!native_window_context::acquire(image,nativeWindowContextRead,windows)){controlError(f,windows.error);cleanup();return;}
 struct Association{unsigned windowIndex=0;int adapterIndex=0;uintptr_t viewContext=0,track=0;bool sameContext=false;};Association associations[512]{};unsigned count=0;
 for(unsigned w=0;w<windows.count;++w){
  uintptr_t ownerVt=0;if(!windows.rows[w].owner||!nativeWindowContextRead(windows.rows[w].owner,&ownerVt,8)||ownerVt!=image+0x62c5650)continue;
  modern_time_context::Result context;if(!modern_time_context::acquire(image,windows.rows[w].owner,nativeWindowContextRead,context)){controlError(f,context.error);cleanup();return;}
  for(int i=0;i<context.count;++i){auto&a=context.adapters[i];if(a.vtable!=image+0x61d4d78)continue;
   if(a.c8Method!=image+0x1ba84c0||a.d0Method!=image+0x1b72c50||a.d8Method!=image+0x1f64110){controlError(f,"meditcontext_getter_identity_changed");cleanup();return;}
   uintptr_t nativePart=0,heldPart=0,track=0;if(!nativeWindowContextRead(a.identity+0x20,&nativePart,8)||!nativeWindowContextRead(a.identity+0x28,&heldPart,8)||!nativeWindowContextRead(a.identity+0x30,&track,8)){controlError(f,"view_part_context_unreadable");cleanup();return;}
   if(heldPart!=(uintptr_t)primary)continue;
   // D8 is the held Part identity; C8 is an inherited context anchor, not assumed to be Part.
   if(validateViewPartRolesV3({a.identity,nativePart,heldPart,track},freshRole,(uintptr_t)primary)){controlError(f,"view_part_context_role_mismatch");cleanup();return;}
   BridgeUnknown* viewOwned=nullptr;BridgeUnknown* eventOwned=nullptr;
   if(((BridgeUnknown*)a.identity)->query(primaryId,(void**)&viewOwned)!=OK||!viewOwned||viewOwned!=(BridgeUnknown*)a.identity||primary->query(genericEventID,(void**)&eventOwned)!=OK||!eventOwned||eventOwned!=find.event){if(viewOwned)viewOwned->release();if(eventOwned)eventOwned->release();controlError(f,"view_context_or_part_event_qi_role_mismatch");cleanup();return;}
   bool same=viewOwned==freshContextPrimary;viewOwned->release();eventOwned->release();
   if(count>=512){controlError(f,"editor_part_association_capacity_exceeded");cleanup();return;}
   associations[count++]={w,i,a.identity,track,same};
  }
 }
 BridgeUnknown* current=currentProjectOwned();bool stable=current==project;if(current)current->release();
 if(!stable){controlError(f,"current_project_changed_during_editor_association");cleanup();return;}
 editorFreshPartAfterSnapshotV3=MidiNoteRead();if(!midiNoteTimeSnapshot(project,(uintptr_t)find.event,editorFreshPartAfterSnapshotV3)||!midiEventValueEqual(editorFreshPartSnapshotV3,editorFreshPartAfterSnapshotV3)){controlError(f,"fresh_part_content_changed_during_editor_association");cleanup();return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"part_id\":\"%llx\",\"fresh_part_primary_token\":\"%llx\",\"fresh_factory_context_token\":\"%llx\",\"association_basis\":\"native_D8_held_event_identity_plus_same_anchor_and_owner\",\"association_count\":%u,\"hwnd_binding_verified\":false,\"active_verified\":false,\"selection_acquired\":false,\"associations\":[",(unsigned long long)(uintptr_t)find.event,(unsigned long long)(uintptr_t)primary,(unsigned long long)(uintptr_t)freshContextPrimary,count);
 for(unsigned i=0;i<count;++i){auto&a=associations[i];if(i)fputc(',',f);fprintf(f,"{\"native_window_token\":\"%llx\",\"modern_mtime_primary_token\":\"%llx\",\"adapter_index\":%d,\"view_context_token\":\"%llx\",\"native_part_primary_token\":\"%llx\",\"parent_track_token\":\"%llx\",\"same_factory_context_identity\":%s,\"context_alias_allowed\":true,\"fresh_project_part_association_verified\":true}",(unsigned long long)windows.rows[a.windowIndex].window,(unsigned long long)(windows.rows[a.windowIndex].owner-16),a.adapterIndex,(unsigned long long)a.viewContext,(unsigned long long)(uintptr_t)primary,(unsigned long long)a.track,a.sameContext?"true":"false");}
 fprintf(f,"]}");cleanup();
}
