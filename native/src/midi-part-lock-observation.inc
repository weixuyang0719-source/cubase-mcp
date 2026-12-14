#include "part-native-lock-state.hpp"
namespace midi_part_lock_observation {
struct Target{uintptr_t id=0;std::vector<unsigned>path;};
struct Request{unsigned pid=0;uintptr_t root=0;std::vector<Target>targets;};
struct Row{Target target;uintptr_t parent=0;std::wstring name;bool nameKnown=false;BridgeUnknown*heldPrimary=nullptr;part_native_lock_state::State state;
 ~Row(){if(heldPrimary)heldPrimary->release();}};
static bool parse(const char*arg,Request&r){
 unsigned long long root=0;char targets[2049]{};int n=0;
 if(!arg||strlen(arg)>2200||sscanf(arg,"expected_pid=%u:expected_root=%llx:targets=%2048s%n",&r.pid,&root,targets,&n)!=3||arg[n]||!r.pid||!root)return false;
 r.root=root;std::string raw=targets;size_t at=0;
 while(at<raw.size()){
  size_t end=raw.find(';',at);if(end==std::string::npos)end=raw.size();auto item=raw.substr(at,end-at);auto sep=item.find('@');
  if(sep==std::string::npos||!sep||sep>16||r.targets.size()>=16)return false;
  auto id=item.substr(0,sep);for(char c:id)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
  Target t;t.id=(uintptr_t)strtoull(id.c_str(),nullptr,16);char canonical[32];snprintf(canonical,sizeof(canonical),"%llx",(unsigned long long)t.id);
  if(!t.id||id!=canonical||!midi_part_create::pathParse(item.substr(sep+1),t.path))return false;
  for(auto&x:r.targets)if(x.id==t.id)return false;r.targets.push_back(std::move(t));at=end+1;if(end!=raw.size()&&at==raw.size())return false;
 }
 char prefix[128];snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:targets=",r.pid,root);
 return !r.targets.empty()&&std::string(arg)==std::string(prefix)+raw;
}
using Rows=std::vector<std::unique_ptr<Row>>;
static Rows capture(const Request&r,const project_track_tree::Frame&frame){
 Rows rows;uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);
 for(auto&t:r.targets){auto row=std::make_unique<Row>();row->target=t;const project_track_tree::Node*node=nullptr;unsigned hits=0;
  for(auto&n:frame.nodes)if(n.id==t.id&&n.path==t.path){node=&n;++hits;}
  row->state.error="fresh_unique_concrete_MIDI_Part_ID_path_required";
  if(hits==1&&node&&!node->track&&node->type.verified&&!strcmp(node->type.type->kind,"midi_part")){
   row->parent=node->parent;row->name=node->name;row->nameKnown=node->nameKnown;
   row->heldPrimary=normalLeftPrimary((BridgeUnknown*)node->id,(const unsigned char*)base);
   if(row->heldPrimary&&(uintptr_t)row->heldPrimary==node->type.primary){
    row->state=part_native_lock_state::capture(base,node->id,nativeWindowContextRead);
    if(row->state.complete&&row->state.primary!=(uintptr_t)row->heldPrimary){row->state.complete=false;row->state.error="formal_Part_primary_and_lock_role_mismatch";}
   }else row->state.error="held_formal_Part_primary_unavailable_or_changed";
  }
  rows.push_back(std::move(row));
 }
 return rows;
}
static void emitRow(FILE*f,const Row&row,bool known,const char*error){
 fprintf(f,"{\"part_id\":\"%llx\",\"part_path\":[",(unsigned long long)row.target.id);
 for(size_t i=0;i<row.target.path.size();++i)fprintf(f,"%s%u",i?",":"",row.target.path[i]);
 fputs("],\"name\":",f);emitRenameWideJson(f,row.nameKnown?row.name.c_str():nullptr);
 fputs(",\"parent_event_ref\":",f);if(row.parent)fprintf(f,"\"%llx\"",(unsigned long long)row.parent);else fputs("null",f);
 fprintf(f,",\"known\":%s,\"native_any_locked\":",known?"true":"false");if(known)fputs(row.state.anyLocked?"true":"false",f);else fputs("null",f);
 fputs(",\"native_attribute_mask\":",f);if(known)fprintf(f,"%u",row.state.nativeAttributeMask);else fputs("null",f);
 fputs(",\"position_locked\":null,\"length_locked\":null,\"other_locked\":null,\"UI_attribute_mapping_runtime_verified\":false,\"effective_move_allowed\":null,\"effective_delete_allowed\":null,\"track_lock_assessed\":false,\"error\":",f);jsonString(f,error);fputc('}',f);
}
}
static void inspectMidiPartLockState(FILE*f,const char*arg){
 using namespace midi_part_lock_observation;Request r;
 if(!parse(arg,r)||r.pid!=GetCurrentProcessId()){controlError(f,"explicit_current_PID_root_Part_IDs_and_paths_required");return;}
 auto project=currentProjectOwned();if(!project||(uintptr_t)project!=r.root){if(project)project->release();controlError(f,"expected_active_project_mismatch_no_lock_read");return;}
 auto before=project_track_tree::capture(project);auto first=capture(r,before);auto after=project_track_tree::capture(project);auto second=capture(r,after);
 auto active=currentProjectOwned();bool sameRoot=active==project;if(active)active->release();
 bool treeStable=sameRoot&&project_track_tree::same(before,after),complete=treeStable;std::vector<bool>known;
 for(size_t i=0;i<first.size();++i){bool ok=treeStable&&first[i]->parent==second[i]->parent&&first[i]->nameKnown==second[i]->nameKnown&&first[i]->name==second[i]->name&&part_native_lock_state::same(first[i]->state,second[i]->state);known.push_back(ok);complete&=ok;}
 fprintf(f,"\"ok\":%s,\"read_only_project\":true,\"root_unchanged\":%s,\"two_formal_trees_stable\":%s,\"target_lock_states_complete\":%s,\"Part_payloads_traversed\":false,\"history_command_called\":false,\"selection_changed_by_tool\":false,\"lock_setter_called\":false,\"receipt_modified\":false,\"saved\":false,\"targets\":[",complete?"true":"false",sameRoot?"true":"false",treeStable?"true":"false",complete?"true":"false");
 for(size_t i=0;i<first.size();++i){if(i)fputc(',',f);const char*error=known[i]?nullptr:!treeStable?"project_or_tree_changed_or_incomplete":first[i]->state.error?first[i]->state.error:second[i]->state.error?second[i]->state.error:"target_lock_flags_or_identity_changed";emitRow(f,*second[i],known[i],error);}
 fputs("],\"verification_scope\":\"native_Part_lock_mask_static_profile_two_current_reads_not_UI_axis_or_track_policy\",\"error\":",f);jsonString(f,complete?nullptr:"one_or_more_lock_targets_unknown_read_only_partial_result");fputc('}',f);first.clear();second.clear();project->release();
}
