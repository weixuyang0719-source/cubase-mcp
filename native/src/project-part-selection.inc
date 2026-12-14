#include "project-routing-views-snapshot.hpp"
// Include after editor-owned-selection-views.inc (fresh Part, primary QI, window/owned-unit helpers).
#include "project-part-selection.hpp"
static void emitProjectTrackSelectionMetadata(FILE*f,uintptr_t b,uintptr_t view){
 auto m=project_part_selection::trackMetadata(b,view,nativeWindowContextRead);
 fprintf(f,"{\"view_token\":\"%llx\",\"role\":\"PTrackViewList\",\"formal_role_verified\":%s,\"cached_owner_binding_verified\":%s,\"model_token\":\"%llx\",\"factory_token\":\"%llx\",\"store_token\":\"%llx\",\"store_vtable_rva\":\"%llx\",\"model_flags\":%u,\"model_mode\":%u,\"cached_count_raw\":%d,\"cached_count_is_authoritative\":false,\"selected_items_enumerated\":false,\"error\":",(unsigned long long)view,m.role?"true":"false",m.ownerBinding?"true":"false",(unsigned long long)m.model,(unsigned long long)m.factory,(unsigned long long)m.store,(unsigned long long)(m.storeVT>=b?m.storeVT-b:0),m.flags,m.mode,m.cachedCount);if(m.error)fprintf(f,"\"%s\"",m.error);else fputs("null",f);fputc('}',f);
}
static void inspectProjectPartSelection(FILE*f,const char*arg){
 MidiNoteReadArgument req{};
 if(!arg||strncmp(arg,"part_path=",10)||strchr(arg,':')||!midiNoteReadArgument(arg,&req)||!req.hasPartPath){controlError(f,"one_explicit_fresh_part_path_required");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);uintptr_t b=(uintptr_t)host;
 if(!midiPartConcreteLayout(host)||!nativeWindowContextBinary(b)||!project_part_selection::profile(b,nativeWindowContextRead)){controlError(f,"unsupported_project_part_selection_binary");return;}
 auto project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
 MidiCensusFind part;BridgeUnknown*primary=nullptr;
 auto cleanup=[&]{if(primary)primary->release();releaseMidiCensusFind(part);project->release();};
 if(!midiNoteTimeResolve(project,req,part)||!midiPartConcreteRole(part.event,host)){controlError(f,"fresh_concrete_part_resolution_failed");cleanup();return;}
 unsigned char iid[16];memcpy(iid,host+0x7794438,16);
 if(part.event->query(iid,(void**)&primary)!=OK||!primary){controlError(f,"fresh_part_primary_qi_failed");cleanup();return;}
 auto selected=project_part_selection::partFlag(b,(uintptr_t)primary,(uintptr_t)part.event,nativeWindowContextRead,[](uintptr_t p,uintptr_t fn,bool&value){using F=bool(*)(void*);value=((F)fn)((void*)p);return true;});
 native_window_context::Result windows;bool tree=native_window_context::acquire(b,nativeWindowContextRead,windows);
 auto fresh=currentProjectOwned();bool same=fresh&&fresh==project;if(fresh)fresh->release();
 MidiCensusFind verify;bool partSame=same&&midiNoteTimeResolve(project,req,verify)&&verify.event==part.event;releaseMidiCensusFind(verify);
 if(!selected.known||!partSame){controlError(f,selected.error?selected.error:"fresh_part_project_identity_changed");cleanup();return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"part_id\":\"%llx\",\"part_primary_token\":\"%llx\",\"part_primary_selected_known\":true,\"part_primary_selected\":%s,\"selected_getter_rva\":\"31a5bb0\",\"part_flag_is_not_note_selection\":true,\"native_selection_created\":false,\"native_lazy_getters_called\":false,\"all_Project_selected_objects_enumerated\":false,\"Repeat_acceptor_verified\":false,\"window_tree_available\":%s,\"roots\":[",(unsigned long long)part.event,(unsigned long long)primary,selected.selected?"true":"false",tree?"true":"false");
 bool comma=false;unsigned found=0,unknownUnits=0;
 if(tree)for(unsigned wi=0;wi<windows.count;++wi){const auto&w=windows.rows[wi];if(w.ownerVt!=b+0x60f6150&&w.ownerVt!=b+0x62c5650)continue;
  uintptr_t qiMethod=0;if(!nativeWindowContextRead(w.ownerVt,&qiMethod,8)||qiMethod!=b+(w.ownerVt==b+0x60f6150?0x290a4b4:0x3790bf8))continue;
  BridgeUnknown*root=nullptr;Result qr=((BridgeUnknown*)w.owner)->query(iid,(void**)&root);if(qr!=OK||!root){if(root)root->release();continue;}
  uintptr_t rootVT=0;bool role=nativeWindowContextRead((uintptr_t)root,&rootVT,8);UnitOwnedList units{};uintptr_t current=0;bool complete=false;const char*error=nullptr;
  if(role&&w.ownerVt==b+0x60f6150){auto own=project_part_selection::readFocusOwnedUnits(b,(uintptr_t)root,nativeWindowContextRead);units=own.units;current=own.current;complete=own.complete;error=own.error;}
  else if(role&&rootVT==b+0x62c53c8){EditorOwnedViews own;complete=readEditorOwnedViews(b,(uintptr_t)root,nativeWindowContextRead,own);error=own.error;current=own.current;if(complete){units.count=own.count;for(int i=0;i<own.count;++i){units.rows[i].object=own.rows[i].object;units.rows[i].vtable=own.rows[i].vtable;}}}
  else error="window_owner_primary_role_mismatch";
  if(comma)fputc(',',f);comma=true;
  fprintf(f,"{\"window_token\":\"%llx\",\"owner_token\":\"%llx\",\"formal_QI_primary_token\":\"%llx\",\"primary_vtable_rva\":\"%llx\",\"root_role\":\"%s\",\"owned_units_complete\":%s,\"owned_unit_count\":%d,\"error\":",(unsigned long long)w.window,(unsigned long long)w.owner,(unsigned long long)root,(unsigned long long)(rootVT>=b?rootVT-b:0),w.ownerVt==b+0x60f6150?"FocusControllerAwareTimeEditController_not_Project_inference":"modern_MTime_wrapper_not_Note_selection_inference",complete?"true":"false",complete?units.count:0);if(error)fprintf(f,"\"%s\"",error);else fputs("null",f);
  fputs(",\"units\":[",f);
  if(complete)for(int ui=0;ui<units.count;++ui){auto&u=units.rows[ui];if(ui)fputc(',',f);ProjectRoutingViewsSnapshot views;bool sub=captureProjectRoutingViewsSnapshot(b,u.object,(uintptr_t)root,nativeWindowContextRead,views);
   fprintf(f,"{\"unit_token\":\"%llx\",\"unit_vtable_rva\":\"%llx\",\"current_owned_unit\":%s,\"exact_unit_tree_read\":%s,\"owned_view_snapshot_complete\":%s,\"context_snapshot_complete\":%s,\"error\":",(unsigned long long)u.object,(unsigned long long)(u.vtable>=b?u.vtable-b:0),u.object==current?"true":"false",sub&&views.modernFull?"true":"false",sub?"true":"false",sub&&views.modernFull?"true":"false");if(!sub){++unknownUnits;fprintf(f,"\"%s\"",views.error);}else fputs("null",f);fputs(",\"track_views\":[",f);bool vc=false;
   if(u.vtable==b+0x62e7038){emitProjectTrackSelectionMetadata(f,b,u.object);vc=true;++found;}
   if(sub)for(int vi=0;vi<views.views.count;++vi)if(views.views.rows[vi].vtable==b+0x62e7038){if(vc)fputc(',',f);emitProjectTrackSelectionMetadata(f,b,views.views.rows[vi].object);vc=true;++found;}
   fputs("]}",f);
  }
  fputs("]}",f);root->release();root=nullptr;
 }
 fprintf(f,"],\"PTrackViewList_matches\":%u,\"unsupported_unit_roles\":%u,\"discovery_scope\":\"fresh_native_windows_formal_owner_QI_owned_edit_units_and_their_owned_views_only\",\"discovery_is_exhaustive_all_GUI_components\":false,\"undo_kind\":\"NA_read_only_part_flag_and_owned_tree\"}",found,unknownUnits);cleanup();
}
