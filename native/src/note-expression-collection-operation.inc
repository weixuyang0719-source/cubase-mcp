#pragma once
#include "note-expression-edit-transaction.hpp"
#include "note-expression-detached-leaf.hpp"
#include "note-expression-collection-effect.hpp"
#include "note-expression-collection-plan.hpp"
#include "note-expression-parameter-time-policy.hpp"
// Included after the existing nested resolver, MappingOps and shared bulk-delete.
static bool stageDeleteNativeBulk(BridgeUnknown*,BridgeUnknown*,const std::vector<BridgeUnknown*>&,const unsigned char*);
namespace ne_collection {
static std::vector<std::string>split(const std::string&s,char delimiter){std::vector<std::string>out;size_t at=0;for(;;){auto end=s.find(delimiter,at);out.push_back(s.substr(at,end==s.npos?s.npos:end-at));if(end==s.npos)break;at=end+1;}return out;}
struct AddRequest{double seconds=0,value=0;};
struct Request{unsigned targetParameter=0;bool missingType=false;note_expression_edit::Scope scope;uintptr_t stream=0,owner=0;note_expression_values::Item witness;std::vector<AddRequest>adds;std::vector<uintptr_t>deletes;};
static bool parse(const char*arg,Request&r){
 // Build 45: add/delete lists were 32 rows each in 2600/1100-byte buffers; now any count up to the request ceiling.
 unsigned long long root=0,part=0,note=0,stream=0,owner=0,witness=0,value=0;unsigned parameter=0;char path[128]{};int used=0;std::string addsText,deletesText;
 {const char*addAt=arg?strstr(arg,":add="):nullptr;const char*delAt=addAt?strstr(addAt,":delete="):nullptr;
  if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||!addAt||!delAt||sscanf(arg,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx:note_id=%llx:stream_id=%llx:owner=%llx:witness=%llx:parameter=%u:expected_value=%16llx:shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_flags%n",&r.scope.pid,&root,path,&part,&note,&stream,&owner,&witness,&parameter,&value,&used)!=10||!used||arg+used!=addAt)return false;
  addsText.assign(addAt+5,delAt);deletesText.assign(delAt+8);if(addsText.empty()||deletesText.empty()||addsText.find(':')!=std::string::npos||deletesText.find(':')!=std::string::npos)return false;}
 if(r.scope.pid!=GetCurrentProcessId()||!root||!part||!note||!stream||!owner||!witness)return false;
 const char*adds=addsText.c_str();const char*deletes=deletesText.c_str();std::unordered_set<uintptr_t> deleteSet;
 r.scope.root=root;r.scope.part=part;r.scope.note_ids.push_back(note);r.stream=stream;r.owner=owner;r.witness.note=note;r.witness.id=witness;r.witness.parameter=parameter;r.targetParameter=parameter;r.witness.owner=owner;memcpy(&r.witness.expected,&value,8);if(!note_expression_values::unit(r.witness.expected))return false;
 char selector[200];snprintf(selector,sizeof(selector),"part_path=%s:part_id=%llx",path,part);if(!midiNoteReadArgument(selector,&r.scope.selector))return false;
 if(strcmp(adds,"-")){auto rows=split(adds,';');for(auto&row:rows){unsigned long long s=0,v=0;int n=0;if(r.adds.size()>=size_t(bridge_ceiling::kRequestItems)||sscanf(row.c_str(),"%16llx,%16llx%n",&s,&v,&n)!=2||row[n])return false;AddRequest x;memcpy(&x.seconds,&s,8);memcpy(&x.value,&v,8);if(!std::isfinite(x.seconds)||fabs(x.seconds)>1000000||!note_expression_values::unit(x.value))return false;r.adds.push_back(x);}}
 if(strcmp(deletes,"-")){auto rows=split(deletes,';');for(auto&row:rows){unsigned long long id=0;int n=0;if(r.deletes.size()>=size_t(bridge_ceiling::kRequestItems)||sscanf(row.c_str(),"%llx%n",&id,&n)!=1||row[n]||!id||!deleteSet.insert((uintptr_t)id).second)return false;r.deletes.push_back(id);}}
 if(r.adds.empty()&&r.deletes.empty())return false;
 // Canonical roundtrip rejects truncation/extra numeric tokens and alternate grammar.
 char head[900];snprintf(head,sizeof(head),"expected_pid=%u:expected_root=%llx:part_path=%s:part_id=%llx:note_id=%llx:stream_id=%llx:owner=%llx:witness=%llx:parameter=%u:expected_value=%016llx:shared_content_policy=allow_linked_parts:mode_policy=preserve_storage_flags:add=",r.scope.pid,root,path,part,note,stream,owner,witness,parameter,value);std::string text=head;
 if(r.adds.empty())text+='-';for(size_t i=0;i<r.adds.size();++i){unsigned long long s=0,v=0;memcpy(&s,&r.adds[i].seconds,8);memcpy(&v,&r.adds[i].value,8);char b[60];snprintf(b,sizeof(b),"%016llx,%016llx",s,v);if(i)text+=';';text+=b;}
 text+=":delete=";if(r.deletes.empty())text+='-';for(size_t i=0;i<r.deletes.size();++i){char b[24];snprintf(b,sizeof(b),"%llx",(unsigned long long)r.deletes[i]);if(i)text+=';';text+=b;}return text==arg;
}
static bool parseMissing(const char*arg,Request&r){
 if(!arg)return false;std::string text=arg;auto at=text.rfind(":new_parameter=");if(at==text.npos)return false;
 auto suffix=text.substr(at+15);unsigned p=0;int n=0;if(sscanf(suffix.c_str(),"%u%n",&p,&n)!=1||suffix[n]||suffix!=std::to_string(p)||!parse(text.substr(0,at).c_str(),r)||!r.deletes.empty()||r.adds.empty()||p==r.witness.parameter)return false;
 for(size_t k=1;k<r.adds.size();++k)if(r.adds[k].seconds<=r.adds[k-1].seconds)return false;
 r.targetParameter=p;r.missingType=true;return true;
}
struct Work{Request request;std::vector<Added>added;FILE*output=nullptr;};
static bool qualify(Work&w,note_expression_edit::State&s){
 auto&r=w.request;note_expression_values::Request q;q.count=1;q.items[0]=r.witness;if(!note_expression_values::qualify(q,s.before)||q.items[0].owner!=r.owner)return false;
 int witness=pointIndex(s.before,r.witness.id),stream=pointIndex(s.before,r.stream);if(witness<0||stream<0||s.before.points[witness].parent!=stream||s.before.points[stream].contents!=r.owner)return false;
 if(r.missingType){for(const auto&n:s.before.notes)if(n.id==r.witness.note)for(int k=0;k<n.count;++k){const auto&x=s.before.points[n.first+k];if(x.kind==3&&x.nativeParameter==r.targetParameter)return false;}}
 for(auto id:r.deletes){int i=pointIndex(s.before,id);if(i<0||s.before.points[i].parent!=stream||s.before.points[i].kind!=3||s.before.points[i].nativeParameter!=r.witness.parameter||s.before.points[i].contents)return false;}return true;
}
static MidiNoteBatchStage stage(Work&w,note_expression_edit::State&s,BridgeUnknown*const*notes,BridgeUnknown*partContext,BridgeUnknown*edit,const unsigned char*h){
 MidiNoteBatchStage out;out.error="NE_collection_not_staged";auto&r=w.request;BridgeUnknown*leaf=nullptr,*context=nullptr,*cp=nullptr,*ep=nullptr;std::vector<BridgeUnknown*>deleted;std::vector<Command>commands;
 if(!midiNoteTimeBinary(h)||!noteExpressionValuesBinary(h)){out.error="NE_existing_time_and_value_binary_required";return out;}
 auto done=[&](){for(auto*g:deleted)g->release();if(ep)ep->release();if(cp)cp->release();if(context)context->release();if(leaf)leaf->release();};
 unsigned char iid[16];memcpy(iid,h+0x7794438,16);uintptr_t vt=0,owner=0,macro=1;
 if(!midiNoteTimeEditModeZero(edit,h)||!note_expression_values::resolve(notes[0],partContext,r.witness,s.before,h,&leaf,&context)||!midiEventValueContext(context,h)||context->query(iid,(void**)&cp)!=OK||!cp||!note_expression_census::field((uintptr_t)cp,0,vt)||vt!=(uintptr_t)h+0x61d4d78||!note_expression_census::field((uintptr_t)cp,0x30,owner)||owner!=r.owner||edit->query(iid,(void**)&ep)!=OK||!ep||!note_expression_census::field((uintptr_t)ep,0x28,macro)||macro){done();out.error="NE_collection_exact_stream_owner_and_empty_mode0_required";return out;}
 // Removing the whole direct collection then re-adding survivors is the shared
 // order-preserving strategy: Undo can restore the exact original leaf order.
 int streamIndex=pointIndex(s.before,r.stream);std::vector<uintptr_t>all;
 if(!r.deletes.empty())for(auto&x:s.before.points)if(x.parent==streamIndex){
  if(all.size()>=size_t(bridge_ceiling::kMidiEventsPerPart)||x.kind!=3||!x.complete||x.contents){done();out.error="NE_bounded_terminal_leaf_stream_required";return out;}all.push_back(x.id);
 }
 for(auto id:all){auto item=r.witness;item.id=id;int i=pointIndex(s.before,id);item.parameter=s.before.points[i].nativeParameter;item.expected=s.before.points[i].value;BridgeUnknown*g=nullptr,*c=nullptr;
  if(!note_expression_values::resolve(notes[0],partContext,item,s.before,h,&g,&c)){if(g)g->release();if(c)c->release();done();out.error="NE_delete_exact_existing_stream_membership_required";return out;}
  BridgeUnknown*primary=nullptr;uintptr_t actualOwner=0;bool same=c->query(iid,(void**)&primary)==OK&&primary&&note_expression_census::field((uintptr_t)primary,0x30,actualOwner)&&actualOwner==owner;if(primary)primary->release();c->release();
  if(!same){g->release();done();out.error="NE_delete_context_owner_changed";return out;}deleted.push_back(g);
 }
 if(!deleted.empty()){
  Command cmd;cmd.remove=true;cmd.owner=owner;for(auto*g:deleted)cmd.primaries.push_back((uintptr_t)g-0x20);
  if(!stageDeleteNativeBulk(edit,context,deleted,h)){done();out.error="NE_original_bulk_delete_stage_failed";return out;}commands.push_back(cmd);
  using Add=Result(*)(void*,void*,void*);
  for(auto*g:deleted)if(!contains(r.deletes,(uintptr_t)g)){g->addRef();if(!midiNoteTimeEditModeZero(edit,h)||slot<Add>(edit,5)(edit,context,g)!=OK){g->release();done();out.error="NE_original_survivor_Add_stage_failed";return out;}Command c;c.owner=owner;c.primaries.push_back((uintptr_t)g-0x20);commands.push_back(c);}
 }
 int witnessIndex=pointIndex(s.before,r.witness.id);auto&old=s.before.points[witnessIndex];
 for(auto&a:r.adds){note_expression_time_native::MappingOps mapping((uintptr_t)cp,h);auto time=note_expression_time::qualify(old.native,old.scalar,a.seconds,mapping);if(!time.available){done();out.error="NE_add_nested_project_seconds_qualification_required";return out;}
  ne_detached_leaf_candidate::Leaf created;auto error=ne_detached_leaf_candidate::initialize(const_cast<unsigned char*>(h),r.targetParameter,a.value,created);if(error){done();out.error=error;return out;}
  using SetTime=Result(*)(void*,void*,double,void*);using GetTime=double(*)(void*,void*);using Add=Result(*)(void*,void*,void*);
  Point expected;expected.id=(uintptr_t)created.generic;bool initialized=slot<SetTime>(created.generic,21)(created.generic,context,time.acceptedSeconds,nullptr)==OK&&mapping.stable()&&note_expression_census::payload(expected,h);
  expected.parent=pointIndex(s.before,r.stream);expected.scalar=slot<GetTime>(created.generic,20)(created.generic,context);expected.attributeFrame=note_native_attributes::capture(note_expression_census::read,nullptr,expected.attributes,(uintptr_t)h);expected.payloadRead=initialized;expected.timeRead=initialized&&std::isfinite(expected.scalar);expected.complete=expected.headerRead&&expected.payloadRead&&expected.timeRead&&expected.attributeFrame.valuesComplete;
  if(!expected.complete||expected.kind!=3||expected.contents||expected.nativeParameter!=r.targetParameter||!note_expression_census::bits(expected.value,a.value)||!note_expression_census::bits(expected.native,time.targetLocal)||!note_expression_census::bits(expected.scalar,time.acceptedSeconds)||pointIndex(s.before,expected.id)>=0){created.release();done();out.error="NE_detached_leaf_exact_payload_time_readback_required";return out;}
  for(auto&x:w.added){if(x.expected.id==expected.id){created.release();done();out.error="NE_factory_duplicate_detached_identity";return out;}if(r.missingType&&x.expected.nativeParameter==expected.nativeParameter&&x.expected.native==expected.native){created.release();done();out.error="NE_same_parameter_canonical_time_collision";return out;}}
  if(!midiNoteTimeEditModeZero(edit,h)||slot<Add>(edit,5)(edit,context,created.typed)!=OK){created.release();done();out.error="NE_original_nested_Add_stage_failed";return out;}created.typed=nullptr;created.generic->release();created.generic=nullptr;w.added.push_back(Added{expected,r.stream});Command cmd;cmd.owner=owner;cmd.primaries.push_back(expected.id-0x20);commands.push_back(cmd);
 }
 PlanDiagnostic diagnostic;bool exact=midiNoteTimeEditModeZero(edit,h)&&plan(ep,commands,h,&diagnostic);if(!exact&&w.output){fputs("\"collection_plan_diagnostic\":",w.output);emitPlanDiagnostic(w.output,diagnostic);fputc(',',w.output);}done();if(!exact){out.error="NE_collection_actual_aggregate_plan_mismatch";return out;}out.error=nullptr;out.targets=1;out.commands=(int)commands.size();s.staged=true;return out;
}
static void editImpl(FILE*f,unsigned long long id,const char*arg,bool missing){auto w=std::make_shared<Work>();w->output=f;if(!(missing?parseMissing(arg,w->request):parse(arg,w->request))){controlError(f,"closed_NE_existing_stream_collection_request_required");return;}
 note_expression_edit::Callbacks c;c.qualify=[w](note_expression_edit::State&s){return qualify(*w,s);};c.stage=[w](note_expression_edit::State&s,BridgeUnknown*const*n,BridgeUnknown*p,BridgeUnknown*e,const unsigned char*h){return stage(*w,s,n,p,e,h);};c.effect=[w](const note_expression_edit::State&s,const Frame&a){auto&r=w->request;return effect(s.before,a,r.witness.note,r.stream,r.targetParameter,r.deletes,w->added);};
 c.emit=[w](FILE*f,const Frame&a){fputc('[',f);bool first=true;for(auto&x:a.points)if(x.kind==3){if(!first)fputc(',',f);first=false;fprintf(f,"{\"point_id\":\"%llx\",\"native_parameter_u32\":%u,\"stored_native\":%.17g,\"formal_seconds\":%.17g,\"normalized\":%.17g}",(unsigned long long)x.id,x.nativeParameter,x.native,x.scalar,x.value);}fputc(']',f);};c.units="qualified_nested_project_seconds; SDK_native_parameter_u32; normalized_binary64";c.scope="explicit_single_existing_Note_stream_leaf_Add_Delete; preserve_old_storage_flags; no_continuous_or_DSP_claim; no_missing_stream_creation";
 note_expression_edit::run(f,id,w->request.scope,c);
}
static void edit(FILE*f,unsigned long long id,const char*arg){editImpl(f,id,arg,false);}
static void addMissing(FILE*f,unsigned long long id,const char*arg){editImpl(f,id,arg,true);}
}
