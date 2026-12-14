#include "bridge-edit-ambient.hpp"
static bool noteExpressionFixtureForeignPending();
#include "note-expression-fixture-stage.hpp"

namespace note_expression_pan_fixture {

struct State{unsigned pid=0;uintptr_t root=0,part=0,note=0,beforeTop=0,beforeRedo=0,ownedTop=0;unsigned long long serial=0;MidiNoteReadArgument selector;note_expression_census::Frame before,after;note_expression_fixture_plan::Plan plan;bool stageOK=false,attempted=false,afterKnown=false,owned=false,unknown=false;};

static std::shared_ptr<State> current;static unsigned long long serial=0;

static bool pendingUnknown(){return current&&current->unknown;}

static bool fresh(State&s,note_expression_census::Frame&out){auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=s.root||s.pid!=GetCurrentProcessId()){if(p)p->release();return false;}MidiCensusFind find;bool resolved=midiNoteTimeResolve(p,s.selector,find)&&(uintptr_t)find.event==s.part;

 if(resolved){auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto a=note_expression_census::capture(p,find,h),b=note_expression_census::capture(p,find,h);resolved=a.complete&&b.complete&&note_expression_census::same(a,b);if(resolved)out=std::move(a);}releaseMidiCensusFind(find);p->release();return resolved;}

static bool protectedAndExpected(const State&s,const note_expression_census::Frame&a){using namespace note_expression_census;auto&b=s.before;if(!a.complete||!b.complete||a.notes.size()!=b.notes.size()||!midiUnifiedEqual(*b.part,*a.part))return false;

 Frame oldOther,newOther;oldOther.complete=newOther.complete=true;*oldOther.part=*b.part;*newOther.part=*b.part;int matched=0;

 for(size_t i=0;i<b.notes.size();++i){auto&x=b.notes[i];auto&y=a.notes[i];if(x.id!=y.id)return false;

  if(x.id==s.note){++matched;if(x.contents||x.count||!y.complete||!y.contentsComplete||y.contents!=s.plan.noteData||y.count!=2||x.attributes!=y.attributes||x.flags!=y.flags||!bits(x.native,y.native)||!bits(x.length,y.length)||!note_native_attributes::same(x.attributeFrame,y.attributeFrame))return false;

   if(y.first<0||y.first+1>=(int)a.points.size())return false;auto&container=a.points[y.first];auto&leaf=a.points[y.first+1];

   if(container.kind!=4||!container.complete||container.id!=s.plan.stream+0x20||container.parent!=-1||container.contents!=s.plan.streamData||leaf.kind!=3||!leaf.complete||leaf.id!=s.plan.leaf+0x20||leaf.parent!=y.first||leaf.nativeParameter!=1||leaf.word!=0||leaf.value!=0.5||leaf.native!=0||leaf.curve||leaf.contents)return false;

  }else{auto xx=x,yy=y;xx.first=(int)oldOther.points.size();yy.first=(int)newOther.points.size();oldOther.notes.push_back(xx);newOther.notes.push_back(yy);

   for(int j=0;j<x.count;++j){auto q=b.points[x.first+j];if(q.parent>=0)q.parent-=x.first;oldOther.points.push_back(q);}for(int j=0;j<y.count;++j){auto q=a.points[y.first+j];if(q.parent>=0)q.parent-=y.first;newOther.points.push_back(q);}}

 }

 return matched==1&&same(oldOther,newOther);

}

static bool boundary(const std::shared_ptr<State>&s,int phase){note_expression_census::Frame frame;if(!fresh(*s,frame))return false;

 if(phase==0){bool ok=s->stageOK&&note_expression_census::same(s->before,frame);if(ok)s->attempted=true;return ok;}

 if(phase==1){bool ok=protectedAndExpected(*s,frame);s->after=std::move(frame);s->afterKnown=true;return ok;}

 if(phase==2)return s->afterKnown&&note_expression_census::same(s->after,frame);

 if(phase==3)return note_expression_census::same(s->before,frame);return false;}

static bool parseControl(const char*arg,unsigned&pid,unsigned long long&root,unsigned long long&token){int used=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:receipt_serial=%llu%n",&pid,&root,&token,&used)!=3||!used||arg[used]||!pid||!root||!token)return false;char canonical[160];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:receipt_serial=%llu",pid,root,token);return !strcmp(canonical,arg);}

static void create(FILE*f,unsigned long long request,const char*arg){unsigned pid=0;unsigned long long root=0,part=0,note=0;char path[128]{};int used=0;

 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx:note_id=%llx%n",&pid,&root,path,&part,&note,&used)!=5||!used||arg[used]||!root||!part||!note||pid!=GetCurrentProcessId()){controlError(f,"fresh_explicit_PID_root_Part_Note_identity_required");return;}

 char canonical[256];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:part_path=%s:part_id=%llx:note_id=%llx",pid,root,path,part,note);if(strcmp(canonical,arg)){controlError(f,"canonical_one_shot_fixture_scope_required");return;}

 if(noteExpressionFixtureForeignPending()||pendingUnknown()){controlError(f,"pending_receipt_must_be_resolved_before_one_shot_fixture");return;}

 auto s=std::make_shared<State>();s->pid=pid;s->root=(uintptr_t)root;s->part=(uintptr_t)part;s->note=(uintptr_t)note;s->serial=++serial;char selector[192];snprintf(selector,sizeof(selector),"part_path=%s:part_id=%llx",path,part);

 if(!midiNoteReadArgument(selector,&s->selector)||!fresh(*s,s->before)){controlError(f,"one_shot_complete_stable_before_storage_required");return;}

 bool target=false;for(auto&n:s->before.notes)if(n.id==s->note)target=n.complete&&!n.contents&&!n.count;if(!target){controlError(f,"one_shot_exact_current_Note_requires_empty_native_contents");return;}

 auto*p=currentProjectOwned();const char*error=nullptr;auto*history=p?checkedProjectHistory(p,&error):nullptr;using Entry=void*(*)(void*);using Flag=bool(*)(void*);

 if(!p||(uintptr_t)p!=s->root||!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){if(p)p->release();controlError(f,"one_shot_fresh_root_history_required");return;}

 s->beforeTop=(uintptr_t)bridge_edit::top<Entry>(history);s->beforeRedo=(uintptr_t)bridge_edit::redo<Entry>(history);p->release();

 NativePlannedTypedFieldAdapter adapter;

 adapter.qualify=[s](const MidiUnifiedSnapshot&b,const MidiNoteBatchItem*items,int count){auto*x=midiUnifiedExtra(b,s->note);return count==1&&items[0].eventId==s->note&&x&&x->kind==MidiUnifiedNote&&midiUnifiedEqual(*s->before.part,b);};

 adapter.stage=[s](BridgeUnknown*const*events,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h){auto*p=currentProjectOwned();MidiNoteBatchStage result;if(!p||(uintptr_t)p!=s->root){if(p)p->release();result.error="one_shot_root_changed_before_stage";return result;}result=stageNoteExpressionFactoryPan(events[0],context,edit,h,p,&s->plan);p->release();s->stageOK=!result.error&&result.targets==1&&result.commands==3;return result;};

 adapter.units="factory normalized Pan0.5; raw native parameter1; no VST3 mapping";adapter.scope="single_explicit_Note_original_factory_Pan_OneShot_with_owned_Undo";
 adapter.effect=[](const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){return midiUnifiedEqual(b,a);};adapter.emit=[](FILE*f,const MidiUnifiedSnapshot&s){fputs("[]",f);};

 MidiNoteBatchRequest source;source.part=s->selector;source.count=1;source.items[0].eventId=s->note;current=s;

 fprintf(f,"\"note_expression_fixture_serial\":%llu,\"fixture_kind\":\"original_factory_Pan_OneShot_single_explicit_Note\",\"selection_or_focus_used\":false,\"global_preset_dispatch_called\":false,",s->serial);

 runNativePlannedNotesBatchTransaction(f,request,source,false,s->before.part.get(),[s](int phase){return boundary(s,phase);},false,false,&adapter);

 auto&r=nativePlannedNoteBatchReceipt;s->owned=s->attempted&&r.valid&&r.projectToken==s->root&&r.partId==s->part;s->ownedTop=s->owned?r.topToken:0;s->unknown=s->attempted&&!s->owned;if(!s->attempted)current.reset();

}

static void control(FILE*f,const char*arg,int mode){unsigned pid=0;unsigned long long root=0,token=0;if(!parseControl(arg,pid,root,token)||!current||current->pid!=pid||current->root!=(uintptr_t)root||current->serial!=token||pid!=GetCurrentProcessId()){controlError(f,"exact_current_one_shot_fixture_receipt_required");return;}auto s=current;auto*p=currentProjectOwned();bool rootMatches=p&&(uintptr_t)p==s->root;if(p)p->release();if(!rootMatches){controlError(f,"one_shot_receipt_project_not_active");return;}

 auto&r=nativePlannedNoteBatchReceipt;bool owned=s->owned&&r.valid&&r.projectToken==s->root&&r.partId==s->part&&r.topToken==s->ownedTop;

 if(mode==1){if(!owned){controlError(f,"one_shot_owned_history_unavailable_unknown_not_retried");return;}undoNativePlannedNotesBatchEdit(f);if(!r.valid)current.reset();return;}

 note_expression_census::Frame freshFrame;bool complete=fresh(*s,freshFrame),baseline=complete&&note_expression_census::same(s->before,freshFrame),after=complete&&s->afterKnown&&note_expression_census::same(s->after,freshFrame);

 bool baselineHistory=false;const char*err=nullptr;p=currentProjectOwned();auto*history=p?checkedProjectHistory(p,&err):nullptr;using Entry=void*(*)(void*);using Flag=bool(*)(void*);if(p&&history)baselineHistory=(uintptr_t)p==s->root&&(uintptr_t)bridge_edit::top<Entry>(history)==s->beforeTop&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));if(p)p->release();

 bool released=mode==2&&s->unknown&&baseline&&baselineHistory&&!r.valid;if(released)current.reset();

 fprintf(f,"\"ok\":%s,\"read_only\":%s,\"project_write\":false,\"receipt_metadata_mutation_requested\":%s,\"receipt_serial\":%llu,\"native_owned_receipt_matches\":%s,\"submission_uncertain\":%s,\"complete_current_storage\":%s,\"current_matches_observed_after\":%s,\"current_matches_original_storage\":%s,\"original_history_top_current\":%s,\"uncertainty_released_after_observed_restoration\":%s,\"Undo_called\":false,\"setter_called\":false}",(mode==0?complete:released)?"true":"false",mode==0?"true":"false",mode==2?"true":"false",token,owned?"true":"false",s->unknown?"true":"false",complete?"true":"false",after?"true":"false",baseline?"true":"false",baselineHistory?"true":"false",released?"true":"false");

}

}

