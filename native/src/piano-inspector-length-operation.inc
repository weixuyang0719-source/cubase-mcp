#include "bridge-edit-ambient.hpp"
#include "piano-inspector-length-core.hpp"
#include "piano-inspector-length-pins.hpp"
// Requires the frozen original Inspector provider/configuration package and
// piano-time-operation.inc. No raw model or event setter is introduced.
namespace piano_inspector_length {
using CoreAction=piano_inspector_length_core::Action;
using Phase=piano_inspector_length_core::Phase;
using Entry=piano_time::Entry;using Flag=piano_time::Flag;
using Group=piano_inspector_provider::Group;using Value=piano_inspector_provider::Value;
struct Request{piano_tool_native::Request context;uintptr_t part=0;CoreAction action=CoreAction::ScaleLength;int amount=0;bool acceptQuantization=false;std::string token;};
struct Config{Group length,transpose;uintptr_t preference=0;int overlap=0;unsigned char legato=0;uint32_t flags[16]{};bool complete=false;};
static bool sameConfig(const Config&a,const Config&b){return a.complete&&b.complete&&piano_inspector_provider::same(a.length,b.length)&&piano_inspector_provider::same(a.transpose,b.transpose)&&a.preference==b.preference&&a.overlap==b.overlap&&a.legato==b.legato&&! compat_pins::compare(a.flags,b.flags,sizeof(a.flags));}
static bool backingMatches(const Config&c){return c.complete&&c.length.values[1].integer==c.legato&&c.length.values[2].integer==c.overlap;}
static bool readConfigOnce(piano_named_native::Context&c,piano_inspector_native::Providers&p,Config&s){
 s={};piano_inspector_native::Native backend{c.b};
 if(!c.fresh()||!piano_inspector_provider::capture(backend,(uintptr_t)p.length,piano_inspector_provider::lengthKeys,6,s.length)||!piano_inspector_provider::capture(backend,(uintptr_t)p.transpose,piano_inspector_provider::transposeKeys,10,s.transpose)||!backend.read(c.b+0x76e2ac0,s.preference)||!s.preference||!nativeWindowContextRead(s.preference+0x34,&s.overlap,4)||!nativeWindowContextRead(s.preference+0x38,&s.legato,1)||s.legato>1)return false;
 unsigned n=0;for(auto*g:{&s.length,&s.transpose})for(unsigned i=0;i<g->count;++i)if(n>=16||!nativeWindowContextRead(g->values[i].binding+0x20,&s.flags[n++],4))return false;   /* 52.1 gate: 6 length + 10 transpose keys = 16, now checked */
 s.complete=c.fresh();return s.complete;
}
static bool captureConfig(piano_named_native::Context&c,piano_inspector_native::Providers&p,Config&s){Config z;return readConfigOnce(c,p,s)&&readConfigOnce(c,p,z)&&sameConfig(s,z);}
struct Aux{uintptr_t part=0,id=0;double start=0,length=0,startCorrection=0,lengthCorrection=0;};
static bool sameAuxRow(const Aux&a,const Aux&b){using piano_inspector_length_core::bits;return a.part==b.part&&a.id==b.id&&bits(a.start,b.start)&&bits(a.length,b.length)&&bits(a.startCorrection,b.startCorrection)&&bits(a.lengthCorrection,b.lengthCorrection);}
static bool sameAux(const std::vector<Aux>&a,const std::vector<Aux>&b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(!sameAuxRow(a[i],b[i]))return false;return true;}
static const Aux*findAux(const std::vector<Aux>&a,uintptr_t part,uintptr_t id){for(auto&x:a)if(x.part==part&&x.id==id)return &x;return nullptr;}
static bool captureAux(uintptr_t b,const piano_time::Frame&f,std::vector<Aux>&out){
 out.clear();for(auto&p:f.expression){if(!p.frame||!p.frame->complete)return false;for(auto&n:p.frame->notes){Aux a;a.part=p.id;a.id=n.id;uintptr_t v=0,primary=n.id-0x20;
  if(!n.layoutRead||n.id<0x20||!nativeWindowContextRead(primary,&v,8)||v!=b+0x5f3b8f8||!nativeWindowContextRead(primary+0x58,&a.start,8)||!nativeWindowContextRead(primary+0xb8,&a.length,8)||!nativeWindowContextRead(primary+0xc0,&a.startCorrection,8)||!nativeWindowContextRead(primary+0xc8,&a.lengthCorrection,8)||!std::isfinite(a.start)||!std::isfinite(a.length)||!std::isfinite(a.startCorrection)||!std::isfinite(a.lengthCorrection)||!piano_inspector_length_core::bits(a.start,n.native)||!piano_inspector_length_core::bits(a.length,n.length))return false;
  out.push_back(a);}}
 std::sort(out.begin(),out.end(),[](const Aux&a,const Aux&z){return a.part<z.part||(a.part==z.part&&a.id<z.id);});for(size_t i=1;i<out.size();++i)if(out[i-1].part==out[i].part&&out[i-1].id==out[i].id)return false;return true;
}
struct Selected{uintptr_t part=0,id=0,primary=0;bool selected=false;};
static bool sameSelected(const std::vector<Selected>&a,const std::vector<Selected>&b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(a[i].part!=b[i].part||a[i].id!=b[i].id||a[i].primary!=b[i].primary||a[i].selected!=b[i].selected)return false;return true;}
struct Snapshot{std::shared_ptr<piano_time::Frame>music;std::vector<Aux>aux;Config config;std::vector<Selected>selection;bool selectionMatches=false,complete=false;};
static bool sameMusic(const Snapshot&a,const Snapshot&b){return a.complete&&b.complete&&a.music&&b.music&&piano_time::same(*a.music,*b.music)&&sameAux(a.aux,b.aux);}
static bool same(const Snapshot&a,const Snapshot&b){return sameMusic(a,b)&&sameConfig(a.config,b.config)&&sameSelected(a.selection,b.selection)&&a.selectionMatches==b.selectionMatches;}
static bool selected(const Request&r,uintptr_t id){for(unsigned i=0;i<r.context.selection.count;++i)if(r.context.selection.ids[i]==id)return true;return false;}
static bool captureOnce(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Request&r,void*history,Snapshot&out){
 out={};auto top=bridge_edit::top<Entry>(history);out.music=std::make_shared<piano_time::Frame>();auto image=(const unsigned char*)c.b;
 if(!piano_time::active(c.project,history)||!piano_time::capture(c.project,r.part,image,*out.music)||!captureAux(c.b,*out.music,out.aux)||!captureConfig(c,p,out.config))return false;
 auto s=std::make_unique<FormalEditorSelectionSession>();if(!s->initialize(r.context.selection,true)||!s->allKnown||!s->fullPayload||!s->captureAfter())return false;
 out.selectionMatches=true;unsigned hits=0;for(unsigned i=0;i<s->rowCount;++i){auto&row=s->afterAll[i];if(!row.selectedKnown)return false;out.selection.push_back({row.partId,row.eventId,row.primary,row.selected});bool want=row.partId==r.part&&selected(r,row.eventId);if(row.selected!=want)out.selectionMatches=false;if(want){if(row.family!=2)return false;++hits;}}
 if(hits!=r.context.selection.count)return false;std::sort(out.selection.begin(),out.selection.end(),[](const Selected&a,const Selected&z){return a.part<z.part||(a.part==z.part&&a.id<z.id);});
 out.complete=c.fresh()&&piano_time::active(c.project,history)&&bridge_edit::top<Entry>(history)==top;return out.complete;
}
static bool captureStable(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Request&r,void*h,Snapshot&out){Snapshot again;bool ok=captureOnce(c,p,r,h,out)&&captureOnce(c,p,r,h,again)&&same(out,again);if(!ok)out.complete=false;return ok;}
static bool init(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Request&r){c.pid=r.context.pid;c.root=r.context.root;c.request=r.context.selection;c.request.scope=FormalSelectionScope::ExplicitPart;return c.acquire()&&(uintptr_t)c.part.event==r.part&&piano_inspector_pins::profile(c.b,nativeWindowContextRead)&&piano_inspector_length_pins::profile(c.b,nativeWindowContextRead)&&p.acquire(c);}
struct Pins{BridgeUnknown*project=nullptr,*history=nullptr,*part=nullptr,*entry=nullptr,*previous=nullptr;~Pins(){clear();}void clear(){auto a=entry,b=previous,c=part,d=history,e=project;entry=previous=part=history=project=nullptr;if(a)a->release();if(b)b->release();if(c)c->release();if(d)d->release();if(e)e->release();}
 bool acquire(BridgeUnknown*p,void*h,uintptr_t id,void*top){auto image=(const unsigned char*)GetModuleHandleW(nullptr);project=nlPinProject(p);history=nlPinHistory(h,image);part=nlPinPart((void*)id,image);previous=top?partLengthRetainHistoryEntry(top):nullptr;return project&&history&&part&&(!top||previous);}
};
struct Preview:Pins{Request request;Snapshot snapshot;std::string token;ULONGLONG tick=0;};
struct Receipt:Pins{Request request;Snapshot before,after,compensation;std::string id;Phase phase=Phase::Attempted;BridgeUnknown*compensationEntry=nullptr;bool verified=false,historyOwned=false,parameterOnly=false;unsigned setters=0,actions=0,undos=0,cacheSets=0;const char*error=nullptr;~Receipt(){if(compensationEntry)compensationEntry->release();}};
static std::unique_ptr<Preview>preview;
static std::vector<std::unique_ptr<Receipt>>receipts;
static unsigned long long serial=0;
static bool pending(){return !receipts.empty();}
static bool otherPending(){auto p=collectNativeOrdinaryEditPending();if(p.overflow)return true;for(unsigned i=0;i<p.count;++i)if(strcmp(p.names[i],"Piano_Inspector_Length_owned_or_unknown"))return true;return false;}
static std::string token(const char*kind,uintptr_t root,uintptr_t part){std::string bytes=kind;auto pid=GetCurrentProcessId();auto n=++serial;bytes.append((const char*)&pid,sizeof(pid));bytes.append((const char*)&root,sizeof(root));bytes.append((const char*)&part,sizeof(part));bytes.append((const char*)&n,sizeof(n));return piano_time::digest(bytes);}
static bool top(const Receipt&r,void*entry){return r.project&&r.history&&piano_time::active(r.project,r.history)&&partLengthHistoryTransitionBinary(r.history)&&bridge_edit::top<Entry>(r.history)==entry;}
static bool parse(const char*s,Request&r,bool read){unsigned long long root=0,hwnd=0,part=0;char action[24]{},tool[16]{},tok[65]{};unsigned quantize=0,overhang=0;int n=0;
 if(!s||strlen(s)>3900||sscanf(s,"expected_pid=%u:expected_root=%llx:hwnd=%llx:part_id=%llx:action=%23[a-z_]:amount=%d:accept_native_quantization=%u:allow_native_note_overhang=%u:expected_tool=%15[a-z]:preview=%64[0-9a-z_]:%n",&r.context.pid,&root,&hwnd,&part,action,&r.amount,&quantize,&overhang,tool,tok,&n)!=10||!n||!r.context.pid||!root||!hwnd||!part||quantize>1||overhang!=1||piano_tool::stateIndex(tool)<0)return false;
 r.context.root=root;r.context.hwnd=hwnd;r.part=part;strcpy_s(r.context.expected,tool);r.token=tok;r.acceptQuantization=quantize!=0;
 if(read){if(strcmp(action,"inspect")||r.amount||strcmp(tok,"read_current"))return false;}
 else if(!piano_inspector_length_core::parse(action,r.action)||!piano_inspector_length_core::amount(r.action,r.amount)||strlen(tok)!=64||strspn(tok,"0123456789abcdef")!=64||((r.action==CoreAction::ScaleLength||r.action==CoreAction::ScaleLegato)&&(r.amount%2)&&!r.acceptQuantization))return false;
 return parseFormalEditorSelectionRequest(s+n,true,r.context.selection)&&r.context.selection.scope==FormalSelectionScope::AllEditorMemberParts&&r.context.selection.mode==FormalSelectionMode::Replace&&r.context.selection.domain==FormalSelectionDomain::Notes&&r.context.selection.count&&r.context.selection.count<=64;
}
static bool sameScope(const Request&a,const Request&b){if(a.context.pid!=b.context.pid||a.context.root!=b.context.root||a.context.hwnd!=b.context.hwnd||a.part!=b.part||a.context.selection.view!=b.context.selection.view||a.context.selection.count!=b.context.selection.count)return false;for(unsigned i=0;i<a.context.selection.count;++i)if(a.context.selection.ids[i]!=b.context.selection.ids[i])return false;return true;}
static Config expectedConfig(const Config&before,const Request&r){Config out=before;auto enabled=[&](bool v){if(v)out.flags[2]|=1u<<9;else out.flags[2]&=~(1u<<9);};
 if(r.action==CoreAction::Overlap){out.length.values[2].integer=r.amount;out.overlap=r.amount;}
 else if(r.action==CoreAction::Freeze){out.length.values[0].integer=0;out.length.values[5].integer=0;enabled(false);}
 else{int raw=piano_inspector_length_core::slider(r.action,r.amount);out.length.values[0].integer=raw;enabled(raw>=1);}return out;
}
struct Effect{bool protectedFields=false,sourceCorrection=false,exactScalePrediction=false,exactFreeze=false;unsigned lengthChanged=0,correctionChanged=0;const char*error=nullptr;bool ok()const{return protectedFields&&sourceCorrection&&(error==nullptr);}};
static Effect effect(const Snapshot&a,const Snapshot&b,const Request&r){using namespace piano_inspector_length_core;Effect out;
 if(!a.complete||!b.complete||!a.music||!b.music||!sameSelected(a.selection,b.selection)||!sameConfig(expectedConfig(a.config,r),b.config)||a.aux.size()!=b.aux.size()){out.error="Inspector_configuration_or_known_selection_outside_authorized_result";return out;}
 auto expected=std::make_unique<piano_time::Frame>(*a.music);for(auto&p:expected->expression)if(p.frame&&p.id==r.part)p.frame=std::make_shared<note_expression_census::NestedFrame>(*p.frame);
 out.sourceCorrection=true;out.exactFreeze=r.action==CoreAction::Freeze;out.exactScalePrediction=r.action==CoreAction::ScaleLength&&r.amount<100;
 for(auto&old:a.aux){auto*z=findAux(b.aux,old.part,old.id);if(!z){out.error="Note_identity_set_changed";return out;}bool target=old.part==r.part&&selected(r,old.id);
  if(!target){if(!sameAuxRow(old,*z)){out.error="unselected_or_other_Part_native_modifier_storage_changed";return out;}continue;}
  if(!bits(old.start,z->start)||!bits(old.startCorrection,z->startCorrection)||!std::isfinite(z->length)||z->length<=0){out.error="selected_Note_start_or_invalid_length";return out;}
  out.lengthChanged+=!bits(old.length,z->length);out.correctionChanged+=!bits(old.lengthCorrection,z->lengthCorrection);
  if(r.action==CoreAction::Freeze){if(!bits(old.length,z->length)||!bits(z->lengthCorrection,0.0)){out.error="Freeze_must_preserve_current_length_and_clear_only_c8";return out;}}
  else if(!sameAuxRow(old,*z)&&!sourceCorrection(old.length,old.lengthCorrection,z->length,z->lengthCorrection)){out.sourceCorrection=false;out.error="temporary_correction_not_original_setter_arithmetic";return out;}
  if(out.exactScalePrediction){double wanted=0;if(!predictedScale(slider(r.action,r.amount),old.length,old.lengthCorrection,wanted)||!bits(wanted,z->length)){out.error="kind0_original_scale_length_prediction_mismatch";return out;}}
  if(r.action!=CoreAction::Freeze){
   int i=-1,j=-1,k=-1;for(int n=0;n<expected->part.all.read.count;++n)if(expected->part.all.read.rows[n].eventId==old.id)i=n;for(int n=0;n<b.music->part.all.read.count;++n)if(b.music->part.all.read.rows[n].eventId==old.id)j=n;for(int n=0;n<expected->curves.read.count;++n)if(expected->curves.read.rows[n].eventId==old.id)k=n;
   if(i<0||j<0||k<0){out.error="selected_Note_complete_frame_row_absent";return out;}
   expected->part.all.read.rows[i].duration=b.music->part.all.read.rows[j].duration;expected->part.childNativeLength[i]=b.music->part.childNativeLength[j];
   const MidiNoteRow*curve=midiNoteTimeRow(b.music->curves.read,old.id);if(!curve){out.error="selected_Note_curves_frame_row_absent";return out;}expected->curves.read.rows[k].duration=curve->duration;
   for(auto&end:expected->formalEnds)if(end.first==old.id){double x=0;if(!piano_time::formalEnd(*b.music,old.id,x)){out.error="selected_Note_formal_GetEnd_absent";return out;}end.second=x;}
   for(auto&p:expected->expression)if(p.id==old.part&&p.frame)for(auto&n:p.frame->notes)if(n.id==old.id)n.length=z->length;
  }
 }
 out.protectedFields=piano_time::same(*expected,*b.music);if(!out.protectedFields)out.error="known_mixed_music_CCshape_NE_other_Parts_outside_allowed_lengths";return out;
}
static void emitDouble(FILE*f,double x){uint64_t u=0;memcpy(&u,&x,8);fputs("{\"value\":",f);if(std::isfinite(x))fprintf(f,"%.17g",x);else fputs("null",f);fprintf(f,",\"finite\":%s,\"ieee754_hex\":\"%016llx\"}",std::isfinite(x)?"true":"false",(unsigned long long)u);}
static void emitConfig(FILE*f,const Config&c){if(!c.complete){fputs("null",f);return;}fputs("{\"length\":",f);piano_inspector_native::emitGroup(f,c.length,piano_inspector_provider::lengthKeys);fputs(",\"transpose\":",f);piano_inspector_native::emitGroup(f,c.transpose,piano_inspector_provider::transposeKeys);fprintf(f,",\"native_overlap_preference\":%d,\"native_legato_preference\":%u,\"cached_and_backing_match\":%s,\"native_value_flags\":[",c.overlap,unsigned(c.legato),backingMatches(c)?"true":"false");for(unsigned i=0;i<16;++i)fprintf(f,"%s%u",i?",":"",c.flags[i]);fputs("]}",f);}
static void emitSnapshot(FILE*f,const Snapshot&s){if(!s.complete){fputs("null",f);return;}fputs("{\"complete\":true,\"two_complete_snapshots_stable\":true,\"configuration\":",f);emitConfig(f,s.config);fprintf(f,",\"explicit_targets_match_actual_whole_editor_selection\":%s,\"part_native_timebase_kind\":%u,\"note_modifier_storage\":[",s.selectionMatches?"true":"false",s.music->childDescriptor.kind);
 for(size_t i=0;i<s.aux.size();++i){auto&x=s.aux[i];if(i)fputc(',',f);fprintf(f,"{\"part_id\":\"%llx\",\"event_id\":\"%llx\",\"stored_current_length_native\":",(unsigned long long)x.part,(unsigned long long)x.id);emitDouble(f,x.length);fputs(",\"temporary_length_correction_native\":",f);emitDouble(f,x.lengthCorrection);fputs(",\"computed_reference_length_native\":",f);emitDouble(f,x.length+x.lengthCorrection);fputs(",\"stored_start_native\":",f);emitDouble(f,x.start);fputs(",\"temporary_start_correction_native\":",f);emitDouble(f,x.startCorrection);fputc('}',f);}fputs("],\"selection\":[",f);for(size_t i=0;i<s.selection.size();++i){auto&x=s.selection[i];fprintf(f,"%s{\"part_id\":\"%llx\",\"event_id\":\"%llx\",\"selected\":%s}",i?",":"",(unsigned long long)x.part,(unsigned long long)x.id,x.selected?"true":"false");}fprintf(f,"],\"known_MIDI_Part_count\":%zu,\"known_typed_CCshape_and_NoteExpression_frames_captured\":true,\"computed_reference_is_not_formal_GetDuration\":true,\"unit\":\"actual_descriptor_native_domain_not_seconds\"}",s.music->peers.size()+1);}
static bool journal(unsigned long long requestId,const char*phase,const Request&r,const Snapshot*s,const char*receiptId){wchar_t path[1024];swprintf_s(path,L"%lspiano-inspector-length-journal.jsonl",bridgeDir);FILE*f=nullptr;_wfopen_s(&f,path,L"ab");if(!f)return false;fprintf(f,"{\"request\":%llu,\"phase\":",requestId);jsonString(f,phase);fputs(",\"receipt_id\":",f);jsonString(f,receiptId);fputs(",\"action\":",f);jsonString(f,piano_inspector_length_core::name(r.action));fprintf(f,",\"amount\":%d,\"snapshot\":",r.amount);if(s)emitSnapshot(f,*s);else fputs("null",f);fputs("}\n",f);bool ok=pluginJournalCommit(f,ferror(f)?-1:0);fclose(f);return ok;}
struct Can{bool called=false;int raw=0;unsigned releaseRaw=0;const char*error=nullptr;};
static Can can(piano_tool_native::Capture&context,piano_named_native::Context&named,const Request&r){Can out;piano_time::Native n(context);n.category="MIDI";n.guard=[&]{return named.fresh();};
 if(!n.acquire()){out.error=context.error?context.error:n.error?n.error:"formal_priority1_Piano_action_owner_unavailable";return out;}
 void*storage=n.allocate();if(!storage){out.error="GAction_allocation_failed";return out;}
 void*a=n.construct(storage,r.action==CoreAction::Freeze?"Freeze Length":"LegatoSliding");if(a!=storage||!n.role(a)){out.error="GAction_role_unverified_no_unknown_release";return out;}
 if(r.action!=CoreAction::Freeze){int raw=r.action==CoreAction::Overlap?0:piano_inspector_length_core::slider(r.action,r.amount);if(r.action==CoreAction::Overlap){piano_inspector_native::Providers p;Config c;if(!p.acquire(named)||!captureConfig(named,p,c)){out.releaseRaw=n.release(a);out.error="fresh_current_Length_slider_required";return out;}raw=c.length.values[0].integer;}
  ((void(*)(void*,const char*,int64_t))(named.b+0x46ab060))(a,"Percentage",piano_inspector_length_core::actionPercentage(raw));}
 if(n.fresh()){out.called=true;out.raw=n.send(a,false);}else out.error="CanInterpret_context_changed_no_Interpret";
 out.releaseRaw=n.release(a);if(!n.fresh()&&!out.error)out.error="context_changed_after_read_only_CanInterpret";return out;
}
static bool formalSet(piano_named_native::Context&c,const Value&v,int value,bool notify,bool*attempted=nullptr){if(attempted)*attempted=false;uintptr_t primary=0,secondary=0,set=0,observer=0;
 if(!c.fresh()||!v.known||!v.rangeKnown||value<v.minimum||value>v.maximum||!nativeWindowContextRead(v.binding,&primary,8)||primary!=v.vtable||!nativeWindowContextRead(primary+0xd8,&set,8)||set!=c.b+(v.boolean?0x4559040:0x455bb40))return false;
 if(notify){if(!nativeWindowContextRead(v.binding+0x10,&secondary,8)||!nativeWindowContextRead(secondary+0x30,&observer,8)||observer!=c.b+0x45595f0)return false;if(attempted)*attempted=true;((void(*)(void*,int32_t))observer)((void*)(v.binding+0x10),value);}
 else{if(attempted)*attempted=true;((void(*)(void*,int32_t))set)((void*)v.binding,value);}return true;
}
static bool formalEnabled(piano_named_native::Context&c,const Value&v,bool enabled){uintptr_t secondary=0,set=0,get=0;if(!c.fresh()||!nativeWindowContextRead(v.binding+0x10,&secondary,8)||!nativeWindowContextRead(secondary+0x68,&set,8)||set!=c.b+0x4559310||!nativeWindowContextRead(secondary+0x70,&get,8)||get!=c.b+0x4559350)return false;((void(*)(void*,bool))set)((void*)(v.binding+0x10),enabled);return ((bool(*)(void*))get)((void*)(v.binding+0x10))==enabled;}
static bool originalNotify(piano_named_native::Context&c,const Config&before,const Request&r,Receipt&receipt){
 unsigned index=r.action==CoreAction::Overlap?2:r.action==CoreAction::Freeze?5:0;auto&v=before.length.values[index];int target=r.action==CoreAction::Freeze?1:r.action==CoreAction::Overlap?r.amount:piano_inspector_length_core::slider(r.action,r.amount);
 bool attempted=false;bool okay=formalSet(c,v,target,true,&attempted);if(attempted){++receipt.setters;++receipt.actions;}if(!okay)return false;
 // Momentary release is the original false-value branch: no second music action.
 if(r.action==CoreAction::Freeze){attempted=false;okay=formalSet(c,v,0,true,&attempted);if(attempted)++receipt.setters;if(!okay)return false;}return true;
}
static void emitReceipt(FILE*f,const Receipt&r){fputs("{\"receipt_id\":",f);jsonString(f,r.id.c_str());fputs(",\"phase\":",f);jsonString(f,piano_inspector_length_core::phaseName(r.phase));fprintf(f,",\"verified\":%s,\"history_owned\":%s,\"configuration_only_receipt\":%s,\"original_observer_music_action_sends_from_pinned_source\":%u,\"parameter_setter_calls\":%u,\"qualified_native_Undo_calls\":%u,\"formal_cache_compensation_calls\":%u,\"error\":",r.verified?"true":"false",r.historyOwned?"true":"false",r.parameterOnly?"true":"false",r.actions,r.setters,r.undos,r.cacheSets);jsonString(f,r.error);fputc('}',f);}
static void operation(FILE*f,unsigned long long requestId,const char*arg,bool read){Request req;if(!parse(arg,req,read)){controlError(f,"explicit_Length_action_PID_root_Part_view_targets_units_and_preview_required");return;}
 piano_named_native::Context named;piano_inspector_native::Providers providers;if(!init(named,providers,req)){controlError(f,named.error?named.error:"fresh_formal_Inspector_current_Part_profile_required");return;}
 const char*historyError=nullptr;void*history=checkedProjectHistory(named.project,&historyError);if(!history||!partLengthHistoryTransitionBinary(history)||!piano_time::active(named.project,history)){controlError(f,historyError?historyError:"current_formal_project_history_unavailable");return;}
 Snapshot current;if(!captureStable(named,providers,req,history,current)){controlError(f,"complete_stable_mixed_music_modifier_configuration_and_selection_required");return;}
 if(read){auto p=std::make_unique<Preview>();p->request=req;p->snapshot=current;p->token=token("InspectorLengthPreview",req.context.root,req.part);p->tick=GetTickCount64();auto entry=bridge_edit::top<Entry>(history);if(p->token.empty()||!p->acquire(named.project,history,req.part,entry)){controlError(f,"preview_project_history_ownership_pin_failed");return;}preview=std::move(p);
  fprintf(f,"\"ok\":true,\"read_only_project\":true,\"provider_cache_preparation\":true,\"setters_called\":false,\"preview_token\":");jsonString(f,preview->token.c_str());fputs(",\"preview_TTL_ms\":30000,\"snapshot\":",f);emitSnapshot(f,current);fprintf(f,",\"current_chain_depth\":%zu,\"writer_kind0_supported\":%s,\"pending_other_receipts\":%s,\"preview_is_authorization_or_atomic_CAS\":false}",receipts.size(),current.music->childDescriptor.kind==0?"true":"false",otherPending()?"true":"false");return;}
 if(otherPending()||receipts.size()>=8){controlError(f,"finish_other_receipts_or_Length_chain_cap8_before_action");return;}
 if(!preview||preview->token!=req.token||!sameScope(preview->request,req)||GetTickCount64()-preview->tick>30000||!same(preview->snapshot,current)||bridge_edit::top<Entry>(history)!=preview->previous){controlError(f,"preview_expired_or_full_music_configuration_selection_history_changed_no_setter");return;}
 if(!current.selectionMatches||!backingMatches(current.config)||current.music->childDescriptor.kind!=0){controlError(f,"exact_selected_Note_targets_and_synced_Inspector_kind0_required_no_setter");return;}
 for(auto&p:current.music->peers)if(p.container==current.music->container){controlError(f,"shared_content_aliases_not_authorized_for_current_Part_Inspector_action");return;}
 if(!receipts.empty()){auto&r=*receipts.back();if(r.phase!=Phase::Applied||!r.verified||!sameScope(r.request,req)||!same(r.after,current)||!top(r,r.historyOwned?r.entry:r.previous)){controlError(f,"previous_Length_chain_result_changed_or_unverified_no_action");return;}}
 if(current.config.length.values[5].integer){controlError(f,"Freeze_button_not_released_no_action");return;}
 if(req.action==CoreAction::Overlap&&(current.config.length.values[0].integer<=0||!(current.config.flags[2]&(1u<<9)))){controlError(f,"Overlap_requires_active_positive_ScaleLegato_and_actual_enabled_control_no_action");return;}
 for(unsigned i=0;i<req.context.selection.count;++i){auto*x=findAux(current.aux,req.part,req.context.selection.ids[i]);if(!x||x->length<=0||!std::isfinite(x->length+x->lengthCorrection)||x->length+x->lengthCorrection<=0){controlError(f,"whole_target_group_requires_valid_known_original_length_reference");return;}}
 bool noChange=sameConfig(expectedConfig(current.config,req),current.config);
 if(req.action==CoreAction::Freeze){for(unsigned i=0;i<req.context.selection.count;++i)noChange=noChange&&piano_inspector_length_core::bits(findAux(current.aux,req.part,req.context.selection.ids[i])->lengthCorrection,0.0);}
 else if(req.action==CoreAction::ScaleLength&&req.amount<100){for(unsigned i=0;i<req.context.selection.count;++i){auto*x=findAux(current.aux,req.part,req.context.selection.ids[i]);double want=0;noChange=noChange&&piano_inspector_length_core::predictedScale(piano_inspector_length_core::slider(req.action,req.amount),x->length,x->lengthCorrection,want)&&piano_inspector_length_core::bits(want,x->length)&&piano_inspector_length_core::bits(piano_inspector_length_core::correction(x->length,x->lengthCorrection,want),x->lengthCorrection);}}
 else noChange=false;
 if(noChange){preview.reset();fputs("\"ok\":true,\"no_op\":true,\"original_action_called\":false,\"parameter_setter_calls\":0,\"receipt_id\":null,\"native_history_changed\":false}",f);return;}
 piano_tool_native::Capture context(req.context);auto canResult=can(context,named,req);if(canResult.error||!canResult.called||canResult.raw<=0){fprintf(f,"\"ok\":false,\"submitted\":false,\"CanInterpret_called\":%s,\"CanInterpret_raw\":%d,\"Action_release_remaining_refs\":%u,\"error\":",canResult.called?"true":"false",canResult.raw,canResult.releaseRaw);jsonString(f,canResult.error?canResult.error:"native_Length_action_CanInterpret_not_positive");fputc('}',f);return;}
 Snapshot finalBefore;if(!captureStable(named,providers,req,history,finalBefore)||!same(current,finalBefore)||bridge_edit::top<Entry>(history)!=preview->previous){controlError(f,"full_state_changed_after_read_only_CanInterpret_no_setter");return;}
 auto r=std::make_unique<Receipt>();r->request=req;r->before=current;r->id=token("InspectorLengthReceipt",req.context.root,req.part);if(r->id.empty()||!r->acquire(named.project,history,req.part,preview->previous)||!journal(requestId,"before_original_observer",req,&current,r->id.c_str())){controlError(f,"original_action_pins_or_before_journal_failed_no_setter");return;}
 preview.reset();receipts.push_back(std::move(r));auto&owned=*receipts.back();bool returned=originalNotify(named,current.config,req,owned);bool captured=captureStable(named,providers,req,history,owned.after);auto entry=piano_time::active(owned.project,owned.history)?bridge_edit::top<Entry>(owned.history):nullptr;
 if(entry&&entry!=owned.previous&&partLengthHistoryEntryState(entry,1))owned.entry=partLengthRetainHistoryEntry(entry);owned.historyOwned=owned.entry&&top(owned,owned.entry);
 Effect result;if(captured)result=effect(owned.before,owned.after,req);owned.verified=returned&&captured&&result.ok();bool musicChanged=captured&&!sameMusic(owned.before,owned.after);bool configChanged=captured&&!sameConfig(owned.before.config,owned.after.config);
 owned.parameterOnly=captured&&!musicChanged&&!owned.historyOwned&&top(owned,owned.previous);owned.phase=captured&&(owned.historyOwned||owned.parameterOnly)?Phase::Applied:Phase::Unknown;owned.error=!returned?"original_observer_or_momentary_release_result_unknown":!captured?"post_action_full_snapshot_unknown":!result.ok()?result.error:!owned.historyOwned&&musicChanged?"native_music_changed_without_owned_history_entry":nullptr;
 bool logged=journal(requestId,"after_original_observer",req,captured?&owned.after:nullptr,owned.id.c_str());if(!logged&&!owned.error)owned.error="post_action_journal_failed_receipt_preserved";
 bool releaseNoEffect=captured&&!musicChanged&&!configChanged&&!owned.historyOwned&&owned.parameterOnly;
 bool ok=owned.verified&&!owned.error&&(owned.historyOwned||owned.parameterOnly);fprintf(f,"\"ok\":%s,\"submitted\":%s,\"original_action_called\":%s,\"receipt_preserved\":%s,\"CanInterpret_called\":true,\"CanInterpret_raw\":%d,\"Action_release_remaining_refs\":%u,\"direct_Interpret_intercepted\":false,\"execution_route\":\"original_Inspector_observer_native_synchronous_GAction_service\",\"native_history_entry_observed\":%s,\"changed_current_lengths\":%u,\"changed_temporary_corrections\":%u,\"known_music_changed\":%s,\"music_effect_verified\":%s,\"source_correction_arithmetic_verified\":%s,\"exact_kind0_scale_prediction_verified\":%s,\"requested_amount\":%d,\"accepted_effective_percent\":",ok?"true":"false",owned.actions?"true":"false",owned.actions?"true":"false",releaseNoEffect?"false":"true",canResult.raw,canResult.releaseRaw,owned.historyOwned?"true":"false",result.lengthChanged,result.correctionChanged,musicChanged?"true":"false",owned.verified&&musicChanged?"true":"false",result.sourceCorrection?"true":"false",result.exactScalePrediction&&result.ok()?"true":"false",req.amount);
 if(req.action==CoreAction::ScaleLength||req.action==CoreAction::ScaleLegato)fprintf(f,"%d",piano_inspector_length_core::acceptedPercent(req.amount));else fputs("null",f);fputs(",\"receipt\":",f);emitReceipt(f,owned);fputs(",\"before\":",f);emitSnapshot(f,owned.before);fputs(",\"after\":",f);emitSnapshot(f,owned.after);fputs(",\"error\":",f);jsonString(f,owned.error);fputs(",\"automatic_retry\":false,\"save_called\":false,\"persistence_verified\":false}",f);
 if(releaseNoEffect)receipts.pop_back();
}
static bool cacheRestorable(const Config&actual,const Config&original){Config wanted=actual;wanted.length.values[0].integer=original.length.values[0].integer;wanted.flags[2]=(wanted.flags[2]&~(1u<<9))|(original.flags[2]&(1u<<9));return sameConfig(wanted,original);}
static bool restoreCaches(piano_named_native::Context&c,const Config&actual,const Config&original,Receipt&r){
 if(!cacheRestorable(actual,original)){r.error="configuration_has_changes_outside_original_slider_and_enabled_cache_compensation";return false;}
 if(actual.length.values[0].integer!=original.length.values[0].integer){bool attempted=false;bool ok=formalSet(c,actual.length.values[0],original.length.values[0].integer,false,&attempted);if(attempted)++r.cacheSets;if(!ok){r.error="formal_slider_cache_compensation_unknown_no_music_replay";return false;}}
 if(actual.flags[2]!=original.flags[2]){++r.cacheSets;if(!formalEnabled(c,actual.length.values[2],(original.flags[2]&(1u<<9))!=0)){r.error="formal_Overlap_enabled_compensation_unknown";return false;}}return true;
}
static bool currentFor(piano_named_native::Context&c,piano_inspector_native::Providers&p,const Receipt&r,Snapshot&out){return piano_time::active(r.project,r.history)&&c.project==r.project&&captureStable(c,p,r.request,r.history,out);}
static bool undoEntry(piano_named_native::Context&c,piano_inspector_native::Providers&p,Receipt&r,BridgeUnknown*entry,BridgeUnknown*previous,const Snapshot&expectedCurrent,const Snapshot&musicExpectedAfter,unsigned long long id,const char*phase,Snapshot&after){
 Snapshot now;if(!entry||!top(r,entry)||!partLengthHistoryEntryState(entry,1)||!currentFor(c,p,r,now)||!same(now,expectedCurrent)){r.error="qualified_Undo_entry_or_complete_current_snapshot_mismatch_no_Undo";return false;}
 if(!journal(id,phase,r.request,&now,r.id.c_str())){r.error="before_qualified_Undo_journal_failed_no_Undo";return false;}
 r.phase=Phase::Unknown;++r.undos;bool called=bridge_edit::step<Flag>(r.history,5);bool captured=currentFor(c,p,r,after);
 bool restored=called&&captured&&sameMusic(after,musicExpectedAfter)&&sameSelected(after.selection,musicExpectedAfter.selection)&&top(r,previous)&&bridge_edit::redo<Entry>(r.history)==entry&&partLengthHistoryEntryState(entry,2);
 journal(id,restored?"qualified_Undo_music_verified":"qualified_Undo_not_fully_verified",r.request,captured?&after:nullptr,r.id.c_str());if(!restored){r.error="native_owned_Undo_did_not_restore_exact_music_modifier_storage_and_history_no_replay";return false;}return true;
}
static bool restore(piano_named_native::Context&c,piano_inspector_native::Providers&p,Receipt&r,unsigned long long id,const char*expectedTool){
 Snapshot now;if(!currentFor(c,p,r,now)){r.error="current_complete_owned_scene_unavailable_no_restore";return false;}
 if(r.phase==Phase::Unknown||r.phase==Phase::Attempted){r.error="unknown_previous_result_requires_inspection_not_replay";return false;}
 if(r.phase==Phase::Applied){
  if(!same(now,r.after)||!top(r,r.historyOwned?r.entry:r.previous)){r.error="original_after_snapshot_or_history_changed_no_restore";return false;}
  if(r.request.action==CoreAction::Overlap&&now.config.overlap!=r.before.config.overlap){
   Request compensation=r.request;compensation.amount=r.before.config.overlap;strcpy_s(compensation.context.expected,expectedTool);
   piano_tool_native::Capture context(compensation.context);auto eligibility=can(context,c,compensation);if(eligibility.error||!eligibility.called||eligibility.raw<=0){r.error=eligibility.error?eligibility.error:"preference_compensation_requires_current_positive_Piano_CanInterpret";return false;}
   Snapshot still;if(!currentFor(c,p,r,still)||!same(still,now)||!top(r,r.historyOwned?r.entry:r.previous)){r.error="state_changed_before_preference_compensation_no_setter";return false;}
   if(!journal(id,"before_original_Overlap_preference_compensation_Action",compensation,&now,r.id.c_str())){r.error="before_preference_compensation_journal_failed_no_setter";return false;}
   auto previous=r.historyOwned?r.entry:r.previous;auto oldActions=r.actions;r.phase=Phase::Unknown;bool returned=originalNotify(c,now.config,compensation,r);bool captured=currentFor(c,p,r,r.compensation);void*entry=piano_time::active(r.project,r.history)?bridge_edit::top<Entry>(r.history):nullptr;
   if(entry&&entry!=previous&&partLengthHistoryEntryState(entry,1))r.compensationEntry=partLengthRetainHistoryEntry(entry);
   bool cfg=captured&&cacheRestorable(r.compensation.config,r.before.config);bool owned=r.compensationEntry&&top(r,r.compensationEntry);
   if(returned&&cfg&&owned)r.phase=Phase::CompensationApplied;
   else if(returned&&cfg&&entry==previous&&sameMusic(r.compensation,r.after)&&sameSelected(r.compensation.selection,r.after.selection))r.phase=Phase::UndoReady;
   else if(r.actions==oldActions&&captured&&same(r.compensation,now)&&entry==previous)r.phase=Phase::Applied;
   journal(id,"after_original_Overlap_preference_compensation_Action",compensation,captured?&r.compensation:nullptr,r.id.c_str());
   if(r.phase!=Phase::CompensationApplied&&r.phase!=Phase::UndoReady){r.error="preference_compensation_not_fully_owned_and_captured_no_replay";return false;}now=r.compensation;
  }else r.phase=Phase::UndoReady;
 }
 if(r.phase==Phase::CompensationApplied){
  Snapshot after;auto original=r.historyOwned?r.entry:r.previous;if(!undoEntry(c,p,r,r.compensationEntry,original,r.compensation,r.after,id,"before_compensation_entry_qualified_Undo",after))return false;
  if(!cacheRestorable(after.config,r.before.config)){r.error="configuration_not_restorable_after_compensation_Undo";return false;}r.phase=Phase::UndoReady;now=after;
 }
 if(r.phase==Phase::UndoReady){
  if(!currentFor(c,p,r,now)||!sameMusic(now,r.after)||!sameSelected(now.selection,r.after.selection)||!cacheRestorable(now.config,r.before.config)||!top(r,r.historyOwned?r.entry:r.previous)){r.error="complete_original_after_music_and_restorable_configuration_required_no_Undo";return false;}
  if(r.historyOwned){Snapshot after;if(!undoEntry(c,p,r,r.entry,r.previous,now,r.before,id,"before_original_entry_qualified_Undo",after))return false;now=after;}
  else if(!sameMusic(now,r.before)){r.error="configuration_only_receipt_music_changed_no_history_Undo";return false;}
  r.phase=Phase::MusicUndone;journal(id,"original_music_restored_configuration_pending",r.request,&now,r.id.c_str());
 }
 if(r.phase!=Phase::MusicUndone||!currentFor(c,p,r,now)||!sameMusic(now,r.before)||!sameSelected(now.selection,r.before.selection)||!top(r,r.previous)){r.error="restored_original_music_history_guard_failed_no_cache_setter";return false;}
 if(!journal(id,"before_non_music_cache_compensation",r.request,&now,r.id.c_str())){r.error="before_cache_compensation_journal_failed_no_setter";return false;}
 if(!restoreCaches(c,now.config,r.before.config,r))return false;
 Snapshot final;bool captured=currentFor(c,p,r,final);bool done=captured&&same(final,r.before)&&top(r,r.previous);journal(id,done?"original_full_snapshot_restored":"final_original_snapshot_not_verified",r.request,captured?&final:nullptr,r.id.c_str());if(!done){r.error="final_music_aux_configuration_flags_selection_not_exact_original";return false;}r.error=nullptr;return true;
}
static void inventory(FILE*f,const char*arg){unsigned pid=0;int n=0;if(!arg||sscanf(arg,"expected_pid=%u%n",&pid,&n)!=1||!n||arg[n]||pid!=GetCurrentProcessId()){controlError(f,"explicit_current_PID_required");return;}fprintf(f,"\"ok\":true,\"read_only\":true,\"chain_depth\":%zu,\"receipts\":[",receipts.size());for(size_t i=0;i<receipts.size();++i){if(i)fputc(',',f);emitReceipt(f,*receipts[i]);}fputs("],\"native_mutation_calls\":0}",f);}
static void control(FILE*f,unsigned long long requestId,const char*arg){unsigned pid=0,ancestors=0;char mode[16]{},tokenId[65]{},tool[16]{};int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:receipt_id=%64[0-9a-f]:mode=%15[a-z]:expected_tool=%15[a-z]:include_ancestors=%u%n",&pid,tokenId,mode,tool,&ancestors,&n)!=5||!n||arg[n]||pid!=GetCurrentProcessId()||strlen(tokenId)!=64||ancestors>1||piano_tool::stateIndex(tool)<0||(strcmp(mode,"inspect")&&strcmp(mode,"restore")&&strcmp(mode,"retain"))||receipts.empty()||receipts.back()->id!=tokenId){controlError(f,"current_PID_and_exact_top_owned_receipt_generation_required");return;}
 auto&r=*receipts.back();piano_named_native::Context c;piano_inspector_native::Providers p;Snapshot now;bool context=init(c,p,r.request);bool captured=context&&currentFor(c,p,r,now);
 if(!strcmp(mode,"inspect")){fputs("\"ok\":true,\"read_only\":true,\"receipt\":",f);emitReceipt(f,r);fprintf(f,",\"current_snapshot_complete\":%s,\"matches_original_after_snapshot\":%s,\"matches_original_before_snapshot\":%s,\"history_matches_original_applied_entry\":%s,\"current_snapshot\":",captured?"true":"false",captured&&same(now,r.after)?"true":"false",captured&&same(now,r.before)?"true":"false",r.historyOwned&&top(r,r.entry)?"true":"false");if(captured)emitSnapshot(f,now);else fputs("null",f);fputs(",\"automatic_replay_allowed\":false}",f);return;}
 if(otherPending()||!captured){controlError(f,"complete_current_owned_scene_and_no_other_pending_receipts_required");return;}
 if(!strcmp(mode,"retain")){
  bool all=true;for(auto&x:receipts)all=all&&x->verified&&x->phase==Phase::Applied;
  if((receipts.size()>1&&!ancestors)||!all||!same(now,r.after)||!top(r,r.historyOwned?r.entry:r.previous)){controlError(f,"explicit_whole_verified_chain_and_current_exact_after_required_no_release");return;}
  if(!journal(requestId,"retain_verified_chain_without_Save_or_Undo",r.request,&now,r.id.c_str())){controlError(f,"retain_journal_failed_no_release");return;}
  fprintf(f,"\"ok\":true,\"released_receipts\":%zu,\"saved\":false,\"history_command_called\":false,\"parameter_setter_calls\":0,\"native_mutation_calls\":0}",receipts.size());preview.reset();receipts.clear();return;
 }
 if(ancestors){controlError(f,"restore_one_exact_top_receipt_at_a_time");return;}
 bool done=restore(c,p,r,requestId,tool);fputs("\"ok\":",f);fputs(done?"true":"false",f);fprintf(f,",\"full_original_music_aux_configuration_flags_selection_restored\":%s,\"receipt_preserved\":%s,\"remaining_chain_depth\":%zu,\"recovery_kind\":\"qualified_native_Undo_and_explicit_original_parameter_compensation_not_atomic\",\"receipt\":",done?"true":"false",done?"false":"true",receipts.size()-(done?1:0));emitReceipt(f,r);fputs(",\"automatic_retry\":false,\"save_called\":false,\"error\":",f);jsonString(f,r.error);fputc('}',f);preview.reset();if(done)receipts.pop_back();
}
}
static bool pianoInspectorLengthPending(){return piano_inspector_length::pending();}
static void pianoInspectorLengthCleanup(const char*reason){piano_inspector_length::preview.reset();if(reason&&!strcmp(reason,"bridge_stop"))piano_inspector_length::receipts.clear();}
static void pianoInspectorLengthProjectChanged(uintptr_t root){auto&p=piano_inspector_length::preview;if(p&&p->request.context.root!=root)p.reset();/* Owned/unknown transactions remain visible across an external project switch. */}
