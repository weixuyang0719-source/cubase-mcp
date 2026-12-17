#include "bridge-edit-ambient.hpp"
// Track model selection consumed by original PTrackList caller378e190.
static void writeOverviewMixerLinks(FILE*, const project_track_tree::Frame&);
namespace project_track_row_selection {
static void refs(FILE*f,const project_track_tree::Frame&a,bool unknown){fputc('[',f);bool comma=false;for(auto&n:a.nodes)if(n.track&&(unknown?!n.selection.known:n.selection.known&&n.selection.selected)){if(comma)fputc(',',f);comma=true;fprintf(f,"\"%llx\"",(unsigned long long)n.id);}fputc(']',f);}
static void operation(FILE*f,const char*arg,bool overview=false){project_track_tree::RowScope view;unsigned pid=0;unsigned long long root=0;int n=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx%n",&pid,&root,&n)!=2||!n||(!overview && !view.parse(arg+n))||(overview && strcmp(arg+n,":mixer=0")&&strcmp(arg+n,":mixer=1"))||!pid||!root||pid!=GetCurrentProcessId()){controlError(f,"explicit_current_PID_root_required");return;}auto project=currentProjectOwned();if(!project||(uintptr_t)project!=root){if(project)project->release();controlError(f,"expected_active_root_mismatch_no_track_selection_read");return;}
 const char*error=nullptr;void*h=checkedProjectHistory(project,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto undo=h?bridge_edit::top<Entry>(h):nullptr;auto redo=h?bridge_edit::redo<Entry>(h):nullptr;bool busy=h?bridge_edit::historyBusy(slot<Flag>(h,14)(h)):true;
 // D81. Each full walk calls copiedEventName for every track and Part.
 // Keep only page metadata within one fresh walk, never around history,
 // the other snapshot, mixer links, JSON output, or the message loop.
 auto captureRows=[&]{
  project_track_tree::Frame frame;
  if(view.view==project_track_tree::RowScope::Tracks)return project_track_tree::captureOwners(project);
  auto projection=view; // reset the page ordinal independently on both reads
  auto walk=[&]{
   NativeRegionCacheScope regions;
   if(projection.view==project_track_tree::RowScope::All)frame=project_track_tree::capture(project,true);
   else frame=project_track_tree::captureTrackRows(project,true,false,&projection);
  };
  if(!nativeGuardedWindow(walk,"track_row_selection_read_fault")){
   frame=project_track_tree::Frame{};
   frame.complete=false;
   frame.error="track_row_selection_read_fault";
  }
  return frame;
 };
 auto a=captureRows();
 auto b=overview ? project_track_tree::Frame{} : captureRows();
 auto active=currentProjectOwned();bool rootSame=active&&active==project;if(active)active->release();bool historySame=h&&checkedProjectHistory(project,&error)==h&&bridge_edit::top<Entry>(h)==undo&&bridge_edit::redo<Entry>(h)==redo&&bridge_edit::historyBusy(slot<Flag>(h,14)(h))==busy;bool stable=overview || project_track_tree::same(a,b),known=true;unsigned tracks=0;for(auto&x:a.nodes)if(x.track){++tracks;if(!x.selection.known)known=false;}bool complete=a.complete&&b.complete&&stable&&rootSame&&historySame&&known;
 // Compare full classification and ordinal evidence before removing out-of-view nodes.
 if(view.view==project_track_tree::RowScope::Page||view.view==project_track_tree::RowScope::Midi)view.project(a);
 view.describe(f);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"active_root_unchanged\":%s,\"history_unchanged\":%s,\"two_track_snapshots_stable\":%s,\"formal_track_traversal_complete\":%s,\"selected_set_complete\":%s,\"track_count\":%u,\"selected_track_refs\":",complete?"true":"false",pid,root,rootSame?"true":"false",historySame?"true":"false",(!overview&&stable)?"true":"false",a.complete&&b.complete?"true":"false",complete?"true":"false",tracks);refs(f,a,false);fputs(",\"unknown_selection_track_refs\":",f);refs(f,a,true);fputs(",\"tracks\":[",f);bool comma=false;auto base=(uintptr_t)GetModuleHandleW(nullptr);for(auto&x:a.nodes)if(x.track){if(comma)fputc(',',f);comma=true;auto&s=x.selection;fprintf(f,"{\"track_ref\":\"%llx\",\"selection_known\":%s,\"selected\":",(unsigned long long)x.id,s.known?"true":"false");if(s.known)fputs(s.selected?"true":"false",f);else fputs("null",f);fprintf(f,",\"formal_primary_ref\":\"%llx\",\"getter_rva\":",(unsigned long long)s.primary);if(s.getter>=base)fprintf(f,"\"%llx\"",(unsigned long long)(s.getter-base));else fputs("null",f);fputs(",\"error\":",f);jsonString(f,s.error);fputc('}',f);}fprintf(f,"],\"node_count\":%zu,\"tree\":",a.nodes.size());project_track_tree::emit(f,a);fputs(",\"error\":",f);jsonString(f,!rootSame?"active_project_changed":!historySame?"native_history_changed":a.error?a.error:b.error?b.error:!stable?"track_tree_or_selection_changed":!known?"some_track_selection_unknown":nullptr);if (overview) {
  fprintf(f,",\"overview_history\":{\"undo_entry\":\"%llx\",\"redo_entry\":\"%llx\",\"inhibited_or_active_group\":%s},\"overview_mixer_links\":",
      (unsigned long long)(uintptr_t)undo,(unsigned long long)(uintptr_t)redo,busy?"true":"false");
  if (complete && !strcmp(arg+n,":mixer=1")) writeOverviewMixerLinks(f,a);
  else fputs("null",f);
 }fputs(",\"scope\":\"formal_project_track_model_selection_not_Part_or_Mixer_selection\",\"current_main_track_observed\":false,\"UI_visible_or_collapsed_observed\":false,\"linked_mixer_selection_observed\":false,\"persistent_identity\":false,\"write_supported\":false,\"native_edit_calls\":0,\"Note_CC_payload_reads\":0,\"selection_changed\":false}",f);project->release();}
}
