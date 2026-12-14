#include "piano-selection-actions-core.hpp"
namespace piano_selection_actions {
struct Request{unsigned pid=0;uintptr_t root=0;char actionName[8]{},token[33]{};Action action=Action::All;FormalEditorSelectionRequest selection;std::string selector;};
static bool parse(const char*text,Request&r,bool apply){unsigned long long root=0;int used=0;if(!text||strlen(text)>=4096||sscanf(text,"expected_pid=%u:expected_root=%llx:action=%7[a-z]:preview=%32[0-9a-z_]:%n",&r.pid,&root,r.actionName,r.token,&used)!=4||!used||!r.pid||!root||!parseAction(r.actionName,r.action)||(apply?strlen(r.token)!=32:strcmp(r.token,"read_current")))return false;
 if(apply)for(auto c:r.token)if(c&&!(c>='0'&&c<='9')&&!(c>='a'&&c<='f'))return false;
 r.root=root;r.selector=text+used;if(!parseFormalEditorSelectionRequest(r.selector.c_str(),false,r.selection))return false;r.selection.mode=FormalSelectionMode::Replace;return true;}
struct Preview{Request request;std::unique_ptr<FormalEditorSelectionSession>session;Summary summary;std::string token;ULONGLONG tick=0;};
static std::unique_ptr<Preview>preview;static uint64_t serial=0;
static bool projectMatches(const Request&r){auto*p=currentProjectOwned();bool okay=r.pid==GetCurrentProcessId()&&p&&(uintptr_t)p==r.root;if(p)p->release();return okay;}
static void emitSummary(FILE*f,const Summary&s,const FormalSelectionPlan&p){fprintf(f,"\"domain_row_count\":%u,\"domain_unique_event_count\":%u,\"before_selected_unique_count\":%u,\"target_selected_unique_count\":%u,\"planned_native_mutation_calls\":%u,\"no_op\":%s,\"empty_domain\":%s,\"native_scope_row_limit\":512,\"native_member_limit\":128,\"arbitrary_project_all_selection_claimed\":false,",s.domainRows,s.domainUnique,s.beforeSelected,s.targetUnique,p.count,p.count?"false":"true",s.domainRows?"false":"true");}
static void operation(FILE*f,const char*text,bool apply){if(preview&&GetTickCount64()-preview->tick>30000)preview.reset();Request r;if(!parse(text,r,apply)||!projectMatches(r)){controlError(f,"fresh_explicit_PID_root_Part_view_scope_domain_action_required_no_selection_setter");return;}
 if(formalEditorSelectionReceipt){controlError(f,"finish_owned_editor_selection_receipt_before_new_selection_action_no_setter");return;}
 if(!apply){auto v=std::make_unique<Preview>();v->request=r;v->session=std::make_unique<FormalEditorSelectionSession>();auto&s=*v->session;
  if(!s.initialize(r.selection,true)||!s.allKnown||!s.fullPayload||!s.scopeGuard()){fputs("\"native_scope_row_limit\":512,\"native_member_limit\":128,\"native_mutation_calls\":0,\"enumeration_complete\":false,\"no_truncation\":true,\"next_step\":\"Reduce editor membership or open a smaller explicit Part editor; narrowing domain alone may not reduce full-member proof limits. Never chunk this atomic selection action or treat partial enumeration as Select All\",",f);controlError(f,s.error?s.error:"complete_known_scope_payload_required_no_setter");return;}
  if(!prepare(s.scopeRows,s.scopeCount,r.action,r.selection.scope,r.selection.domain,s.plan,v->summary)){controlError(f,v->summary.error);return;}
  char token[33];v->tick=GetTickCount64();snprintf(token,sizeof(token),"%016llx%016llx",(unsigned long long)v->tick,(unsigned long long)++serial);v->token=token;
  fprintf(f,"\"ok\":true,\"read_only\":true,\"enumeration_complete\":true,\"all_member_count\":%u,\"all_member_event_count\":%u,\"scope_row_count\":%u,\"action\":\"%s\",\"selection_domain\":\"%s\",\"preview_token\":\"%s\",\"preview_TTL_ms\":30000,",s.memberCount,s.rowCount,s.scopeCount,r.actionName,formalSelectionDomainName(r.selection.domain),token);emitSummary(f,v->summary,s.plan);fputs("\"native_mutation_calls\":0,\"receipt_retained\":false,\"selection_rows\":",f);formalEmitSelectionRows(f,s.scopeRows,s.scopeCount);fputs(",\"before_all_member_rows\":",f);formalEmitSelectionRows(f,s.all,s.rowCount);fputs(",\"preview_is_write_authorization\":false,\"unknown_payload_unassessed\":false}",f);preview=std::move(v);return;
 }
 if(!preview||preview->token!=r.token||preview->request.pid!=r.pid||preview->request.root!=r.root||preview->request.action!=r.action||preview->request.selector!=r.selector||GetTickCount64()-preview->tick>30000){controlError(f,"exact_current_selection_preview_required_no_setter");return;}
 auto&s=*preview->session;GrowVec<FormalSelectionEvent> now;
 if(!projectMatches(r)||!s.scopeGuard()||!s.readAllSelection(now)||!sameExpected(s.all,now,s.rowCount)){preview.reset();controlError(f,"selection_membership_payload_or_expected_selection_changed_refresh_preview_no_setter");return;}
 fprintf(f,"\"semantic_selection_action\":\"%s\",\"expected_preview_selection_matched\":true,\"enumeration_complete\":true,",r.actionName);emitSummary(f,preview->summary,s.plan);auto owned=std::move(preview->session);preview.reset();executePreparedFormalEditorEventSelection(f,std::move(owned),r.selection);
}
}

static void pianoSelectionActionsCleanup(const char*){piano_selection_actions::preview.reset();}
static void pianoSelectionActionsProjectChanged(uintptr_t root){auto&p=piano_selection_actions::preview;if(!p)return;if(p->request.root!=root||GetTickCount64()-p->tick>30000){p.reset();return;}FormalEditorOwnedSource current;auto&s=*p->session;if(!formalLocateOwnedSource(s.binding.image,p->request.selection.view,(uintptr_t)s.anchorPrimary,current)||!sameFormalOwnedGraph(s.source,current))p.reset();}
