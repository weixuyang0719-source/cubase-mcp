#include "bridge-edit-ambient.hpp"
#include <array>
#include "piano-inspector-transpose-plan.hpp"
#include "piano-inspector-transpose-extended-pins.hpp"
#include "piano-inspector-reference-compensation.hpp"
#include "piano-inspector-transpose-pins.hpp"
// Original shared Transpose provider consumer; no replacement pitch writer.
namespace piano_inspector_transpose {
namespace L=piano_inspector_length;
using Request=L::Request;using Entry=piano_time::Entry;using Flag=piano_time::Flag;
struct Pitch{uintptr_t part=0,id=0;int16_t stored=0,reference=0,otherReference=0;};
struct ScaleTables{std::array<int32_t,128>mapping{},nearest{};bool enabled=false,known=false;};
static bool sameScale(const ScaleTables&a,const ScaleTables&b){return a.known&&b.known&&a.enabled==b.enabled&&a.mapping==b.mapping&&a.nearest==b.nearest;}
static piano_inspector_transpose_plan::Settings settings(const L::Config&c){auto&t=c.transpose;return {t.values[0].integer,t.values[1].integer,t.values[2].integer,t.values[5].integer,t.values[6].integer,t.values[7].integer,t.values[8].integer,t.values[3].integer!=0,t.values[4].integer!=0};}
static bool captureScale(uintptr_t b,const L::Config&config,ScaleTables&out){out={};auto s=settings(config);out.enabled=s.scaleCorrection;if(!out.enabled){out.known=true;return true;}
 if(!piano_inspector_transpose_extended_pins::profile(b,nativeWindowContextRead))return false;
 // Original1bfea80 never reads a vtable: it fills the caller-owned128-int table
 // at+10 using original scale definitions. This is owned scratch, not host fields.
 alignas(16)unsigned char scratch[0x410]{};using Init=void(*)(void*,int,int,int,int,int);((Init)(b+0x1bfd7a0))(scratch,s.scale,s.key,s.oldKey,s.oldScale,s.amount);
 memcpy(out.mapping.data(),scratch+0x10,0x200);using Nearest=int(*)(void*,int,int,int,int);
 for(int i=0;i<128;++i){out.nearest[i]=((Nearest)(b+0x1bfef80))(scratch,s.scale,i,s.key,0);if(out.mapping[i]< -1024||out.mapping[i]>1024||out.nearest[i]< -1024||out.nearest[i]>1024)return false;}
 out.known=true;return true;
}
struct Snapshot{L::Snapshot common;std::vector<Pitch>pitch;ScaleTables scales;bool complete=false;};
static piano_inspector_transpose_plan::Result predict(const Snapshot&s,const Pitch&p){auto x=settings(s.common.config);return piano_inspector_transpose_plan::predict(x,p.stored,p.reference,[&](int i){return s.scales.mapping[i];},[&](int i){return s.scales.nearest[i];});}
static bool samePitch(const std::vector<Pitch>&a,const std::vector<Pitch>&b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(a[i].part!=b[i].part||a[i].id!=b[i].id||a[i].stored!=b[i].stored||a[i].reference!=b[i].reference||a[i].otherReference!=b[i].otherReference)return false;return true;}
static bool same(const Snapshot&a,const Snapshot&b){return a.complete&&b.complete&&L::same(a.common,b.common)&&samePitch(a.pitch,b.pitch)&&sameScale(a.scales,b.scales);}
static const Pitch*find(const Snapshot&s,uintptr_t part,uintptr_t id){for(auto&x:s.pitch)if(x.part==part&&x.id==id)return &x;return nullptr;}
static bool captureOne(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Request&r,void*h,Snapshot&s){
 s={};if(!L::captureStable(c,p,r,h,s.common))return false;
 uintptr_t singleton=0;if(!nativeWindowContextRead(c.b+0x75d5b00,&singleton,8)||!singleton||(uintptr_t)p.transpose!=singleton+0x10)return false;
 for(auto&a:s.common.aux){Pitch q;q.part=a.part;q.id=a.id;uintptr_t primary=a.id-0x20,vt=0;
  if(!nativeWindowContextRead(primary+0xa0,&vt,8)||vt!=c.b+0x5f3be98||!nativeWindowContextRead(primary+0x62,&q.stored,2)||!nativeWindowContextRead(primary+0xe0,&q.reference,2)||!nativeWindowContextRead(primary+0xe2,&q.otherReference,2)||q.stored<0||q.stored>127)return false;s.pitch.push_back(q);}
 s.complete=c.fresh()&&captureScale(c.b,s.common.config,s.scales)&&c.fresh();return s.complete;
}
static bool capture(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Request&r,void*h,Snapshot&s){Snapshot z;return captureOne(c,p,r,h,s)&&captureOne(c,p,r,h,z)&&same(s,z);}
static void emit(FILE*f,const Snapshot&s){fputs("{\"common_complete_snapshot\":",f);L::emitSnapshot(f,s.common);fputs(",\"original_pitch_reference_storage\":[",f);for(size_t i=0;i<s.pitch.size();++i){auto&q=s.pitch[i];fprintf(f,"%s{\"part_id\":\"%llx\",\"event_id\":\"%llx\",\"stored_pitch\":%d,\"original_pitch_reference\":%d,\"other_pitch_reference_preserved\":%d}",i?",":"",(unsigned long long)q.part,(unsigned long long)q.id,int(q.stored),int(q.reference),int(q.otherReference));}fputs("],\"unit\":\"MIDI_semitones\",\"shared_singleton_join_verified\":true}",f);}
static bool journal(unsigned long long id,const char*phase,const Snapshot*s,const char*receipt){wchar_t path[1024];swprintf_s(path,L"%lspiano-inspector-transpose-journal.jsonl",bridgeDir);FILE*f=nullptr;_wfopen_s(&f,path,L"ab");if(!f)return false;fprintf(f,"{\"request\":%llu,\"phase\":",id);jsonString(f,phase);fputs(",\"receipt_id\":",f);jsonString(f,receipt);fputs(",\"snapshot\":",f);if(s)emit(f,*s);else fputs("null",f);fputs("}\n",f);bool ok=pluginJournalCommit(f,ferror(f)?-1:0);fclose(f);return ok;}
static bool eligible(const Snapshot&s,const Request&r,const char*&error){
 if(!s.common.selectionMatches){error="explicit_targets_must_equal_whole_editor_Note_selection";return false;}
 if(!s.scales.known){error="original_scale_definition_mapping_not_captured";return false;}
 for(auto&p:s.common.music->peers)if(p.container==s.common.music->container){error="shared_content_alias_not_authorized_for_current_Part_consumer";return false;}
 for(unsigned i=0;i<r.context.selection.count;++i){auto*q=find(s,r.part,r.context.selection.ids[i]);if(!q){error="selected_Note_pitch_role_missing";return false;}auto predicted=predict(s,*q);if(!predicted.available){error=predicted.error;return false;}}
 return true;
}
static void emitPlan(FILE*f,const Snapshot&s,const Request&r){fputs("[",f);for(unsigned i=0;i<r.context.selection.count;++i){auto*q=find(s,r.part,r.context.selection.ids[i]);if(i)fputc(',',f);if(!q){fputs("null",f);continue;}auto p=predict(s,*q);fprintf(f,"{\"event_id\":\"%llx\",\"available\":%s,\"before_pitch\":%d,\"before_reference\":%d,\"predicted_pitch\":%d,\"predicted_reference\":%d,\"original_reference_prewrite\":%s,\"pitch_command_expected\":%s,\"error\":",(unsigned long long)q->id,p.available?"true":"false",int(q->stored),int(q->reference),p.pitch,p.reference,p.referencePrewrite?"true":"false",p.pitchCommand?"true":"false");jsonString(f,p.error);fputc('}',f);}fputs("]",f);}
static bool plannedNoChange(const Snapshot&s,const Request&r){for(unsigned i=0;i<r.context.selection.count;++i){auto*q=find(s,r.part,r.context.selection.ids[i]);if(!q)return false;auto p=predict(s,*q);if(!p.available||p.pitch!=q->stored||p.reference!=q->reference)return false;}return true;}
// Project only the explicitly authorized Note pitch into BOTH typed snapshots.
// Every other typed field remains from the immutable before frame.
static bool projectTargetPitch(piano_time::Frame&frame,uintptr_t id,int oldPitch,int wanted){
 if(oldPitch<0||oldPitch>127||wanted<0||wanted>127)return false;
 MidiUnifiedSnapshot* snapshots[]={&frame.part.all,&frame.curves};
 MidiNoteRow*rows[2]{};MidiUnifiedEventExtra*extras[2]{};
 for(unsigned k=0;k<2;++k){auto&s=*snapshots[k];unsigned rowHits=0,extraHits=0;
  if(!s.complete||s.read.count<0||s.read.count>midiNoteReadCap||s.extraCount!=s.read.count)return false;
  for(int i=0;i<s.read.count;++i)if(s.read.rows[i].eventId==id){rows[k]=&s.read.rows[i];++rowHits;}
  for(int i=0;i<s.extraCount;++i)if(s.extra[i].eventId==id){extras[k]=&s.extra[i];++extraHits;}
  if(rowHits!=1||extraHits!=1||!rows[k]->vtableMatchesNoteClass||!rows[k]->valuesRead||rows[k]->isController||rows[k]->pitch!=oldPitch||extras[k]->kind!=MidiUnifiedNote||extras[k]->typedWord!=oldPitch)return false;
 }
 for(unsigned k=0;k<2;++k){rows[k]->pitch=wanted;extras[k]->typedWord=(unsigned short)wanted;}
 return true;
}
static bool effect(const Snapshot&a,const Snapshot&b,const Request&r){
 if(!a.complete||!b.complete||!L::sameConfig(a.common.config,b.common.config)||!L::sameSelected(a.common.selection,b.common.selection)||!L::sameAux(a.common.aux,b.common.aux)||a.pitch.size()!=b.pitch.size()||!sameScale(a.scales,b.scales))return false;
 auto expected=std::make_unique<piano_time::Frame>(*a.common.music);
 for(auto&q:a.pitch){auto*z=find(b,q.part,q.id);if(!z)return false;bool target=q.part==r.part&&L::selected(r,q.id);
  if(!target){if(q.stored!=z->stored||q.reference!=z->reference||q.otherReference!=z->otherReference)return false;continue;}
  auto plan=predict(a,q);if(!plan.available)return false;int wanted=plan.pitch;if(z->stored!=wanted||z->reference!=plan.reference||z->otherReference!=q.otherReference)return false;
  if(!projectTargetPitch(*expected,q.id,q.stored,wanted))return false;
 }
 return piano_time::same(*expected,*b.common.music);
}
static bool nativeUndoResult(const Snapshot&before,const Snapshot&after,const Request&r){
 if(!before.complete||!after.complete||!L::same(before.common,after.common)||!sameScale(before.scales,after.scales)||before.pitch.size()!=after.pitch.size())return false;
 for(auto&q:before.pitch){auto*z=find(after,q.part,q.id);if(!z||q.stored!=z->stored||q.otherReference!=z->otherReference)return false;bool target=q.part==r.part&&L::selected(r,q.id);auto plan=predict(before,q);int wanted=target&&plan.available&&(plan.pitchCommand||plan.referencePrewrite)?q.stored:q.reference;if(z->reference!=wanted)return false;}return true;
}
struct Observation{bool dispatchAttempted=false,interpretSendEntered=false,interpretSendReturned=false,helperReturned=false,undoAttempted=false,undoReturned=false,undoReturnValue=false;int interpretSendReturnRaw=0;};
static const char*observationPhase(const Observation&o,bool known,bool verified,bool undone,bool undoExact){
 if(o.undoAttempted&&!o.undoReturned)return "Undo_attempted_outcome_unobserved_no_replay";
 if(o.undoAttempted&&!undone)return "Undo_returned_scene_or_history_unverified_no_replay";
 if(undone)return undoExact?"full_original_scene_restored":"known_original_Undo_reference_reset_ack_pending";
 if(verified)return "applied_effect_and_history_verified";
 if(o.interpretSendEntered)return known?"Interpret_send_entered_effect_or_history_unverified_no_replay":"Interpret_send_entered_scene_unknown_no_replay";
 if(o.dispatchAttempted&&!o.helperReturned)return "original_dispatch_attempted_Interpret_entry_not_observed";
 return "Interpret_send_not_entered";
}
static void emitObservation(FILE*f,const Observation&o,bool known,bool verified,bool undone,bool undoExact){
 fprintf(f,"\"receipt_observation\":{\"phase\":\"%s\",\"dispatch_attempted\":%s,\"Interpret_send_entered\":%s,\"Interpret_send_returned\":%s,\"Interpret_send_return_raw\":",observationPhase(o,known,verified,undone,undoExact),o.dispatchAttempted?"true":"false",o.interpretSendEntered?"true":"false",o.interpretSendReturned?"true":"false");
 if(o.interpretSendReturned)fprintf(f,"%d",o.interpretSendReturnRaw);else fputs("null",f);
 fprintf(f,",\"original_helper_returned\":%s,\"recorded_action_after_capture_known\":%s,\"verified\":%s,\"Undo_attempted\":%s,\"Undo_returned\":%s,\"Undo_return_value\":",o.helperReturned?"true":"false",known?"true":"false",verified?"true":"false",o.undoAttempted?"true":"false",o.undoReturned?"true":"false");
 if(o.undoReturned)fputs(o.undoReturnValue?"true":"false",f);else fputs("null",f);
 fprintf(f,",\"undone\":%s,\"undoExact\":%s,\"known_native_Undo_reference_reset\":%s,\"unknown_is_not_not_called\":true,\"Interpret_entry_scope\":\"original_Native_send_entry_not_proof_native_Handler_was_called\",\"automatic_replay_allowed\":false}",undone?"true":"false",undone&&undoExact?"true":"false",undone&&!undoExact?"true":"false");
}
struct Preview:L::Pins{Request req;Snapshot before;std::string token;ULONGLONG tick=0;};
struct Receipt:L::Pins{Observation observation;std::vector<piano_inspector_reference_compensation::Step>referenceSteps;bool referenceCompensationAttempted=false,referenceCompensationComplete=false,referenceOnly=false;Request req;Snapshot before,after;std::string id;bool known=false,verified=false,undone=false,undoExact=false;};
static std::unique_ptr<Preview>preview;static std::unique_ptr<Receipt>receipt;
static bool pending(){return bool(receipt);}
static bool otherPending(){auto p=collectNativeOrdinaryEditPending();if(p.overflow)return true;for(unsigned i=0;i<p.count;++i)if(strcmp(p.names[i],"Piano_Inspector_Transpose_owned_or_unknown"))return true;return false;}
static bool top(const Receipt&r,void*e){return piano_time::active(r.project,r.history)&&partLengthHistoryTransitionBinary(r.history)&&bridge_edit::top<Entry>(r.history)==e;}
static bool parse(const char*s,Request&r){unsigned long long root=0,hwnd=0,part=0;char tool[16]{},token[65]{};int n=0;
 if(!s||strlen(s)>3900||sscanf(s,"expected_pid=%u:expected_root=%llx:hwnd=%llx:part_id=%llx:expected_tool=%15[a-z]:preview=%64[0-9a-z_]:%n",&r.context.pid,&root,&hwnd,&part,tool,token,&n)!=6||!n||!r.context.pid||!root||!hwnd||!part||piano_tool::stateIndex(tool)<0)return false;
 r.context.root=root;r.context.hwnd=hwnd;r.part=part;strcpy_s(r.context.expected,tool);r.token=token;
 return parseFormalEditorSelectionRequest(s+n,true,r.context.selection)&&r.context.selection.scope==FormalSelectionScope::AllEditorMemberParts&&r.context.selection.mode==FormalSelectionMode::Replace&&r.context.selection.domain==FormalSelectionDomain::Notes&&r.context.selection.count&&r.context.selection.count<=64;
}
static void operation(FILE*f,unsigned long long id,const char*arg,bool read){Request r;
 if(!parse(arg,r)||(read?r.token!="read_current":r.token.size()!=64)){controlError(f,"explicit_current_context_targets_and_snapshot_token_required");return;}
 piano_named_native::Context c;piano_inspector_native::Providers p;if(!L::init(c,p,r)||!piano_inspector_transpose_pins::profile(c.b,nativeWindowContextRead)){controlError(f,"exact_Piano_Inspector_context_required");return;}
 const char*e=nullptr;void*h=checkedProjectHistory(c.project,&e);Snapshot current;if(!h||!partLengthHistoryTransitionBinary(h)||!capture(c,p,r,h,current)){controlError(f,"complete_stable_music_pitch_reference_and_singleton_join_required");return;}
 if(read){auto v=std::make_unique<Preview>();v->req=r;v->before=current;v->token=L::token("InspectorTransposePreview",r.context.root,r.part);v->tick=GetTickCount64();if(v->token.empty()||!v->acquire(c.project,h,r.part,bridge_edit::top<Entry>(h))){controlError(f,"preview_pin_failed");return;}preview=std::move(v);const char*why=nullptr;bool ready=eligible(current,r,why);fputs("\"ok\":true,\"read_only_project\":true,\"preview_token\":",f);jsonString(f,preview->token.c_str());fprintf(f,",\"preview_TTL_ms\":30000,\"original_consumer_supported\":%s,\"snapshot\":",ready?"true":"false");emit(f,current);fputs(",\"original_consumer_plan\":",f);emitPlan(f,current,r);fputs(",\"unsupported_reason\":",f);jsonString(f,why);fputs(",\"preview_is_music_edit\":false,\"Freeze_Transpose_action_claimed\":false}",f);return;}
 if(otherPending()||receipt||!preview||preview->token!=r.token||!L::sameScope(preview->req,r)||GetTickCount64()-preview->tick>30000||bridge_edit::top<Entry>(h)!=preview->previous||!same(preview->before,current)){controlError(f,"finish_pending_or_refresh_exact_preview_no_action");return;}
 if(!eligible(current,r,e)){controlError(f,e);return;}
 if(plannedNoChange(current,r)){preview.reset();fputs("\"ok\":true,\"no_op\":true,\"Interpret_called\":false,\"receipt_id\":null}",f);return;}
 auto own=std::make_unique<Receipt>();own->req=r;own->before=current;own->id=L::token("InspectorTransposeReceipt",r.context.root,r.part);if(!own->acquire(c.project,h,r.part,preview->previous)||!journal(id,"before_original_Transpose_Notes",&current,own->id.c_str())){controlError(f,"before_journal_or_pin_failed_no_action");return;}
 preview.reset();receipt=std::move(own);auto&q=*receipt;
 struct ObservedNative:piano_time::Native{Observation&o;ObservedNative(piano_tool_native::Capture&c,Observation&z):piano_time::Native(c),o(z){}int send(void*a,bool interpret){if(interpret)o.interpretSendEntered=true;int result=piano_time::Native::send(a,interpret);if(interpret){o.interpretSendReturned=true;o.interpretSendReturnRaw=result;}return result;}};
 piano_tool_native::Capture context(r.context);ObservedNative native(context,q.observation);native.category="MIDI";native.guard=[&]{Snapshot z;return c.fresh()&&capture(c,p,r,h,z)&&same(z,q.before)&&top(q,q.previous);};
 q.observation.dispatchAttempted=true;auto action=piano_time::runAction(native,"Transpose Notes");q.observation.helperReturned=true;q.known=capture(c,p,r,h,q.after);void*entry=piano_time::active(q.project,h)?bridge_edit::top<Entry>(h):nullptr;
 if(action.interpretCalled&&entry&&entry!=q.previous&&partLengthHistoryEntryState(entry,1))q.entry=partLengthRetainHistoryEntry(entry);
 bool matches=q.known&&effect(q.before,q.after,r);bool storedSame=q.known&&L::same(q.before.common,q.after.common);q.referenceOnly=action.interpretCalled&&!native.error&&native.originalPostNotifyCalled&&matches&&storedSame&&!q.entry&&top(q,q.previous)&&!same(q.before,q.after);
 q.verified=action.interpretCalled&&native.originalPostNotifyCalled&&q.known&&matches&&((!action.error&&q.entry&&top(q,q.entry))||q.referenceOnly);

 journal(id,"after_original_Transpose_Notes",q.known?&q.after:nullptr,q.id.c_str());fprintf(f,"\"ok\":%s,\"Interpret_called\":%s,\"effect_verified\":%s,\"receipt_id\":",q.verified?"true":"false",action.interpretCalled?"true":"false",q.verified?"true":"false");jsonString(f,q.id.c_str());fprintf(f,",\"history_owned\":%s,\"source_reference_only_effect\":%s,\"original_Interpret_raw\":%d",q.entry?"true":"false",q.referenceOnly?"true":"false",action.interpretRaw);fputs(",\"after\":",f);if(q.known)emit(f,q.after);else fputs("null",f);fputs(",\"automatic_retry\":false,\"execution_route\":\"original_MTime_Transpose_Notes_shared_provider_consumer\",\"direct_pitch_setter_calls\":0,\"error\":",f);jsonString(f,q.referenceOnly?nullptr:action.error?action.error:!q.verified?"original_consumer_effect_or_owned_history_not_verified_no_replay":nullptr);fputc('}',f);
 if(!q.observation.interpretSendEntered&&!action.interpretCalled&&q.known&&same(q.before,q.after)&&top(q,q.previous))receipt.reset();
}
struct ReferenceNative {
 piano_named_native::Context&c;piano_inspector_native::Providers&providers;Receipt&r;Snapshot expected;MidiCensusFind resolved{};BridgeUnknown*context=nullptr;std::vector<BridgeUnknown*>notes;uintptr_t contextVT=0;
 ReferenceNative(piano_named_native::Context&x,piano_inspector_native::Providers&p,Receipt&y):c(x),providers(p),r(y),expected(y.after){}
 ~ReferenceNative(){for(auto*p:notes)if(p)p->release();if(context)context->release();releaseMidiCensusFind(resolved);}
 bool acquire(){auto h=(const unsigned char*)c.b;if(!midiNoteTimeResolve(c.project,r.req.context.selection.part,resolved)||(uintptr_t)resolved.event!=r.req.part)return false;
  auto role=probeMidiTimeContext(resolved.partContext,h);context=normalLeftPrimary(resolved.partContext,h);if(!context||role.error||(uintptr_t)context!=role.primary_id||!nativeWindowContextRead((uintptr_t)context,&contextVT,8)||contextVT!=c.b+0x61d4d78)return false;
  uintptr_t a=0,b=0;if(!nativeWindowContextRead(contextVT+0xf8,&a,8)||a!=c.b+0x3187b50||!nativeWindowContextRead(contextVT+0x50,&b,8)||b!=c.b+0x39c1a70)return false;
  r.referenceSteps.clear();for(unsigned i=0;i<r.req.context.selection.count;++i){auto id=r.req.context.selection.ids[i];auto*from=find(r.after,r.req.part,id);auto*to=find(r.before,r.req.part,id);if(!from||!to)return false;
   static const unsigned char iid[]={0xb1,0xa0,0xda,0x52,0x36,0xac,0x1e,0x4e,0xbf,0x0f,0x13,0x9e,0x0c,0xa7,0xa8,0x41};BridgeUnknown*p=nullptr;
   auto*primary=(BridgeUnknown*)(id-0x20);if(primary->query(iid,(void**)&p)!=OK||!p){if(p)p->release();return false;}notes.push_back(p);
   piano_inspector_reference_compensation::Step step;step.event=id;step.before=from->reference;step.wanted=to->reference;r.referenceSteps.push_back(step);
  }return c.fresh();
 }
 bool preflight(size_t i){if(i>=notes.size()||i>=r.referenceSteps.size()||!c.fresh())return false;uintptr_t vt=0,get=0,set=0;
  int16_t current=0;return (uintptr_t)notes[i]==r.referenceSteps[i].event-0x20+0xa0&&nativeWindowContextRead((uintptr_t)notes[i],&vt,8)&&vt==c.b+0x5f3be98&&nativeWindowContextRead(vt+0x60,&get,8)&&get==c.b+0x1ba8460&&nativeWindowContextRead(vt+0x68,&set,8)&&set==c.b+0x1bad500&&this->get(i,current)&&current==r.referenceSteps[i].before;
 }
 bool fresh(size_t i){Snapshot currentScene;if(!c.fresh()||!top(r,r.previous)||!capture(c,providers,r.req,r.history,currentScene)||!same(currentScene,expected))return false;uintptr_t vt=0;int16_t currentReference=0;return nativeWindowContextRead((uintptr_t)context,&vt,8)&&vt==contextVT&&get(i,currentReference)&&currentReference==r.referenceSteps[i].before;}
 void set(size_t i,int16_t v){slot<void(*)(void*,int16_t)>(notes[i],13)(notes[i],v);for(auto&x:expected.pitch)if(x.part==r.req.part&&x.id==r.referenceSteps[i].event)x.reference=v;}
 bool get(size_t i,int16_t&v){if(i>=notes.size())return false;v=slot<int16_t(*)(void*)>(notes[i],12)(notes[i]);return true;}
 void eventChanged(size_t i){slot<void(*)(void*,void*,bool)>(context,31)(context,(void*)(r.referenceSteps[i].event-0x20),true);}
 void changed(size_t){slot<void(*)(void*,int32_t)>(context,10)(context,1);}
};
static void emitReferenceProgress(FILE*f,const Receipt&r){fprintf(f,"\"reference_compensation\":{\"source_reference_only_effect\":%s,\"source_effect_verified\":%s,\"original_history_entry_owned\":%s,\"attempted\":%s,\"complete\":%s,\"recovery_kind\":\"explicit_original_QI_SetOriginalPitch_then_MContext_EventChanged_and_Changed_not_native_Undo\",\"items\":[",r.referenceOnly?"true":"false",r.verified?"true":"false",r.entry?"true":"false",r.referenceCompensationAttempted?"true":"false",r.referenceCompensationComplete?"true":"false");for(size_t i=0;i<r.referenceSteps.size();++i){auto&x=r.referenceSteps[i];fprintf(f,"%s{\"event_id\":\"%llx\",\"before\":%d,\"wanted\":%d,\"accepted_known\":%s,\"accepted\":",i?",":"",(unsigned long long)x.event,int(x.before),int(x.wanted),x.acceptedKnown?"true":"false");if(x.acceptedKnown)fprintf(f,"%d",int(x.accepted));else fputs("null",f);fprintf(f,",\"skipped\":%s,\"setter_attempted\":%s,\"setter_returned\":%s,\"EventChanged_attempted\":%s,\"EventChanged_returned\":%s,\"Changed_attempted\":%s,\"Changed_returned\":%s}",x.skipped?"true":"false",x.setterAttempted?"true":"false",x.setterReturned?"true":"false",x.eventNotifyAttempted?"true":"false",x.eventNotifyReturned?"true":"false",x.changedAttempted?"true":"false",x.changedReturned?"true":"false");}fputs("],\"automatic_replay_allowed\":false}",f);}
static bool journalReferenceProgress(unsigned long long id,const char*phase,const Receipt&r){wchar_t path[1024];swprintf_s(path,L"%lspiano-inspector-transpose-journal.jsonl",bridgeDir);FILE*f=nullptr;_wfopen_s(&f,path,L"ab");if(!f)return false;fprintf(f,"{\"request\":%llu,\"phase\":",id);jsonString(f,phase);fputs(",\"receipt_id\":",f);jsonString(f,r.id.c_str());fputc(',',f);emitReferenceProgress(f,r);fputs("}\n",f);bool ok=pluginJournalCommit(f,ferror(f)?-1:0);fclose(f);return ok;}
static bool restoreReference(piano_named_native::Context&c,piano_inspector_native::Providers&p,Receipt&r,unsigned long long id){
 if(!piano_inspector_transpose_extended_pins::profile(c.b,nativeWindowContextRead)||r.referenceCompensationAttempted||(!r.undone&&!r.referenceOnly)||r.undoExact||!top(r,r.previous)||(r.entry&&(bridge_edit::redo<Entry>(r.history)!=r.entry||!partLengthHistoryEntryState(r.entry,2))))return false;
 Snapshot now;if(!capture(c,p,r.req,r.history,now)||!same(now,r.after)||!(r.referenceOnly?effect(r.before,now,r.req):nativeUndoResult(r.before,now,r.req)))return false;
 ReferenceNative native(c,p,r);if(!native.acquire())return false;for(size_t i=0;i<r.referenceSteps.size();++i)if(!native.preflight(i))return false;
 if(!journalReferenceProgress(id,"before_original_reference_QI_compensation",r))return false;
 r.referenceCompensationAttempted=true;bool completed=piano_inspector_reference_compensation::apply(native,r.referenceSteps);Snapshot after;bool captured=capture(c,p,r.req,r.history,after);
 r.referenceCompensationComplete=completed&&captured&&same(after,r.before)&&top(r,r.previous)&&(!r.entry||(bridge_edit::redo<Entry>(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,2)));
 journalReferenceProgress(id,r.referenceCompensationComplete?"original_reference_compensation_exact_verified":"original_reference_compensation_unverified_no_replay",r);journal(id,r.referenceCompensationComplete?"full_original_scene_after_explicit_reference_compensation":"reference_compensation_partial_no_replay",captured?&after:nullptr,r.id.c_str());return r.referenceCompensationComplete;
}
static void control(FILE*f,unsigned long long id,const char*arg){unsigned probePid=0;int probeN=0;if(arg&&sscanf(arg,"expected_pid=%u:mode=inventory%n",&probePid,&probeN)==1&&probeN&&!arg[probeN]&&probePid==GetCurrentProcessId()){fprintf(f,"\"ok\":true,\"read_only\":true,\"receipt_id\":");jsonString(f,receipt?receipt->id.c_str():nullptr);if(receipt){fputc(',',f);emitObservation(f,receipt->observation,receipt->known,receipt->verified&&receipt->entry,receipt->undone,receipt->undoExact);fputc(',',f);emitReferenceProgress(f,*receipt);}fprintf(f,",\"effect_verified\":%s,\"receipt_preserved\":%s,\"automatic_replay_allowed\":false}",receipt&&receipt->verified?"true":"false",receipt?"true":"false");return;}unsigned pid=0;char token[65]{},mode[48]{};int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:receipt_id=%64[0-9a-f]:mode=%47[a-z_]%n",&pid,token,mode,&n)!=3||!n||arg[n]||pid!=GetCurrentProcessId()||!receipt||receipt->id!=token||(strcmp(mode,"inspect")&&strcmp(mode,"undo")&&strcmp(mode,"retain")&&strcmp(mode,"retain_native_undo_reference_reset")&&strcmp(mode,"restore_original_pitch_reference"))){controlError(f,"exact_current_owned_receipt_and_mode_required");return;}
 auto&q=*receipt;piano_named_native::Context c;piano_inspector_native::Providers p;Snapshot now;bool got=L::init(c,p,q.req)&&piano_inspector_transpose_pins::profile(c.b,nativeWindowContextRead)&&capture(c,p,q.req,q.history,now);
 if(!strcmp(mode,"inspect")){emitObservation(f,q.observation,q.known,q.verified&&q.entry,q.undone,q.undoExact);fputc(',',f);emitReferenceProgress(f,q);fputc(',',f);fprintf(f,"\"ok\":true,\"read_only\":true,\"effect_verified\":%s,\"current_complete\":%s,\"matches_after\":%s,\"matches_before\":%s,\"automatic_replay_allowed\":false}",q.verified?"true":"false",got?"true":"false",got&&same(now,q.after)?"true":"false",got&&same(now,q.before)?"true":"false");return;}
 if(!strcmp(mode,"restore_original_pitch_reference")){if(otherPending()||!got){controlError(f,"complete_current_owned_scene_required_no_reference_setter");return;}bool ok=restoreReference(c,p,q,id);fprintf(f,"\"ok\":%s,\"full_original_music_pitch_reference_configuration_selection_restored\":%s,\"native_Undo_is_reference_compensation\":false,\"receipt_preserved\":%s,",ok?"true":"false",ok?"true":"false",ok?"false":"true");emitReferenceProgress(f,q);fputs(",\"automatic_retry\":false}",f);if(ok)receipt.reset();return;}
 if(!strcmp(mode,"retain_native_undo_reference_reset")){if(otherPending()||!q.undone||q.undoExact||!got||!same(now,q.after)||!nativeUndoResult(q.before,now,q.req)||!top(q,q.previous)||bridge_edit::redo<Entry>(q.history)!=q.entry||!partLengthHistoryEntryState(q.entry,2)){controlError(f,"exact_verified_native_Undo_reference_reset_scene_and_explicit_ack_required_no_release");return;}if(!journal(id,"acknowledge_original_reference_reset_no_Save_no_setter",&now,q.id.c_str())){controlError(f,"acknowledgement_journal_failed_no_release");return;}receipt.reset();fputs("\"ok\":true,\"receipt_released\":true,\"full_original_pitch_reference_restored\":false,\"acknowledged_original_Undo_reference_reset\":true,\"parameter_or_music_setter_calls\":0,\"saved\":false}",f);return;}
 if(q.undone){controlError(f,"native_Undo_already_called_no_replay_use_explicit_reference_reset_ack");return;}
 if(q.referenceOnly&&strcmp(mode,"retain")==0){if(otherPending()||!q.verified||!got||!same(now,q.after)||!top(q,q.previous)){controlError(f,"exact_reference_only_after_scene_required_no_release");return;}if(!journal(id,"retain_verified_original_reference_only_effect_no_Save",&now,q.id.c_str())){controlError(f,"retain_journal_failed_no_release");return;}receipt.reset();fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"source_reference_only_effect\":true}",f);return;}
 if(q.referenceOnly){controlError(f,"original_action_has_no_history_entry_use_explicit_original_reference_compensation_or_retain_no_Undo");return;}
 if(otherPending()||!q.verified||!got||!same(now,q.after)||!q.entry||!top(q,q.entry)||!partLengthHistoryEntryState(q.entry,1)){controlError(f,"exact_verified_top_after_scene_required_no_mutation");return;}
 if(!journal(id,!strcmp(mode,"retain")?"retain_without_Save":"before_qualified_Undo",&now,q.id.c_str())){controlError(f,"before_control_journal_failed_no_mutation");return;}
 if(!strcmp(mode,"retain")){receipt.reset();fputs("\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,\"saved\":false}",f);return;}
 q.verified=false;q.observation.undoAttempted=true;bool called=bridge_edit::step<Flag>(q.history,5);q.observation.undoReturned=true;q.observation.undoReturnValue=called;Snapshot after;bool captured=capture(c,p,q.req,q.history,after);bool history=called&&top(q,q.previous)&&bridge_edit::redo<Entry>(q.history)==q.entry&&partLengthHistoryEntryState(q.entry,2);bool exact=history&&captured&&same(after,q.before);bool nativeResult=history&&captured&&nativeUndoResult(q.before,after,q.req);
 if(nativeResult){q.undone=true;q.undoExact=exact;q.after=after;}
 journal(id,exact?"qualified_Undo_full_original_restored":nativeResult?"original_Undo_music_restored_reference_reset_requires_explicit_ack":"qualified_Undo_unverified_no_replay",captured?&after:nullptr,q.id.c_str());
 fprintf(f,"\"ok\":%s,\"qualified_native_Undo_called\":%s,\"original_native_Undo_result_verified\":%s,\"full_original_music_pitch_reference_configuration_selection_restored\":%s,\"stored_pitch_and_other_music_restored\":%s,\"original_pitch_reference_reset_by_native_Undo\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,\"after\":",nativeResult?"true":"false",called?"true":"false",nativeResult?"true":"false",exact?"true":"false",nativeResult?"true":"false",nativeResult&&!exact?"true":"false",exact?"false":"true");if(captured)emit(f,after);else fputs("null",f);fputs(",\"reference_compensation_performed\":false,\"recovery_is_exact_original_scene\":",f);fputs(exact?"true}":"false}",f);if(exact)receipt.reset();
}
}
static bool pianoInspectorTransposePending(){return piano_inspector_transpose::pending();}
static void pianoInspectorTransposeCleanup(const char*reason){piano_inspector_transpose::preview.reset();if(reason&&!strcmp(reason,"bridge_stop"))piano_inspector_transpose::receipt.reset();}
static void pianoInspectorTransposeProjectChanged(uintptr_t root){auto&p=piano_inspector_transpose::preview;if(p&&p->req.context.root!=root)p.reset();}
