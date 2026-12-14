#include "bridge-edit-ambient.hpp"
#include "piano-nudge-config-read.hpp"
#include "piano-nudge-step-projection.hpp"
#include "piano-length-snap-read.hpp"
#include "piano-time-effect.hpp"
#include "piano-legato-configuration.hpp"
// After piano-tool-direct-operation.inc, quantize-settings-operation.inc and Part geometry core.
// Same registered GAction/Message API; actual MTime PRIMARY Message receiver,
// New five command identities are catalog-backed, NOT yet host CanInterpret-proven.
#include <functional>
#include <type_traits>
namespace piano_time {
using Entry=void*(*)(void*);using Flag=bool(*)(void*);
struct Native:direct_piano_action::Native {
 std::function<bool()>guard;
 const char*category="Quantize Category";
 explicit Native(piano_tool_native::Capture&c):direct_piano_action::Native(c){}
 void*construct(void*p,const char*command){repeat_action_native::State s{image};return repeat_action_native::construct(&s,p,category,command);}
 bool messageRole(){
  static constexpr const auto& expected = ::compat_pins::tokens.k967;unsigned char bytes[16]{};uintptr_t vt=0,fn=0;
  return ownerPin&&nativeWindowContextRead((uintptr_t)ownerPin,&vt,8)&&vt==image+0x62c53c8&&nativeWindowContextRead(vt+0xb0,&fn,8)&&fn==image+0x3783890&&nativeWindowContextRead(fn,bytes,16)&&! compat_pins::compare(bytes,expected,16);
 }
 bool acquire(){if(!direct_piano_action::Native::acquire())return false;if(!fresh()){error="retained_MTime_primary_Quantize_Message_profile_or_context_failed";clear();return false;}return true;}
 bool fresh(){return direct_piano_action::Native::fresh()&&messageRole()&&(!guard||guard());}
 int send(void*action,bool interpret){
  // Base acquisition retains MTime and reuses established current context checks.
  // Its embedded Tool recipient is NEVER called for Quantize. Actual target is
  // the retained MTime primary Message slot+b0, matching native owner forwarding.
  alignas(16)unsigned char message[0x40]{};
  using Ctor=void*(*)(void*,const char*);using Put=bool(*)(void*,const char*,void*,bool);using Dtor=void(*)(void*);using Handler=int(*)(void*,void*);
  void*p=((Ctor)(image+0x4555d10))(message,interpret?"Interpret":"CanInterpret");if(p!=message){error="Message_constructor_return_mismatch";return -1;}
  struct Envelope{uintptr_t image;void*p;~Envelope(){((Dtor)(image+0x4555db0))(p);}}envelope{image,p};
  if(!((Put)(image+0x4555e70))(message+0x18,"Action",action,false)){error="Message_borrowed_Action_attachment_failed";return -1;}
  if(!fresh()){error="exact_MTime_primary_Message_role_or_context_changed_no_call";return -1;}
  uintptr_t fn=0;if(!nativeWindowContextRead(image+0x62c53c8+0xb0,&fn,8)||fn!=image+0x3783890){error="MTime_primary_Message_method_changed_no_call";return -1;}
  int result=((Handler)fn)((void*)ownerPin,message);
  if(interpret){
   // Original synchronous post-Interpret observer broadcast; this does not choose
   // the execution receiver. Preserve it even if the native result is nonpositive.
   using Get=void*(*)(void*);using Service=void*(*)();using Notify=void(*)(void*,void*,void*);
   uintptr_t nameVT=0,categoryVT=0,textFn=0;
   if(!nativeWindowContextRead((uintptr_t)action+0x60,&nameVT,8)||!nativeWindowContextRead((uintptr_t)action+0x48,&categoryVT,8)||nameVT!=image+0x5ec8c78||categoryVT!=nameVT||!nativeWindowContextRead(nameVT+0x10,&textFn,8)||textFn!=image+direct_piano_action::actionTextGetter){error="post_Interpret_Action_text_role_changed_effect_requires_inspection";return -1;}
   void*service=((Service)(image+0x49323b0))();uintptr_t serviceVT=0,notifyFn=0;
   if((uintptr_t)service!=image+0x77c67d8||!nativeWindowContextRead((uintptr_t)service,&serviceVT,8)||serviceVT!=image+0x6610738||!nativeWindowContextRead(serviceVT+0x10,&notifyFn,8)||notifyFn!=image+0x49325a0){error="post_Interpret_observer_service_role_changed_effect_requires_inspection";return -1;}
   void*name=((Get)textFn)((unsigned char*)action+0x60);void*category=((Get)textFn)((unsigned char*)action+0x48);
   ((Notify)notifyFn)(service,category,name);originalPostNotifyCalled=true;
  }
  return result;
 }
};
template<class Ops>direct_owner_action::Result runAction(Ops&ops,const char*command){
 direct_owner_action::Result r;if(!ops.acquire()){r.error="exact_retained_owner_context_acquisition_failed";return r;}r.acquired=true;
 auto done=[&]{ops.clear();return r;};
 void*storage=ops.allocate();if(!storage){r.error="GAction_allocation_failed";return done();}
 void*action=ops.construct(storage,command);if(action!=storage){r.error="GAction_constructor_return_mismatch_no_unknown_release";return done();}r.constructed=true;
 if(!ops.role(action)){r.error="GAction_role_mismatch_no_unknown_release";return done();}r.typed=true;
 auto release=[&]{r.released=true;r.releaseRaw=ops.release(action);/* Remaining native references are recorded, not evidence of asynchronous execution. */return done();};
 if(!ops.fresh()){r.error="exact_owner_context_changed_before_CanInterpret";return release();}
 r.canCalled=true;r.canRaw=ops.send(action,false);if(r.canRaw<=0){r.error="exact_owner_CanInterpret_not_positive";return release();}
 if(!ops.fresh()){r.error="exact_owner_context_changed_after_CanInterpret";return release();}
 r.interpretCalled=true;r.interpretRaw=ops.send(action,true);if(r.interpretRaw<=0)r.error="exact_owner_Interpret_not_positive_inspect_effect_no_retry";
 return release();
}
struct Request{piano_tool_native::Request context;uintptr_t part=0;const piano_time_effect::Command*command=nullptr;std::string configuration;bool overlap=false,functions=false;};
static bool parse(const char*s,Request&r,bool probe,bool functions=false){
 r.functions=functions;
 unsigned long long root=0,hwnd=0,part=0;char command[32]{},tool[16]{},tok[65]{};int n=0;
 if(!s||strlen(s)>3900||sscanf(s,"expected_pid=%u:expected_root=%llx:hwnd=%llx:part_id=%llx:command=%31[a-z_]:expected_tool=%15[a-z]:configuration=%64[0-9a-z_]:%n",&r.context.pid,&root,&hwnd,&part,command,tool,tok,&n)!=7||!n||!r.context.pid||!root||!hwnd||!part||piano_tool::stateIndex(tool)<0)return false;
 r.context.root=root;r.context.hwnd=hwnd;r.part=part;strcpy_s(r.context.expected,tool);r.configuration=tok;
 if(probe){if((functions?strcmp(command,"discover_functions"):(strcmp(command,"discover")&&strcmp(command,"discover_overlap")))||strcmp(tok,"read_current"))return false;r.overlap=!strcmp(command,"discover_overlap");}
 else{r.command=piano_time_effect::find(command);if(!r.command||piano_time_effect::function(r.command->action)!=functions||strlen(tok)!=64||strspn(tok,"0123456789abcdef")!=64)return false;r.overlap=piano_time_effect::overlap(r.command->action);}
 return parseFormalEditorSelectionRequest(s+n,true,r.context.selection)&&r.context.selection.scope==FormalSelectionScope::AllEditorMemberParts&&r.context.selection.mode==FormalSelectionMode::Replace&&r.context.selection.domain==FormalSelectionDomain::Notes&&r.context.selection.count;
}
struct Configuration{
 piano_nudge_step_projection::Step step;piano_nudge_config_read::State nudge;piano_legato_configuration::State legato;piano_named::Frame named;quantize_executor_snapshot::State grid;piano_length_snap_read::State length;std::string token;bool available=false,overlap=false;const char*error="configuration_not_captured";
};
static std::string digest(const std::string&bytes){BCRYPT_ALG_HANDLE a=nullptr;BCRYPT_HASH_HANDLE h=nullptr;unsigned char o[32]{};bool ok=BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&BCryptCreateHash(a,&h,nullptr,0,nullptr,0,0)>=0&&BCryptHashData(h,(PUCHAR)bytes.data(),(ULONG)bytes.size(),0)>=0&&BCryptFinishHash(h,o,32,0)>=0;if(h)BCryptDestroyHash(h);if(a)BCryptCloseAlgorithmProvider(a,0);if(!ok)return {};char hex[65]{};for(unsigned i=0;i<32;++i)sprintf(hex+2*i,"%02x",o[i]);return hex;}
static bool configSame(const Configuration&a,const Configuration&b){return a.available&&b.available&&a.overlap==b.overlap&&a.token==b.token&&piano_legato_configuration::same(a.legato,b.legato)&&piano_named::same(a.named,b.named)&&(a.overlap||(quantize_executor_snapshot::same(a.grid,b.grid)&&piano_length_snap_read::same(a.length,b.length)&&a.nudge.available==b.nudge.available&&(!a.nudge.available||piano_nudge_config_read::same(a.nudge,b.nudge))));}
static Configuration captureConfig(piano_named_native::Context&c,const Request&r){Configuration out;if(!c.capture(out.named)){out.error=c.error?c.error:"named_context_capture_failed";return out;}if(r.overlap||r.functions){out.overlap=true;if(r.functions){out.legato=piano_legato_configuration::capture(c.b,nativeWindowContextRead);}std::string bytes=r.functions?"Cubase15-PianoFunctions-no-numeric-settings-v1":"Cubase15-PianoOverlap-no-numeric-settings-v1";auto add=[&](const void*p,size_t n){bytes.append((const char*)p,n);};add(&r.context.pid,sizeof(r.context.pid));add(&r.context.root,sizeof(r.context.root));add(&r.context.hwnd,sizeof(r.context.hwnd));add(&r.part,sizeof(r.part));if(r.functions){add(&out.legato.available,sizeof(out.legato.available));add(&out.legato.owner,sizeof(out.legato.owner));add(&out.legato.overlap,sizeof(out.legato.overlap));add(&out.legato.selectedOnly,sizeof(out.legato.selectedOnly));}add(&r.context.selection.count,sizeof(r.context.selection.count));for(unsigned i=0;i<r.context.selection.count;++i)add(&r.context.selection.ids[i],sizeof(r.context.selection.ids[i]));out.token=digest(bytes);out.available=!out.token.empty();out.error=out.available?nullptr:"configuration_digest_failed";return out;}out.nudge=piano_nudge_config_read::capture(c.b,c.source.mtime,nativeWindowContextRead);out.step=piano_nudge_step_projection::capture(c.b,out.nudge,nativeWindowContextRead);if(r.command&&!strcmp(r.command->category,"Nudge")&&!out.nudge.available){out.error=out.nudge.error;return out;}out.grid=quantize_executor_snapshot::capture(c.b,nativeWindowContextRead);
 int length=piano_named::index("length_quantize_link");if(length<0||!out.named.rows[length].valueKnown||out.named.rows[length].error){out.error="required_lengthSnap_typed_native_integer_unavailable";return out;}out.length=piano_length_snap_read::capture(c.b,out.named.rows[length].binding,nativeWindowContextRead);if(!out.length.available){out.error=out.length.error;return out;}if(!out.grid.available){out.error=out.grid.error?out.grid.error:"required_quantize_execution_model_unavailable";return out;}
 std::string bytes="Cubase15-PianoTime-current-config-v1";auto add=[&](const void*p,size_t n){bytes.append((const char*)p,n);};add(&r.context.pid,sizeof(r.context.pid));add(&r.context.root,sizeof(r.context.root));add(&r.part,sizeof(r.part));add(&r.context.hwnd,sizeof(r.context.hwnd));
 for(unsigned i=0;i<piano_named::count;++i){if(piano_named::keys[i].volatileValue)continue;auto&d=out.named.rows[i];add(&d.binding,sizeof(d.binding));add(&d.vtable,sizeof(d.vtable));add(&d.id,sizeof(d.id));add(&d.type,sizeof(d.type));add(&d.valueKnown,sizeof(d.valueKnown));if(d.valueKnown)add(&d.integer,sizeof(d.integer));add(&d.rangeKnown,sizeof(d.rangeKnown));if(d.rangeKnown){add(&d.minimum,sizeof(d.minimum));add(&d.maximum,sizeof(d.maximum));}}
 add(&out.length.binding,sizeof(out.length.binding));add(&out.length.model,sizeof(out.length.model));add(&out.length.modelVT,sizeof(out.length.modelVT));add(&out.length.raw,sizeof(out.length.raw));bytes+=piano_nudge_config_read::bytes(out.nudge);add(&out.step.available,sizeof(out.step.available));if(out.step.available){add(&out.step.descriptor,sizeof(out.step.descriptor));add(&out.step.raw,sizeof(out.step.raw));add(&out.step.canonical,sizeof(out.step.canonical));}bytes+=quantize_executor_snapshot::token(out.grid,r.context.pid,r.context.root);out.token=digest(bytes);out.available=!out.token.empty();out.error=out.available?nullptr:"configuration_digest_failed";return out;
}
static void emitConfig(FILE*f,const Configuration&c,const Request&r){if(r.functions){fputs("{\"Legato_current_native_preferences\":",f);piano_legato_configuration::emit(f,c.legato);fputs(",",f);}else fputc('{',f);fprintf(f,"\"command_configuration_role\":\"%s\",",r.functions?"MIDI_note_functions_no_LengthQuantize_grid_input":c.overlap?"overlap_commands_no_LengthQuantize_grid_or_Legato_preference_input":"native_current_editor_time_configuration");fprintf(f,"\"available\":%s,\"state_token\":",c.available?"true":"false");if(c.available)jsonString(f,c.token.c_str());else fputs("null",f);fputs(",\"prerequisite_error\":",f);jsonString(f,c.error);fprintf(f,",\"lengthSnap_backing_model_available\":%s,\"lengthSnap_backing_model_token\":\"%llx\",\"lengthSnap_backing_raw_word\":",c.length.available?"true":"false",(unsigned long long)c.length.model);if(c.length.available)fprintf(f,"%u",unsigned(c.length.raw));else fputs("null",f);fputs(",\"lengthSnap_cached_integer_and_backing_word_roles_separate\":true,\"optional_unknown_observations_block_submission\":false",f);fputs(",\"semantics\":\"native_current_editor_configuration\",\"LengthQuantize_numeric_unit_mapping\":\"unassessed\",\"Nudge_grid_LinkToGrid_primary_independent_mapping\":\"unassessed_not_claimed_bound\",\"explicit_grid_write_supported\":false,\"all_native_command_inputs_bound\":false,\"named_editor_raw_parameters\":",f);piano_named_native::emitFrame(f,(uintptr_t)GetModuleHandleW(nullptr),c.named);fprintf(f,",\"Nudge_model_available\":%s,\"Nudge_complete_model_bound_by_configuration_token\":%s,\"Nudge_controller_token\":\"%llx\",\"Nudge_model_cells_c0_through_e0\":[",c.nudge.available?"true":"false",c.nudge.available?"true":"false",(unsigned long long)c.nudge.controller);if(c.nudge.available)for(int i=0;i<9;++i)fprintf(f,"%s%d",i?",":"",c.nudge.model.cells[i]);fprintf(f,"],\"Nudge_link_to_grid\":%s,\"Nudge_follow_primary_time_format\":%s,\"Nudge_effective_step_projection_available\":%s",c.nudge.model.link?"true":"false",c.nudge.model.follow?"true":"false",c.step.available?"true":"false");if(c.step.available)fprintf(f,",\"Nudge_independent_step_canonical_seconds\":%.17g,\"Nudge_step_original_descriptor_kind\":%u,\"Nudge_step_raw_original_descriptor_domain\":%.17g",c.step.canonical,c.step.descriptor.kind,c.step.raw);fputs(",\"quantize_execution_raw_snapshot\":",f);quantize_executor_snapshot::emit(f,c.grid,r.context.pid,r.context.root);fputs(",\"quantize_model_raw_fields_hex\":\"",f);if(c.grid.available)for(auto b:c.grid.fields)fprintf(f,"%02x",b);fputs("\"}",f);}
static bool initNamed(piano_named_native::Context&c,const Request&r){c.pid=r.context.pid;c.root=r.context.root;c.request=r.context.selection;c.request.scope=FormalSelectionScope::ExplicitPart;return c.acquire();}
using quantize_content::Entry;using quantize_content::Flag;
struct ExpressionPart{uintptr_t id=0;std::shared_ptr<note_expression_census::NestedFrame> frame;};
struct Frame:part_geometry::Frame{std::vector<ExpressionPart>expression;std::vector<std::pair<uintptr_t,double>>formalEnds;bool expressionComplete=false;};

static bool alignNormal(const DynamicNormalLeftFrame&,const DynamicNormalLeftFrame&,DynamicNormalLeftFrame&,uintptr_t&);

// Preserve the note-to-subtree association across independent enumerations.
// Ordering the private Note rows leaves each original subtree in its native order.
static note_expression_census::NestedFrame peerExpression(const MidiCensusFind&found,const unsigned char*h,const MidiDynamicRead&read){
 struct NoteRows{std::vector<MidiNoteRow>rows;int count=0;} notes;
 for(const auto&row:read.rows)if(row.vtableMatchesNoteClass)notes.rows.push_back(row);
 std::sort(notes.rows.begin(),notes.rows.end(),[](const MidiNoteRow&a,const MidiNoteRow&b){return a.eventId<b.eventId;});
 notes.count=(int)notes.rows.size();
 return note_expression_census::captureNestedForRows(found,h,notes);
}

static bool captureExpressionPart(BridgeUnknown*project,uintptr_t part,const unsigned char*h,const part_geometry::Peer*peer,Frame&frame){
 MidiNoteReadArgument arg;arg.hasPartId=true;arg.partId=part;MidiCensusFind found;
 if(!midiNoteTimeResolve(project,arg,found)){releaseMidiCensusFind(found);return false;}
 struct Release{MidiCensusFind&found;~Release(){releaseMidiCensusFind(found);}}release{found};
 std::shared_ptr<note_expression_census::NestedFrame> nested;
 if(peer){
  uintptr_t container=0;
  if((uintptr_t)found.event!=peer->id||!part_geometry::containerOf(peer->id,container)||container!=peer->container)return false;
  auto first=std::make_shared<note_expression_census::NestedFrame>(peerExpression(found,h,peer->frame.part.all.read));
  DynamicNormalLeftFrame reread;
  if(!first->complete||!captureNormalLeftFrameResolved(found.event,found.parentContext,found.partContext,h,reread))return false;
  // Native iteration may reorder equal-time peers. Align identities on value copies only.
  if(!normalLeftFramesEqual(peer->frame,reread)){
   DynamicNormalLeftFrame aligned;uintptr_t mismatch=0;
   if(!alignNormal(peer->frame,reread,aligned,mismatch)||!normalLeftFramesEqual(peer->frame,aligned))return false;
  }
  auto second=peerExpression(found,h,reread.part.all.read);
  if(!second.complete||!note_expression_census::sameNested(*first,second)||
     !part_geometry::containerOf(peer->id,container)||container!=peer->container)return false;
  nested=std::move(first);
 }else{
  auto first=std::make_shared<note_expression_census::Frame>(note_expression_census::capture(project,found,h));
  auto second=note_expression_census::capture(project,found,h);
  if(!first->complete||!first->points.empty()||!note_expression_census::same(*first,second))return false;
  nested=std::move(first);
 }
 note_expression_census::HeldRef cc{normalLeftPrimary(found.partContext,h)};if(!cc.p)return false;
 using End=double(*)(void*,void*);
 for(const auto&note:nested->notes){
  double end=((End)(h+0x31882c0))(cc.p,(void*)(note.id-0x20));
  if(!std::isfinite(end))return false;
  frame.formalEnds.push_back({note.id,end});
 }
 frame.expression.push_back({part,std::move(nested)});return true;
}

static bool capture(BridgeUnknown*p,uintptr_t id,const unsigned char*h,Frame&f)try{
 f.expression.clear();f.formalEnds.clear();f.expressionComplete=false;
 if(!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h))return false;
 if(!part_geometry::capture(p,id,h,f)||!captureExpressionPart(p,id,h,nullptr,f))return false;
 for(const auto&peer:f.peers)if(!captureExpressionPart(p,peer.id,h,&peer,f))return false;
 f.expressionComplete=true;return true;
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
struct ExpressionDifference{const char*field="equal";uintptr_t part=0,event=0;const note_expression_census::Note*expected=nullptr,*current=nullptr;};
static bool observedEmptyAttributes(const note_expression_census::Note&n){auto&s=n.attributeFrame;return n.complete&&n.layoutRead&&s.owner==n.attributes&&s.enumerated&&s.valuesComplete&&s.count==0&&s.items.empty();}
static bool expressionsSame(const Frame&a,const Frame&b,const Request*r=nullptr,ExpressionDifference*d=nullptr){
 auto fail=[&](const char*f,uintptr_t p=0,uintptr_t id=0,const note_expression_census::Note*x=nullptr,const note_expression_census::Note*y=nullptr){if(d)*d={f,p,id,x,y};return false;};
 if(!a.expressionComplete||!b.expressionComplete||a.expression.size()!=b.expression.size())return fail("expression_frame_completeness_or_Part_set");
 for(auto&x:a.expression){const ExpressionPart*y=nullptr;unsigned partHits=0;for(auto&v:b.expression)if(v.id==x.id){y=&v;++partHits;}if(partHits!=1||!x.frame||!y->frame)return fail("expression_Part_identity",x.id);auto&old=*x.frame;auto&now=*y->frame;if(!old.complete||!now.complete||old.notes.size()!=now.notes.size())return fail("expression_Part_or_Note_set",x.id);
  // The target retains its established empty-expression edit contract. A remote
  // nonempty subtree is accepted only when its complete native contents match.
  if(x.id!=a.part.all.partId){
   if(!note_expression_census::sameNested(old,now,true))return fail("peer_Note_expression_subtree_changed",x.id);
   continue;
  }
  if(!old.points.empty()||!now.points.empty())return fail("target_Note_expression_outside_edit_scope",x.id);
  for(auto&n:old.notes){const note_expression_census::Note*z=nullptr;unsigned hits=0;for(auto&q:now.notes)if(q.id==n.id){z=&q;++hits;}if(hits!=1)return fail("expression_Note_identity",x.id,n.id,&n,z);
   if(n.contents!=z->contents)return fail("Note_expression_contents_identity",x.id,n.id,&n,z);
   if(n.flags!=z->flags)return fail("Note_raw_flags",x.id,n.id,&n,z);
   bool empty=observedEmptyAttributes(n)&&observedEmptyAttributes(*z);
   if(!empty&&(n.attributes!=z->attributes||!note_native_attributes::same(n.attributeFrame,z->attributeFrame)))return fail("Note_nonempty_or_unproven_attributes",x.id,n.id,&n,z);
   bool target=false;if(r&&x.id==r->part)for(unsigned i=0;i<r->context.selection.count;++i)target=target||r->context.selection.ids[i]==n.id;
   if(!target&&(n.native!=z->native||n.length!=z->length))return fail("Note_stored_native_start_or_length",x.id,n.id,&n,z);
  }}return true;
}
static bool formalEndsSame(const Frame&a,const Frame&b){if(a.formalEnds.size()!=b.formalEnds.size())return false;for(auto&x:a.formalEnds){bool found=false;for(auto&y:b.formalEnds)if(x.first==y.first&&x.second==y.second)found=true;if(!found)return false;}return true;}
struct Comparison{bool equal=false;const char*domain="not_compared";uintptr_t partId=0,eventId=0;ExpressionDifference expression;};
static bool uniqueRead(const MidiNoteRead&r){if(r.count<0||r.count>midiNoteReadCap)return false;for(int i=0;i<r.count;++i){if(!r.rows[i].eventId)return false;for(int j=0;j<i;++j)if(r.rows[i].eventId==r.rows[j].eventId)return false;}return true;}
// ID alignment is ONLY on private value copies, and changes no musical field.
// Preserve each raw native coordinate alongside the row from the same event ID.
static bool alignNormal(const NormalLeftFrame&a,const NormalLeftFrame&b,NormalLeftFrame&out,uintptr_t&failed){
 if(!uniqueRead(a.part.all.read)||!uniqueRead(b.part.all.read)||a.part.all.read.count!=b.part.all.read.count||!uniqueRead(a.curves.read)||!uniqueRead(b.curves.read)||a.curves.read.count!=b.curves.read.count)return false;
 for(int i=0;i<a.part.all.read.count;++i){auto id=a.part.all.read.rows[i].eventId;int at=-1;for(int j=0;j<b.part.all.read.count;++j)if(b.part.all.read.rows[j].eventId==id)at=j;if(at<0){failed=id;return false;}out.part.all.read.rows[i]=b.part.all.read.rows[at];out.part.childNativeStart[i]=b.part.childNativeStart[at];out.part.childNativeLength[i]=b.part.childNativeLength[at];}
 for(int i=0;i<a.curves.read.count;++i){auto id=a.curves.read.rows[i].eventId;const auto*row=midiNoteTimeRow(b.curves.read,id);if(!row){failed=id;return false;}out.curves.read.rows[i]=*row;}return true;
}
// Same ID-only alignment for complete dynamic peer copies; move every
// correlated array together so payload lookup and native-time identity agree.
static bool alignNormal(const DynamicNormalLeftFrame&a,const DynamicNormalLeftFrame&b,DynamicNormalLeftFrame&out,uintptr_t&failed){
 const auto&x=a.part.all;const auto&y=b.part.all;int n=x.read.count;
 auto valid=[](const DynamicNormalLeftFrame&f){const auto&s=f.part.all;size_t n=size_t(s.read.count);if(!s.complete||s.read.count<0||s.extraCount!=s.read.count||s.read.rows.size()!=n||s.read.index.size()!=n||s.extra.size()!=n||s.nativeStarts.size()!=n||s.nativeNoteLengths.size()!=n||f.part.childNativeStart.size()!=n||f.part.childNativeLength.size()!=n)return false;for(int i=0;i<s.read.count;++i)if(!s.read.rows[i].eventId||midiDynamicIndex(s.read,s.read.rows[i].eventId)!=i||s.extra[i].eventId!=s.read.rows[i].eventId)return false;return true;};
 if(!valid(a)||!valid(b)||n!=y.read.count)return false;out=b;
 for(int i=0;i<n;++i){auto id=x.read.rows[i].eventId;int at=midiDynamicIndex(y.read,id);if(at<0){failed=id;return false;}out.part.all.read.rows[i]=y.read.rows[at];out.part.all.extra[i]=y.extra[at];out.part.all.read.index[id]=i;out.part.all.nativeStarts[i]=y.nativeStarts[at];out.part.all.nativeNoteLengths[i]=y.nativeNoteLengths[at];out.part.childNativeStart[i]=b.part.childNativeStart[at];out.part.childNativeLength[i]=b.part.childNativeLength[at];}return true;
}
static Comparison compare(const Frame&a,const Frame&b){Comparison r;r.partId=a.part.all.partId;auto n=std::make_unique<Frame>(b);
 if(!alignNormal(a,b,*n,r.eventId)){r.domain="target_event_identity_set";return r;}
 if(a.container!=b.container){r.domain="target_source_container";return r;}
 if(a.peers.size()!=b.peers.size()){r.domain="peer_identity_set";return r;}
 for(size_t i=0;i<a.peers.size();++i){auto&x=a.peers[i];if(x.id==r.partId){r.domain="peer_identity_set";return r;}for(size_t j=0;j<i;++j)if(a.peers[j].id==x.id){r.domain="peer_identity_set";return r;}int at=-1;unsigned hits=0;for(size_t j=0;j<b.peers.size();++j)if(b.peers[j].id==x.id){at=(int)j;++hits;}if(hits!=1){r.domain="peer_identity_set";r.partId=x.id;return r;}if(!alignNormal(x.frame,b.peers[at].frame,n->peers[at].frame,r.eventId)){r.domain="peer_event_identity_set";r.partId=x.id;return r;}}
 if(!part_geometry::peersSame(a,*n)){r.domain="unrelated_Part_complete_frame";return r;}
 if(a.part.nativeStart!=n->part.nativeStart||a.part.nativeLength!=n->part.nativeLength||a.offset!=n->offset||a.end!=n->end||a.contentOrigin!=n->contentOrigin||a.childOrigin!=n->childOrigin||!normalLeftDescriptorEqual(a.childDescriptor,n->childDescriptor)||!normalLeftDescriptorEqual(a.childOriginDescriptor,n->childOriginDescriptor)||a.part.all.partId!=n->part.all.partId||a.part.all.partStart!=n->part.all.partStart||a.part.all.partDuration!=n->part.all.partDuration){r.domain="target_geometry_or_time_descriptor";return r;}
 if(!partStartFramesEqual(a.part,n->part)){r.domain="target_native_time_or_typed_payload";return r;}
 if(!ccEnvelopeEqual(a.curves,n->curves)){r.domain="target_CC_shape_or_curve_frame";return r;}
 if(!normalLeftFramesEqual(a,*n)){r.domain="target_remaining_complete_frame";return r;}
 if(!expressionsSame(a,b,nullptr,&r.expression)){r.domain=r.expression.field;r.partId=r.expression.part;r.eventId=r.expression.event;return r;}
 if(!formalEndsSame(a,b)){r.domain="formal_GetEnd";for(auto&x:a.formalEnds){double value=0;unsigned hits=0;for(auto&y:b.formalEnds)if(x.first==y.first){value=y.second;++hits;}if(hits!=1||value!=x.second){r.eventId=x.first;break;}}return r;}
 r.equal=true;r.domain="equal_by_event_ID_all_values_preserved";return r;
}
static bool same(const Frame&a,const Frame&b){return compare(a,b).equal;}
static void emitExpressionNote(FILE*f,const note_expression_census::Note*n){if(!n){fputs("null",f);return;}auto&s=n->attributeFrame;fprintf(f,"{\"event_id\":\"%llx\",\"contents\":\"%llx\",\"attributes\":\"%llx\",\"flags\":%u,\"native_start\":%.17g,\"native_length\":%.17g,\"attribute_owner\":\"%llx\",\"attribute_storage\":\"%llx\",\"attribute_capacity\":%d,\"attribute_count\":%d,\"enumerated\":%s,\"values_complete\":%s,\"observed_empty_equivalent\":%s}",(unsigned long long)n->id,(unsigned long long)n->contents,(unsigned long long)n->attributes,n->flags,n->native,n->length,(unsigned long long)s.owner,(unsigned long long)s.storage,s.capacity,s.count,s.enumerated?"true":"false",s.valuesComplete?"true":"false",observedEmptyAttributes(*n)?"true":"false");}
static void emitComparison(FILE*f,const Comparison&r,bool captured){fputs("\"expression_difference_expected\":",f);emitExpressionNote(f,r.expression.expected);fputs(",\"expression_difference_current\":",f);emitExpressionNote(f,r.expression.current);fputc(',',f);fprintf(f,"\"full_frame_captured\":%s,\"full_frame_matches_receipt\":%s,\"comparison_domain\":",captured?"true":"false",captured&&r.equal?"true":"false");jsonString(f,captured?r.domain:"complete_frame_capture_failed");fprintf(f,",\"comparison_part_id\":\"%llx\",\"comparison_event_id\":\"%llx\",\"event_order_comparison\":\"stable_ID_set_then_all_original_strict_values\"",(unsigned long long)r.partId,(unsigned long long)r.eventId);}

static bool formalEnd(const Frame&f,uintptr_t id,double&out){unsigned count=0;for(auto&x:f.formalEnds)if(x.first==id){out=x.second;++count;}return count==1;}

struct Receipt{BridgeUnknown*project=nullptr,*history=nullptr,*entry=nullptr,*previous=nullptr,*partPin=nullptr;uintptr_t part=0;bool pending=false,owned=false,applied=false,redo=false,afterKnown=false,verified=false;bool lastHistoryAttempted=false,lastHistoryUndo=false,lastHistoryInvoked=false,lastHistoryTransition=false,lastHistoryFullFrame=false;const piano_time_effect::Command*profile=nullptr;Frame before,after;~Receipt(){clear();}void clear(){auto p=project,h=history,e=entry,b=previous,t=partPin;project=history=entry=previous=partPin=nullptr;pending=owned=applied=redo=afterKnown=verified=false;lastHistoryAttempted=lastHistoryUndo=lastHistoryInvoked=lastHistoryTransition=lastHistoryFullFrame=false;profile=nullptr;if(e)e->release();if(b)b->release();if(t)t->release();if(h)h->release();if(p)p->release();}};
static void recordHistoryOutcome(Receipt&r,bool undo,bool invoked,bool transition,bool full){r.lastHistoryAttempted=true;r.lastHistoryUndo=undo;r.lastHistoryInvoked=invoked;r.lastHistoryTransition=transition;r.lastHistoryFullFrame=full;if(transition){r.applied=!undo;r.redo=undo&&r.verified;}if(full&&undo)r.verified=true;}
static void emitRecoveryState(FILE*f,const Receipt&r,bool ownership,bool captured,bool equal){bool matched=ownership&&captured&&equal;fprintf(f,"\"last_history_command_attempted\":%s,\"last_history_command_invoked_return\":%s,\"history_undo_transition_verified\":%s,\"history_redo_transition_verified\":%s,\"last_command_full_frame_restored\":%s,\"fresh_expected_frame_verified\":%s,\"needs_explicit_frame_recovery\":%s,\"qualified_explicit_release_available\":%s,\"recovery_status\":",r.lastHistoryAttempted?"true":"false",r.lastHistoryInvoked?"true":"false",r.lastHistoryAttempted&&r.lastHistoryUndo&&r.lastHistoryTransition?"true":"false",r.lastHistoryAttempted&&!r.lastHistoryUndo&&r.lastHistoryTransition?"true":"false",r.lastHistoryFullFrame?"true":"false",matched?"true":"false",r.lastHistoryTransition&&!matched?"true":"false",matched&&r.verified?"true":"false");jsonString(f,!r.lastHistoryAttempted?"original_effect_receipt":!r.lastHistoryTransition?"history_transition_unverified_no_command_replay":!matched?"history_transition_observed_expected_frame_requires_explicit_recovery_no_Undo_Redo_replay":"full_expected_frame_observed_ready_for_explicit_release");fputc(',',f);}
static Receipt receipt;static Frame before,scratch,after;
static bool active(BridgeUnknown*p,void*h){return quantize_content::active(p,h);}
static bool selected(const Request&r,uintptr_t id){for(unsigned i=0;i<r.context.selection.count;++i)if(r.context.selection.ids[i]==id)return true;return false;}
static bool inBounds(const part_geometry::Frame&f){for(int i=0;i<f.part.all.read.count;++i){auto&x=f.part.all.read.rows[i];const auto*e=midiUnifiedExtra(f.part.all,x.eventId);if(!e||(e->kind!=MidiUnifiedNote&&e->kind!=MidiUnifiedCC&&e->kind!=MidiUnifiedPitchBend)||x.start<f.part.all.partStart||x.start>f.end||(e->kind==MidiUnifiedNote&&x.start+x.duration>f.end))return false;}return true;}
static bool overlapInput(const Frame&f,const Request&r){for(int i=0;i<f.part.all.read.count;++i){auto&x=f.part.all.read.rows[i];if(!selected(r,x.eventId))continue;for(int j=i+1;j<f.part.all.read.count;++j){auto&y=f.part.all.read.rows[j];if(selected(r,y.eventId)&&f.part.childNativeStart[i]==f.part.childNativeStart[j])return false;}}return true;}
static bool overlapResult(const Frame&a,const Frame&b,const Request&r){if(!r.overlap)return true;bool mono=r.command->action==piano_time_effect::Action::OverlapMono;
 for(int i=0;i<a.part.all.read.count;++i){auto&x=a.part.all.read.rows[i];if(!selected(r,x.eventId))continue;int at=-1;for(int k=0;k<b.part.all.read.count;++k)if(b.part.all.read.rows[k].eventId==x.eventId)at=k;if(at<0)return false;double bound=a.part.childNativeLength[i];for(int j=0;j<a.part.all.read.count;++j){auto&y=a.part.all.read.rows[j];if(!selected(r,y.eventId)||(mono&&x.pitch!=y.pitch)||a.part.childNativeStart[j]<=a.part.childNativeStart[i])continue;double gap=a.part.childNativeStart[j]-a.part.childNativeStart[i];if(gap<bound)bound=gap;}if(b.part.childNativeLength[at]>bound||(bound==a.part.childNativeLength[i]&&b.part.childNativeLength[at]!=a.part.childNativeLength[i]))return false;}return true;}
// Additional profiles share the native executor, complete frame and exact history receipt.
#include "piano-functions-effect.inc"
static bool effect(const Frame&a,const Frame&b,const Request&r){
 if(r.functions&&r.command&&r.command->action==piano_time_effect::Action::DeleteDoubles)return doublesEffect(a,b,r);
 if(r.functions&&!reverseOrder(a,b,r))return false;
 if(!overlapResult(a,b,r)||!expressionsSame(a,b,&r)||!r.command||!inBounds(a)||(!r.functions&&!inBounds(b))||!part_geometry::peersSame(a,b)||a.part.all.read.count!=b.part.all.read.count||a.part.all.read.count>512)return false;
 auto n=std::make_unique<part_geometry::Frame>(a),o=std::make_unique<part_geometry::Frame>(b);
 for(int i=0;i<a.part.all.read.count;++i){auto id=a.part.all.read.rows[i].eventId;int j=-1,k=-1;for(int z=0;z<b.part.all.read.count;++z)if(b.part.all.read.rows[z].eventId==id)j=z;for(int z=0;z<b.curves.read.count;++z)if(b.curves.read.rows[z].eventId==id)k=z;if(j<0||k<0)return false;
  o->part.all.read.rows[i]=b.part.all.read.rows[j];o->part.childNativeStart[i]=b.part.childNativeStart[j];o->part.childNativeLength[i]=b.part.childNativeLength[j];o->curves.read.rows[i]=b.curves.read.rows[k];
  const auto*extra=midiUnifiedExtra(a.part.all,id);if(!extra)return false;if(extra->kind==MidiUnifiedNote&&selected(r,id)){
   auto&x=a.part.all.read.rows[i];auto&y=o->part.all.read.rows[i];piano_time_effect::Note old{a.part.childNativeStart[i],a.part.childNativeLength[i],x.start,x.duration},now{o->part.childNativeStart[i],o->part.childNativeLength[i],y.start,y.duration};if(!formalEnd(a,id,old.formalEnd)||!formalEnd(b,id,now.formalEnd))return false;if(!piano_time_effect::role(r.command->action,old,now))return false;
   n->part.all.read.rows[i].start=y.start;n->part.all.read.rows[i].duration=y.duration;n->part.childNativeStart[i]=now.nativeStart;n->part.childNativeLength[i]=now.nativeLength;n->curves.read.rows[i].start=o->curves.read.rows[i].start;n->curves.read.rows[i].duration=o->curves.read.rows[i].duration;
  }
 }
 return part_geometry::same(*n,*o);
}
static bool top(bool applied){auto&r=receipt;if(!r.pending||!r.owned||!r.entry||!r.project||!r.history||!active(r.project,r.history)||!partLengthHistoryTransitionBinary(r.history))return false;return applied?bridge_edit::top<Entry>(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,1):bridge_edit::top<Entry>(r.history)==r.previous&&bridge_edit::redo<Entry>(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,2);}
}
static bool pianoTimePending(){return piano_time::receipt.pending;}
static void pianoTimeCleanup(const char*reason){auto&r=piano_time::receipt;if((reason&&!strcmp(reason,"bridge_stop"))||!r.pending||r.owned)r.clear();}
static void pianoTimeProjectChanged(uintptr_t id){auto&r=piano_time::receipt;if(r.project&&(uintptr_t)r.project!=id&&r.owned)r.clear();}

namespace piano_time {
static quantize_command_probe::Row canOnly(direct_piano_action::Native&guard,const char*label,uintptr_t recipient,uintptr_t vt,uintptr_t fn,const char*category,const char*command){
 quantize_command_probe::Row out;out.recipientRole=label;out.command=command;out.recipient=recipient;out.vt=vt;out.fn=fn;
 if(!guard.fresh()||!quantize_command_probe::role(guard.image,recipient,vt,fn)){out.error="fresh_owned_recipient_role_required";return out;}
 void*storage=guard.allocate();if(!storage){out.error="GAction_allocation_failed";return out;}
 repeat_action_native::State state{guard.image};void*action=repeat_action_native::construct(&state,storage,category,command);
 if(action!=storage||!guard.role(action)){out.error="detached_GAction_role_mismatch_no_unknown_release";return out;}
 alignas(16)unsigned char message[0x40]{};
 using Ctor=void*(*)(void*,const char*);using Put=bool(*)(void*,const char*,void*,bool);using Dtor=void(*)(void*);using Handler=int(*)(void*,void*);
 void*p=((Ctor)(guard.image+0x4555d10))(message,"CanInterpret");
 if(p!=message){out.error="CanInterpret_Message_constructor_failed";out.released=guard.release(action);return out;}
 bool attached=((Put)(guard.image+0x4555e70))(message+0x18,"Action",action,false);
 if(attached&&guard.fresh()&&quantize_command_probe::role(guard.image,recipient,vt,fn)){out.called=true;out.can=((Handler)(guard.image+fn))((void*)recipient,message);}
 else out.error="borrowed_Action_or_fresh_recipient_failed";
 ((Dtor)(guard.image+0x4555db0))(message);out.released=guard.release(action);
 if(out.released&&!out.error)out.error="CanInterpret_retained_detached_Action";
 if(!guard.fresh()&&!out.error)out.error="owned_context_changed_after_CanInterpret";
 return out;
}
}
namespace piano_time {
static void emitNudgeProjection(FILE*f,const Configuration&cfg,const Frame&frame,const Request&req){
 fprintf(f,"{\"available\":%s,\"source_formula\":\"original37893b0_single_unamplified_step_arithmetic_using_observed_Part_target\",\"stored_write_verified\":false,\"target_descriptor_role\":\"fresh_Part_childDescriptor\",\"original_consumer_descriptor_role_equivalence_source_verified\":false,\"step_multiplier\":1,\"arbitrary_count_supported\":false,\"rows\":[",cfg.step.available?"true":"false");unsigned n=0;auto b=(uintptr_t)GetModuleHandleW(nullptr);
 if(cfg.step.available)for(int i=0;i<frame.part.all.read.count;++i){auto&r=frame.part.all.read.rows[i];if(!selected(req,r.eventId))continue;double before=0,after=0;bool known=piano_nudge_step_projection::project(b,cfg.step,frame.childDescriptor,r.start,before,after);if(n++)fputc(',',f);fprintf(f,"{\"event_id\":\"%llx\",\"available\":%s",(unsigned long long)r.eventId,known?"true":"false");if(known)fprintf(f,",\"before_canonical_seconds\":%.17g,\"before_stored_local_native_start\":%.17g,\"target_descriptor_kind\":%u,\"mapped_before_absolute_native\":%.17g,\"mapped_after_absolute_native\":%.17g,\"mapped_native_delta\":%.17g,\"projected_right_stored_local_native_start\":%.17g",r.start,frame.part.childNativeStart[i],frame.childDescriptor.kind,before,after,after-before,frame.part.childNativeStart[i]+(after-before));fputc('}',f);}
 fputs("]}",f);
}
}
static void pianoTimeOperation(FILE*f,unsigned long long,const char*arg,bool probe,bool functions=false){using namespace piano_time;Request req;if(!parse(arg,req,probe,functions)){controlError(f,"explicit_Piano_time_context_selected_IDs_and_configuration_required");return;}
 if(collectNativeOrdinaryEditPending().any()){controlError(f,"finish_pending_receipts_before_Piano_time_operation");return;}
 piano_tool_native::Capture context(req.context);piano_tool::State tool;if(!context.get(tool)||tool.graph[5]!=req.part){controlError(f,context.error?context.error:"fresh_expected_Part_identity_mismatch");return;}
 piano_named_native::Context named;if(!initNamed(named,req)){named.emitAcquisitionError(f,"fresh_named_configuration_context_required");return;}auto cfg=captureConfig(named,req);auto cfg2=captureConfig(named,req);
 if(!probe&&req.command&&req.command->action==piano_time_effect::Action::Legato&&!cfg.legato.available){controlError(f,cfg.legato.error);return;}
 if(!probe&&(!configSame(cfg,cfg2)||cfg.token!=req.configuration)){controlError(f,"fresh_native_configuration_token_required_no_submission");return;}
 auto selection=std::make_unique<FormalEditorSelectionSession>();if(!selection->initialize(req.context.selection,true)||!selection->allKnown||!selection->fullPayload||!selection->captureAfter()){controlError(f,selection->error?selection->error:"complete_known_editor_selection_required");return;}
 unsigned matches=0;for(unsigned i=0;i<selection->rowCount;++i){auto&x=selection->afterAll[i];bool wanted=x.partId==req.part&&selected(req,x.eventId);if(x.selected!=wanted){controlError(f,"exact_explicit_selected_Notes_required_no_selected_other_events_or_Parts");return;}if(wanted){if(x.family!=2){controlError(f,"explicit_target_is_not_Note");return;}++matches;}}if(matches!=req.context.selection.count){controlError(f,"explicit_selected_Note_identity_membership_mismatch");return;}
 auto project=context.projectPin;const char*error=nullptr;void*history=checkedProjectHistory(project,&error);auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!history||!partLengthHistoryTransitionBinary(history)||!active(project,history)||!capture(project,req.part,h,before)){controlError(f,error?error:"complete_known_project_MIDI_Part_frames_required");return;}
 for(auto&peer:before.peers)if(peer.container==before.container){controlError(f,"shared_content_aliases_not_authorized_Piano_time_refused");return;}
 if(req.functions&&!functionInput(before,req)){controlError(f,"native_function_selection_lacks_reversible_order_or_authorized_duplicate_groups");return;}
 if(req.overlap&&!overlapInput(before,req)){controlError(f,"simultaneous_selected_onsets_require_native_chord_semantics_not_yet_supported_no_submission");return;}
 if(!inBounds(before)){controlError(f,"outside_events_or_unsupported_family_refused_no_submission");return;}
 auto previous=bridge_edit::top<Entry>(history);
 auto stable=[&](){return named.fresh()&&(!cfg.available||configSame(cfg,captureConfig(named,req)))&&active(project,history)&&bridge_edit::top<Entry>(history)==previous&&capture(project,req.part,h,scratch)&&same(before,scratch)&&selection->captureAfter()&&formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount);};
 if(!stable()){controlError(f,"Piano_time_preflight_changed");return;}
 if(probe){
  Native guard(context);guard.guard=stable;if(!guard.acquire()||!quantize_command_probe::profile(guard.image)){controlError(f,"fresh_Piano_time_recipient_profile_required");return;}
  unsigned char iid[16];memcpy(iid,(void*)(guard.image+0x7794438),16);quantize_command_probe::Lease unit,window;auto source=context.original;
  if(((BridgeUnknown*)(source.unit+0x10))->query(iid,(void**)&unit.p)!=OK||!unit.p||(uintptr_t)unit.p!=source.unit||((BridgeUnknown*)source.window)->query(iid,(void**)&window.p)!=OK||!window.p||(uintptr_t)window.p!=source.window){controlError(f,"formal_owned_MKey_UWindow_primary_leases_required");return;}
  /* build 52: was rows[27] for 13 commands x 3 recipients (overrun if the filter ever matched > 9); now sized from the table */quantize_command_probe::Row rows[3*(sizeof(piano_time_effect::commands)/sizeof(piano_time_effect::commands[0]))]{};unsigned count=0;bool stopped=false;
  for(auto&c:piano_time_effect::commands){if(stopped)break;if(req.functions!=piano_time_effect::function(c.action)||(!req.functions&&req.overlap!=piano_time_effect::overlap(c.action)))continue;rows[count++]=canOnly(guard,"retained_MTime_primary_Message",(uintptr_t)guard.ownerPin,quantize_command_probe::mtimeRole.vtable,quantize_command_probe::mtimeRole.message,c.category,c.name);stopped=rows[count-1].error!=nullptr;
   if(!stopped){rows[count++]=canOnly(guard,"retained_current_MKey_primary_Message",(uintptr_t)unit.p,quantize_command_probe::mkeyRole.vtable,quantize_command_probe::mkeyRole.message,c.category,c.name);stopped=rows[count-1].error!=nullptr;}
   if(!stopped){rows[count++]=canOnly(guard,"retained_exact_UWindow_Message",(uintptr_t)window.p,quantize_command_probe::windowRole.vtable,quantize_command_probe::windowRole.message,c.category,c.name);stopped=rows[count-1].error!=nullptr;}}
  bool unchanged=stable()&&guard.fresh();fprintf(f,"\"ok\":%s,\"read_only\":true,\"submitted\":false,\"Interpret_called\":false,\"same_music_selection_history_context\":%s,\"configuration\":",!stopped&&unchanged?"true":"false",unchanged?"true":"false");emitConfig(f,cfg,req);fputs(",\"recipients\":[",f);
  for(unsigned i=0;i<count;++i){auto&r=rows[i];if(i)fputc(',',f);fputs("{\"role\":",f);jsonString(f,r.recipientRole);fputs(",\"command\":",f);jsonString(f,r.command);fprintf(f,",\"CanInterpret_called\":%s,\"CanInterpret_raw\":%d,\"Action_release_raw\":%u,\"error\":",r.called?"true":"false",r.can,r.released);jsonString(f,r.error);fputc('}',f);}fputs("],\"Nudge_independent_whole_note_right_projection\":",f);emitNudgeProjection(f,cfg,before,req);fputs(",\"writer_receiver_policy\":\"MTime_primary_only_positive_CanInterpret_required_again_at_submit\",\"unsupported_roles_are_readout_only\":true}",f);return;
 }
 quantize_executor_snapshot::Pin gridPin;if(!req.overlap&&!req.functions&&!gridPin.acquire((uintptr_t)h,cfg.grid)){controlError(f,"configuration_model_pin_required_no_submission");return;}
 auto&r=receipt;r.clear();r.profile=req.command;r.project=nlPinProject(project);r.history=nlPinHistory(history,h);r.part=req.part;r.partPin=nlPinPart((void*)req.part,h);r.previous=previous?partLengthRetainHistoryEntry(previous):nullptr;
 if(!r.project||!r.history||!r.partPin||(previous&&!r.previous)||!stable()){r.clear();controlError(f,"Piano_time_preflight_or_identity_history_pins_failed");return;}
 Native native(context);native.category=req.command->category;native.guard=stable;auto action=runAction(native,req.command->name);bool attempted=action.interpretCalled;
 bool read=capture(project,req.part,h,after);bool projectSame=active(project,history);void*entry=projectSame?bridge_edit::top<Entry>(history):nullptr;selection->identityGuardOnly=true;bool selectionSame=req.functions&&req.command->action==piano_time_effect::Action::DeleteDoubles?functionSelectionAfter(*selection,req,after,read):selection->captureAfter()&&formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount);auto finalConfig=captureConfig(named,req);bool configUnchanged=configSame(cfg,finalConfig);bool okay=read&&effect(before,after,req)&&selectionSame&&configUnchanged;bool changed=read&&!same(before,after);
 bool owned=attempted&&projectSame&&entry&&entry!=previous&&partLengthHistoryEntryState(entry,1);r.entry=owned?partLengthRetainHistoryEntry(entry):nullptr;owned=owned&&r.entry&&active(project,history)&&bridge_edit::top<Entry>(history)==entry;
 r.pending=attempted&&(changed||!read||entry!=previous||!projectSame||!selectionSame||!configUnchanged||action.error);r.owned=owned;r.applied=owned;r.afterKnown=read;r.verified=okay&&attempted;r.before=before;if(read)r.after=after;
 if(req.functions)emitFunctionEffect(f,before,after,req,read);
 fprintf(f,"\"ok\":%s,\"submitted\":%s,\"Interpret_called\":%s,\"CanInterpret_raw\":%d,\"Interpret_raw\":%d,\"changed\":%s,\"effect_verified\":%s,\"selection_preserved\":%s,\"native_configuration_unchanged\":%s,\"independent_known_MIDI_project_frames_complete\":%s,\"undo_available\":%s,\"receipt_preserved\":%s,\"unowned_result\":%s,\"native_category\":\"%s\",\"native_command\":\"%s\",\"original_manual_ID\":\"%s\",\"controller_policy\":\"preserve_all_exact_positions_payload_shape\",\"same_origin_tail_guard\":\"independent_pinned_formal_GetEnd_not_reconstructed_scalar_sum\",\"settings_policy\":\"native_current_editor_configuration_no_settings_setter\",\"history_receipt_kind\":\"exact_observed_synchronous_action_entry_not_tool_authored_label\",\"configuration_before\":",!action.error&&native.originalPostNotifyCalled&&okay&&(!changed||owned)?"true":"false",attempted?"true":"false",attempted?"true":"false",action.canRaw,action.interpretRaw,changed?"true":"false",okay&&attempted?"true":"false",selectionSame?"true":"false",configUnchanged?"true":"false",read?"true":"false",owned&&read&&top(true)?"true":"false",r.pending?"true":"false",r.pending&&!owned?"true":"false",req.command->category,req.command->name,req.command->manual);emitConfig(f,cfg,req);fputs(",\"native_note_effects\":[",f);unsigned changes=0,emitted=0;for(int i=0;i<before.part.all.read.count;++i){auto id=before.part.all.read.rows[i].eventId;if(!selected(req,id))continue;int j=-1;for(int k=0;read&&k<after.part.all.read.count;++k)if(after.part.all.read.rows[k].eventId==id)j=k;if(emitted++)fputc(',',f);fprintf(f,"{\"event_id\":\"%llx\",\"before_stored_local_native_start\":%.17g,\"before_stored_native_length\":%.17g,\"after_known\":%s",(unsigned long long)id,before.part.childNativeStart[i],before.part.childNativeLength[i],j>=0?"true":"false");if(req.functions){fprintf(f,",\"after_frame_known\":%s,\"event_removed\":%s",read?"true":"false",read&&j<0?"true":"false");if(read&&j<0)++changes;}if(j>=0){fprintf(f,",\"after_stored_local_native_start\":%.17g,\"after_stored_native_length\":%.17g",after.part.childNativeStart[j],after.part.childNativeLength[j]);if(after.part.childNativeStart[j]!=before.part.childNativeStart[i]||after.part.childNativeLength[j]!=before.part.childNativeLength[i])++changes;}fputc('}',f);}fprintf(f,"],\"changed_target_count\":%u,\"native_coordinate_unit\":\"fresh_descriptor_native_domain_not_assumed_ticks_or_PPQ\"",changes);fputs(",\"event_effects\":",f);quantize_content::emitRows(f,before,after,read);fputs(",\"automatic_retry\":false,\"save_called\":false,\"error\":",f);jsonString(f,action.error?action.error:native.error?native.error:!okay?"Piano_time_effect_configuration_or_selection_verification_failed":nullptr);fputc('}',f);if(!r.pending)r.clear();
}
static void controlPianoTime(FILE*f,const char*mode){using namespace piano_time;auto&r=receipt;bool inspect=!strcmp(mode,"inspect"),undo=!strcmp(mode,"undo"),redo=!strcmp(mode,"redo"),retain=!strcmp(mode,"retain");
 auto image=(const unsigned char*)GetModuleHandleW(nullptr);bool ownership=r.pending&&r.owned&&r.afterKnown&&top(r.applied);bool read=false;Comparison current;
 if(ownership){read=capture(r.project,r.part,image,scratch);if(read)current=compare(r.applied?r.after:r.before,scratch);}
 if(inspect){emitRecoveryState(f,r,ownership,read,read&&current.equal);fprintf(f,"\"ok\":true,\"receipt_preserved\":%s,\"unowned_result\":%s,\"applied\":%s,\"redo\":%s,\"undo_available\":%s,\"redo_available\":%s,\"history_owner_matches\":%s,\"full_frame_capture_attempted\":%s,",r.pending?"true":"false",r.pending&&!r.owned?"true":"false",r.applied?"true":"false",r.redo?"true":"false",ownership&&r.applied&&read&&current.equal?"true":"false",ownership&&r.redo&&read&&current.equal?"true":"false",ownership?"true":"false",ownership?"true":"false");emitComparison(f,current,read);fputs(",\"automatic_retry\":false}",f);return;}
 if(!ownership||(undo&&!r.applied)||(redo&&!r.redo)){controlError(f,"Piano_time_exact_observed_entry_and_known_frame_required_no_blind_history");return;}
 if(!read||!current.equal){fputs("\"ok\":false,\"error\":\"Piano_time_complete_known_frame_changed_since_action\",\"history_command_called\":false,",f);emitComparison(f,current,read);fputc('}',f);return;}
 if(retain){if(!r.verified){controlError(f,"unverified_Piano_time_effect_cannot_be_retained");return;}r.clear();fputs("\"ok\":true,\"receipt_released\":true,\"saved\":false,\"history_command_called\":false}",f);return;}
 if(!undo&&!redo){controlError(f,"invalid_Piano_time_control");return;}bool invoked=slot<Flag>(r.history,undo?5:6)(r.history);read=capture(r.project,r.part,image,scratch);Comparison recovered;if(read)recovered=compare(undo?r.before:r.after,scratch);
 bool transition=active(r.project,r.history)&&partLengthHistoryTransitionBinary(r.history)&&slot<Entry>(r.history,undo?8:7)(r.history)==r.entry&&partLengthHistoryEntryState(r.entry,undo?2:1)&&(!undo||bridge_edit::top<Entry>(r.history)==r.previous);
 bool restored=invoked&&transition&&read&&recovered.equal;recordHistoryOutcome(r,undo,invoked,transition,restored);
 // History position is observed independently of complete restoration. Preserve
 // the original effect proof; no flags masked, no selector/history replay.
 emitRecoveryState(f,r,transition,read,read&&recovered.equal);
 fprintf(f,"\"ok\":%s,\"history_command_called\":true,\"full_known_MIDI_frame_restored\":%s,\"receipt_preserved\":true,\"undo_available\":%s,\"redo_available\":%s,",restored?"true":"false",restored?"true":"false",restored&&r.applied&&top(true)?"true":"false",restored&&r.redo&&top(false)?"true":"false");emitComparison(f,recovered,read);fputs(",\"automatic_retry\":false}",f);
}

static void controlPianoFunction(FILE*f,const char*mode){auto&r=piano_time::receipt;bool function=r.profile&&piano_time_effect::function(r.profile->action);if(!function){if(!strcmp(mode,"inspect")){fprintf(f,"\"ok\":true,\"function_receipt\":false,\"undo_available\":false,\"redo_available\":false,\"other_Piano_native_receipt_pending\":%s}",r.pending?"true":"false");}else controlError(f,"no_owned_Piano_note_function_receipt");return;}fputs("\"function_receipt\":true,\"semantic_function\":",f);jsonString(f,r.profile->wire);fputc(',',f);controlPianoTime(f,mode);}
