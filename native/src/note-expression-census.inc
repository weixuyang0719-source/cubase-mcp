#include "bridge-collection-ceiling.hpp"
#include "bridge-edit-ambient.hpp"
// Bounded read-only census of the actual MMidiNote-owned native event subtree.
// Completeness is storage-scoped, never inferred from plug-in supported-type counts.
#include "native-event-iterator-generic.hpp"
#include <vector>
#include <memory>
#include <string>
#include "note-expression-attribute-pins.hpp"
#include "note-expression-attributes.hpp"
namespace note_expression_census {
struct Point{uintptr_t id=0,vt=0,attributes=0,contents=0,curve=0;int parent=-1,kind=0;uint32_t flags=0,nativeParameter=0;uint16_t word=0;double native=0,scalar=0,value=0;CcCurveShape shape;note_native_attributes::Snapshot attributeFrame;bool headerRead=false,payloadRead=false,timeRead=false,complete=false;const char*error=nullptr;};
struct Note{uintptr_t id=0,contents=0,attributes=0;uint32_t flags=0;double native=0,length=0;int first=0,count=0;bool layoutRead=false,contentsComplete=false,complete=false;note_native_attributes::Snapshot attributeFrame;const char*error=nullptr;};
struct NestedFrame{std::vector<Note>notes;std::vector<Point>points;bool complete=false;const char*error=nullptr;};
struct Frame:NestedFrame{std::unique_ptr<MidiUnifiedSnapshot>part{new MidiUnifiedSnapshot{}};};
struct HeldRef{BridgeUnknown*p;~HeldRef(){if(p)p->release();}};
static bool read(void*,uintptr_t p,void*out,size_t n){return p&&nativeWindowContextRead(p,out,n);}
template<class T>static bool field(uintptr_t p,size_t offset,T&value){return p<=UINTPTR_MAX-offset&&read(nullptr,p+offset,&value,sizeof(value));}
static bool payload(Point&x,const unsigned char*h){uintptr_t main=x.id>=0x20?x.id-0x20:0,mv=0,typed=0;
  bool identity=field(x.id,0,x.vt)&&field(main,0,mv)&&field(main,0x28,x.attributes)&&field(main,0x30,x.flags);
  x.headerRead=identity;
  if(identity&&x.vt==(uintptr_t)h+0x5f3d448&&mv==(uintptr_t)h+0x5f3d078&&field(main,0x40,typed)&&typed==(uintptr_t)h+0x5f3d550){
   x.kind=1;identity=field(main,0x58,x.native)&&field(main,0x62,x.word)&&field(main,0x68,x.value)&&field(main,0x90,x.contents);auto store=ccReadOpaqueStore(nullptr,read,main,(uintptr_t)h);x.curve=store.payload;if(store.available&&store.payload)x.shape=ccReadCurveShape(nullptr,read,store.payload,(uintptr_t)h);identity=identity&&store.available&&(!store.payload||x.shape.available);
  }else if(identity&&x.vt==(uintptr_t)h+0x6002bd8&&mv==(uintptr_t)h+0x6002838){
   x.kind=2;float value=0;uintptr_t curveVt=0,valueVt=0;identity=field(main,0x40,curveVt)&&curveVt==(uintptr_t)h+0x6002ce0&&field(main,0x50,valueVt)&&valueVt==(uintptr_t)h+0x6002d38&&field(main,0x58,x.native)&&field(main,0x60,value)&&field(main,0x48,x.curve);x.value=value;if(x.curve)x.shape=ccReadCurveShape(nullptr,read,x.curve,(uintptr_t)h);identity=identity&&(!x.curve||x.shape.available);
  }else if(identity&&x.vt==(uintptr_t)h+0x5f3ebe0&&mv==(uintptr_t)h+0x5f3e810){
   // MNoteChangeEvent is not a CC opaque curve: +a0 is a word, +a4 a native parameter.
   x.kind=3;identity=field(main,0x40,typed)&&typed==(uintptr_t)h+0x5f3ece8&&field(main,0x58,x.native)&&field(main,0x68,x.value)&&field(main,0xa0,x.word)&&field(main,0xa4,x.nativeParameter)&&field(main,0x90,x.contents);
  }else if(identity&&x.vt==(uintptr_t)h+0x5f32fb0&&mv==(uintptr_t)h+0x5f32bf8){
   // MidiStreamArticulation is a structural container, never a normalized-value point.
   // Original primary position getter1b72ca0 returns0; +58 is not its stored position.
   x.kind=4;identity=field(main,0x40,typed)&&typed==(uintptr_t)h+0x5f330b8&&field(main,0x68,x.contents);
  }else{identity=false;x.error="unsupported_expression_event_class_not_empty";}
return identity;}
// Stream generic interface is formally returned by Next3167e20, but its own QI
// intentionally exposes only the typed interface. Retain that exact borrowed interface,
// proving original iterator owner, all class subobjects and adjusting owner thunks.
static bool childGeneric(BridgeUnknown*child,BridgeUnknown*iterator,uintptr_t contents,const unsigned char*h,BridgeUnknown**out){
 return nativeIteratorChildGeneric(child,iterator,contents,h,out);
}
static bool children(NestedFrame&f,BridgeUnknown*event,BridgeUnknown*ownContext,uintptr_t contents,int parent,int depth,const unsigned char*h){
 if(!contents)return true;if(depth>4||f.points.size()>=bridge_ceiling::kProjectNodes){f.error=depth>4?"expression_depth_beyond_Cubase_note_expression_structure":"expression_points_exceed_memory_safety_ceiling_" BRIDGE_CEILING_NODES_TEXT;return false;}
 auto image=midiCensusImage();using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);using Context=BridgeUnknown*(*)(void*,void*);using Get=double(*)(void*,void*);
 if(!ownContext||!midiCensusCallable(image,event,28,nullptr)||!midiCensusCallable(image,ownContext,3,nullptr)){f.error="formal_expression_iterator_or_context_unavailable";return false;}
 BridgeUnknown*iterator=slot<Iterator>(event,28)(event);if(!iterator){f.error="nonempty_container_iterator_unavailable_not_empty";return false;}
 HeldRef iteratorLease{iterator};bool ok=midiCensusCallable(image,iterator,3,nullptr)&&midiCensusCallable(image,iterator,4,nullptr),ended=false;
 if(!ok)f.error="expression_iterator_ABI_unreadable";
 while(ok){
  if(slot<End>(iterator,4)(iterator)){ended=true;break;}if(f.points.size()>=bridge_ceiling::kProjectNodes){f.error="expression_points_exceed_memory_safety_ceiling_" BRIDGE_CEILING_NODES_TEXT;ok=false;break;}
  auto child=slot<Next>(iterator,3)(iterator);if(!child){f.error="expression_iterator_null_before_end";ok=false;break;}
  BridgeUnknown*g=nullptr;if(!childGeneric(child,iterator,contents,h,&g)){if(g)g->release();f.error="expression_child_generic_unavailable";ok=false;break;}
  HeldRef childLease{g};Point x;x.id=(uintptr_t)g;x.parent=parent;for(auto&old:f.points)if(old.id==x.id){f.error="expression_duplicate_or_cycle";ok=false;break;}
  if(!ok){break;}bool identity=payload(x,h);
  x.attributeFrame=note_native_attributes::capture(read,nullptr,x.attributes,(uintptr_t)h);x.payloadRead=identity;bool timed=identity&&midiCensusCallable(image,g,20,nullptr);if(timed)x.scalar=slot<Get>(g,20)(g,ownContext);x.timeRead=timed&&std::isfinite(x.scalar);
  x.complete=identity&&timed&&std::isfinite(x.native)&&std::isfinite(x.scalar)&&std::isfinite(x.value)&&x.value>=0&&x.value<=1&&x.attributeFrame.valuesComplete;
  if(!x.complete&&!x.error)x.error=!x.attributeFrame.valuesComplete?"expression_event_attributes_unassessed":"expression_payload_curve_or_time_unavailable";
  int index=(int)f.points.size();f.points.push_back(x);
  if(x.contents){auto nested=slot<Context>(ownContext,3)(ownContext,child);HeldRef nestedLease{nested};bool nestedOk=children(f,g,nested,x.contents,index,depth+1,h);if(!nestedOk)f.points[index].complete=false;}
  if(!f.points[index].complete)ok=false;
 }
 return ok&&ended;
}
template<class Rows> static NestedFrame captureNestedForRows(const MidiCensusFind&find,const unsigned char*h,const Rows&rows){NestedFrame f; auto image=midiCensusImage();using Context=BridgeUnknown*(*)(void*,void*);bool all=true;
 for(int i=0;i<rows.count;++i){auto&r=rows.rows[i];if(!r.vtableMatchesNoteClass)continue;Note n;n.id=r.eventId;n.first=(int)f.points.size();uintptr_t main=n.id>=0x20?n.id-0x20:0,vt=0,gvt=0;
  bool valid=field(main,0,vt)&&vt==(uintptr_t)h+0x5f3b8f8&&field(n.id,0,gvt)&&gvt==(uintptr_t)h+0x5f3bcc8&&field(main,0x90,n.contents)&&field(main,0x28,n.attributes)&&field(main,0x30,n.flags)&&field(main,0x58,n.native)&&field(main,0xb8,n.length);
  n.layoutRead=valid;n.attributeFrame=note_native_attributes::capture(read,nullptr,n.attributes,(uintptr_t)h);if(!valid)n.error="concrete_stored_Note_layout_unavailable";
  else if(!n.contents)n.complete=true;
  else if(!midiCensusCallable(image,find.partContext,3,nullptr))n.error="Note_child_context_factory_unavailable";
  else{auto context=slot<Context>(find.partContext,3)(find.partContext,(void*)n.id);HeldRef contextLease{context};n.complete=children(f,(BridgeUnknown*)n.id,context,n.contents,-1,0,h);if(!n.complete)n.error=f.error?f.error:"expression_subtree_incomplete";}
  n.contentsComplete=n.complete;n.complete=n.complete&&n.attributeFrame.valuesComplete;if(n.contentsComplete&&!n.attributeFrame.valuesComplete)n.error=n.attributeFrame.error?n.attributeFrame.error:"Note_attribute_values_unassessed";
  n.count=(int)f.points.size()-n.first;all=all&&n.complete;f.notes.push_back(n);
 }
 f.complete=all;f.error=all?nullptr:f.error?f.error:"one_or_more_Note_expression_subtrees_incomplete";return f;
}
static Frame capture(BridgeUnknown*p,const MidiCensusFind&find,const unsigned char*h){Frame f;const char*error=nullptr;
 if(!midiUnifiedPartSnapshot(p,(uintptr_t)find.event,h,*f.part,&error)){f.error=error?error:"complete_known_Part_census_required";return f;}
 static_cast<NestedFrame&>(f)=captureNestedForRows(find,h,f.part->read);return f;
}

static bool bits(double a,double b){return  compat_pins::compare(&a,&b,sizeof(a))==0;}
// Native Note serialization can lazily allocate a validated, empty attribute
// list. EPI compares its musical value, not empty allocation identity/capacity.
// Other callers retain the original strict policy unless they opt in explicitly.
static bool confirmedEmptyAttributes(const note_native_attributes::Snapshot&a){return a.enumerated&&a.valuesComplete&&a.count==0&&a.items.empty();}
// Nested-only equality deliberately excludes ordinary inline Note velocity.
static bool sameNested(const NestedFrame&a,const NestedFrame&b,bool semanticEmptyNoteAttributes=false){if(a.complete!=b.complete||a.notes.size()!=b.notes.size()||a.points.size()!=b.points.size())return false;
 for(size_t i=0;i<a.notes.size();++i){auto&x=a.notes[i];auto&y=b.notes[i];bool empty=semanticEmptyNoteAttributes&&confirmedEmptyAttributes(x.attributeFrame)&&confirmedEmptyAttributes(y.attributeFrame);if(x.id!=y.id||x.contents!=y.contents||(!empty&&x.attributes!=y.attributes)||x.flags!=y.flags||!bits(x.native,y.native)||!bits(x.length,y.length)||x.count!=y.count||x.layoutRead!=y.layoutRead||x.contentsComplete!=y.contentsComplete||(!empty&&!note_native_attributes::same(x.attributeFrame,y.attributeFrame))||x.complete!=y.complete)return false;}
 for(size_t i=0;i<a.points.size();++i){auto&x=a.points[i];auto&y=b.points[i];if(x.id!=y.id||x.vt!=y.vt||x.attributes!=y.attributes||x.contents!=y.contents||x.flags!=y.flags||x.parent!=y.parent||x.kind!=y.kind||x.word!=y.word||x.nativeParameter!=y.nativeParameter||!bits(x.native,y.native)||!bits(x.scalar,y.scalar)||!bits(x.value,y.value)||!note_native_attributes::same(x.attributeFrame,y.attributeFrame)||x.curve!=y.curve||x.headerRead!=y.headerRead||x.payloadRead!=y.payloadRead||x.timeRead!=y.timeRead||x.shape.interpolatorVtable!=y.shape.interpolatorVtable||x.shape.available!=y.shape.available||x.complete!=y.complete||x.shape.ownerSize!=y.shape.ownerSize|| compat_pins::compare(x.shape.ownerBytes,y.shape.ownerBytes,sizeof(x.shape.ownerBytes)))return false;}return true;}
static bool same(const Frame&a,const Frame&b){return midiUnifiedEqual(*a.part,*b.part)&&sameNested(a,b);}
}
static void inspectNativeNoteExpressionCensus(FILE*f,const char*arg){using namespace note_expression_census;unsigned pid=0;unsigned long long root=0,part=0;char path[128]{};int used=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx%n",&pid,&root,path,&part,&used)!=4||!used||arg[used]||pid!=GetCurrentProcessId()||!root||!part){controlError(f,"explicit_current_PID_root_Part_path_identity_required");return;}char canonical[256];snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:part_path=%s:part_id=%llx",pid,root,path,part);if(strcmp(canonical,arg)){controlError(f,"canonical_expression_scope_required");return;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h)){controlError(f,"expression_native_binary_profile_unverified");return;}auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();controlError(f,"expected_active_root_mismatch");return;}MidiNoteReadArgument options;char request[192];snprintf(request,sizeof(request),"part_path=%s:part_id=%llx",path,part);MidiCensusFind find;auto cleanup=[&](){releaseMidiCensusFind(find);p->release();};if(!midiNoteReadArgument(request,&options)||!midiNoteTimeResolve(p,options,find)||(uintptr_t)find.event!=part){cleanup();controlError(f,"fresh_expression_Part_membership_mismatch");return;}
 const char*error=nullptr;auto history=checkedProjectHistory(p,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){cleanup();controlError(f,error?error:"history_unavailable_or_group_active");return;}auto top=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);auto a=capture(p,find,h),b=capture(p,find,h);auto fresh=currentProjectOwned();bool rootSame=fresh&&fresh==p;if(fresh)fresh->release();bool hist=rootSame&&checkedProjectHistory(p,&error)==history&&bridge_edit::top<Entry>(history)==top&&bridge_edit::redo<Entry>(history)==redo&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));bool stable=hist&&same(a,b),ok=stable&&a.complete;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"velocity_nested_boundary_guard_available\":true,\"active_root_unchanged\":%s,\"history_unchanged\":%s,\"two_full_snapshots_stable\":%s,\"part_id\":\"%llx\",\"note_count\":%zu,\"observed_expression_point_count\":%zu,\"complete_expression_point_count\":",ok?"true":"false",rootSame?"true":"false",hist?"true":"false",stable?"true":"false",part,a.notes.size(),a.points.size());if(ok)fprintf(f,"%zu",a.points.size());else fputs("null",f);fputs(",\"notes\":[",f);
 for(size_t i=0;i<a.notes.size();++i){auto&n=a.notes[i];if(i)fputc(',',f);fprintf(f,"{\"note_id\":\"%llx\",\"native_contents_token\":\"%llx\",\"native_attributes_token\":\"%llx\",\"complete\":%s,\"confirmed_empty\":%s,\"first_point_index\":%d,\"observed_point_count\":%d,\"error\":",(unsigned long long)n.id,(unsigned long long)n.contents,(unsigned long long)n.attributes,n.complete?"true":"false",n.complete&&!n.count&&n.attributeFrame.count==0?"true":"false",n.first,n.count);if(n.error)jsonString(f,n.error);else fputs("null",f);fprintf(f,",\"contents_census_complete\":%s,\"confirmed_contents_empty\":%s,\"all_NE_empty\":",n.contentsComplete?"true":"false",n.layoutRead&&!n.contents?"true":"false");fputs("null",f);fputs(",\"native_attributes\":",f);note_native_attributes::emit(f,n.attributeFrame,(uintptr_t)h);fputs("}",f);}fputs("],\"points\":[",f);
 for(size_t i=0;i<a.points.size();++i){auto&x=a.points[i];if(i)fputc(',',f);fprintf(f,"{\"index\":%zu,\"parent_point_index\":%d,\"event_id\":\"%llx\",\"class\":\"%s\",\"complete\":%s,\"stored_native_position\":",i,x.parent,(unsigned long long)x.id,x.kind==1?"MMidiController":x.kind==2?"MParamEvent":x.kind==3?"MNoteChangeEvent":x.kind==4?"MidiStreamArticulation":"unsupported",x.complete?"true":"false");
 if(x.kind!=4&&x.payloadRead&&std::isfinite(x.native))fprintf(f,"%.17g",x.native);else fputs("null",f);fputs(",\"formal_time_scalar\":",f);if(x.timeRead)fprintf(f,"%.17g",x.scalar);else fputs("null",f);fputs(",\"normalized_value\":",f);if(x.kind!=4&&x.payloadRead&&std::isfinite(x.value))fprintf(f,"%.17g",x.value);else fputs("null",f);
 fputs(",\"native_flags_u32\":",f);if(x.headerRead)fprintf(f,"%u",x.flags);else fputs("null",f);fputs(",\"native_controller_word\":",f);if(x.kind==1&&x.payloadRead)fprintf(f,"%u",(unsigned)x.word);else fputs("null",f);
 fprintf(f,",\"node_kind\":\"%s\",\"native_note_expression_parameter_u32\":",x.kind==4?"container":"value_event");if(x.kind==3&&x.payloadRead)fprintf(f,"%u",x.nativeParameter);else fputs("null",f);fputs(",\"native_note_change_word_u16\":",f);if(x.kind==3&&x.payloadRead)fprintf(f,"%u",(unsigned)x.word);else fputs("null",f);
 fputs(",\"value_source\":",f);jsonString(f,x.kind==1?"MMidiController.main+0x68 float64":x.kind==2?"MParamEvent.main+0x60 float32":x.kind==3?"MNoteChangeEvent.main+0x68 float64":x.kind==4?"structural_container_has_no_normalized_value":"unassessed");
 fputs(",\"curve_owner_class\":",f);jsonString(f,x.curve?x.shape.ownerClass:"absent");fprintf(f,",\"curve_xyw_known\":%s,\"curve_xyw\":",x.shape.parameterNamesVerified?"true":"false");if(x.shape.parameterNamesVerified)fprintf(f,"[%.9g,%.9g,%.9g]",x.shape.x,x.shape.y,x.shape.w);else fputs("null",f);fputs(",\"error\":",f);if(x.error)jsonString(f,x.error);else fputs("null",f);fputs(",\"native_attributes\":",f);note_native_attributes::emit(f,x.attributeFrame,(uintptr_t)h);fputc('}',f);}
 fputs("],\"time_unit\":\"formal_child_context_scalar_and_stored_native; seconds_BBT_identity_unassessed\",\"parameter_mapping\":\"native_controller_word_is_not_assigned_a_VST3_type_ID\",\"one_shot_semantics\":null,\"semantic_mapping_complete\":false,\"known_native_storage_complete\":",f);fputs(ok?"true":"false",f);fputs(",\"error\":",f);if(ok)fputs("null",f);else jsonString(f,!hist?"root_or_history_changed":!stable?"expression_frame_changed":a.error?a.error:"expression_census_incomplete");fputs(",\"scope\":\"bounded_supported_native_Note_owned_event_storage_not_plugin_type_catalog_or_full_editor_semantics\",\"setter_called\":false,\"submit_called\":false}",f);cleanup();
}
