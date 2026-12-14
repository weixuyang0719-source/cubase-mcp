// Independent candidate: reuses only existing node and controller read interfaces.
// Include after mixer_scope_tree.inc and plugins-v2/controller_readonly.inc.
// Caller owns the mixer and supplies one fresh resolved channel on the GUI thread.
static void inspectMixerSectionParameterPage(FILE* f,void* channel,const char* section,int index,int offset,int limit,int childIndex=-1){
 using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
 if(!channel||!section||strcmp(section,"Strips")||index<0||index>255||offset<0||limit<1||limit>256||childIndex < -1||childIndex>7){fputs("\"ok\":false,\"error\":\"invalid_section_page\"}",f);return;}
 int count=slot<Count>(channel,10)(channel);if(count<0||count>512){fputs("\"ok\":false,\"error\":\"channel_children_out_of_bounds\"}",f);return;}
 void* group=nullptr;int matches=0;
 for(int i=0;i<count;++i){void* n=slot<Child>(channel,11)(channel,i);if(!n)continue;const char* name=slot<Name>(n,3)(n);if(name&&!strcmp(name,section)){group=n;++matches;}}
 if(matches!=1){fputs("\"ok\":false,\"error\":\"section_missing_or_ambiguous\"}",f);return;}
 int slots=slot<Count>(group,10)(group);if(slots<0||slots>256||index>=slots){fputs("\"ok\":false,\"error\":\"section_index_out_of_bounds\"}",f);return;}
 void* node=slot<Child>(group,11)(group,index);if(!node){fputs("\"ok\":false,\"error\":\"section_node_unavailable\"}",f);return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"index\":%d,\"offset\":%d,\"limit\":%d,\"section\":",index,offset,limit);emitScopeName(f,section);
 const char* kind=slot<Name>(node,3)(node);fputs(",\"node_kind\":",f);emitScopeName(f,kind);
 char keys[2][SCOPE_TREE_NAME_CAP+1]={{"actualName"},{"effectType"}};int budget=2048;
 fputs(",\"node_identity_parameters\":",f);emitScopeCandidates(f,node,keys,2,&budget);
 int children=slot<Count>(node,10)(node);if(children<0||children>512){fputs(",\"ok_children\":false,\"error_children\":\"children_count_invalid\"}",f);return;}
 fprintf(f,",\"reported_child_count\":%d,\"selected_controller_role\":",children);
 void* target=node;
 if(childIndex>=0){if(childIndex>=children){fputs("\"unavailable_child\",\"controller\":null}",f);return;}target=slot<Child>(node,11)(node,childIndex);fprintf(f,"\"child_%d\"",childIndex);}else fputs("\"section_node\"",f);
 if(!target){fputs(",\"controller\":null,\"target_available\":false}",f);return;}
 fputs(",\"target_kind\":",f);emitScopeName(f,slot<Name>(target,3)(target));
 fputs(",\"controller\":",f);pluginControllerReadonly(f,reinterpret_cast<BridgeUnknown*>(target),offset,limit);
 fputs(",\"one_controller_per_page\":true,\"runtime_status\":\"candidate_read_only_no_write\"}",f);
}