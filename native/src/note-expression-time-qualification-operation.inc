#pragma once
#include "bridge-edit-ambient.hpp"
#include "bridge-collection-ceiling.hpp"
#include <string>
#include <unordered_set>
#include "note-expression-time-qualification-core.hpp"
#include "native-time-roundtrip-candidate.hpp"
// Include after existing note-expression-values-operation.inc; reuse its formal nested resolver.
namespace note_expression_time_native {
struct Item{note_expression_values::Item leaf;double requested=0;};
struct Request{unsigned pid=0;uintptr_t root=0,part=0;MidiNoteReadArgument selector;std::vector<Item>items;};
static bool parse(const char*arg,Request&r){
 // Build 46 (caps): was a 9000-byte body and 64 rows. The point list is walked by pointer (std::string rows), any
 // count up to kRequestItems; the duplicate-id check is hashed.
 unsigned long long root=0,part=0;char path[128]{};int used=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:part_path=%127[^:]:part_id=%llx:points=%n",&r.pid,&root,path,&part,&used)!=4||!used||!arg[used]||strchr(arg+used,':')||!root||!part||r.pid!=GetCurrentProcessId())return false;
 r.root=(uintptr_t)root;r.part=(uintptr_t)part;char selector[200]{};snprintf(selector,sizeof(selector),"part_path=%s:part_id=%llx",path,part);if(!midiNoteReadArgument(selector,&r.selector))return false;
 char prefix[300]{};snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:part_path=%s:part_id=%llx:points=",r.pid,root,path,part);std::string canonical=prefix;
 const std::string body(arg+used);size_t at=0;std::unordered_set<uintptr_t>seen;
 while(at<body.size()){if(r.items.size()>=bridge_ceiling::kRequestItems)return false;size_t next=body.find(';',at);const bool last=next==std::string::npos;const std::string p=body.substr(at,last?std::string::npos:next-at);
  if(p.empty()||p.size()>120)return false;unsigned long long note=0,id=0,bits=0;unsigned parameter=0;int n=0;
  if(sscanf(p.c_str(),"%llx,%llx,%u,%16llx%n",&note,&id,&parameter,&bits,&n)!=4||!n||p[n]||!note||!id)return false;
  Item x;x.leaf.note=(uintptr_t)note;x.leaf.id=(uintptr_t)id;x.leaf.parameter=parameter;memcpy(&x.requested,&bits,8);if(!std::isfinite(x.requested))return false;
  if(!seen.insert(x.leaf.id).second)return false;
  char row[140]{};snprintf(row,sizeof(row),"%llx,%llx,%u,%016llx",note,id,parameter,bits);if(!r.items.empty())canonical+=';';canonical+=row;r.items.push_back(x);
  if(last)break;if(next+1>=body.size())return false;at=next+1;
 }return !r.items.empty()&&canonical==arg;
}
static bool sameContext(const CorrectedTimeSnapshot&a,const CorrectedTimeSnapshot&b){
 return a.legacy.available&&b.legacy.available&&a.origin.observed&&b.origin.observed&&a.legacy.primary==b.legacy.primary&&a.legacy.provider==b.legacy.provider&&
  ! compat_pins::compare(&a.legacy.descriptor58,&b.legacy.descriptor58,sizeof(TimeRawDescriptor))&&! compat_pins::compare(&a.origin.descriptor88,&b.origin.descriptor88,sizeof(TimeRawDescriptor))&&native_time_endpoint::bits(a.origin.coordinate)==native_time_endpoint::bits(b.origin.coordinate);
}
struct MappingOps{
 uintptr_t primary=0,host=0,map=0;size_t image=0;CorrectedTimeSnapshot before;NativeTimeQueryCalls calls;NativeTimeRoundtrip first;const char*why="not_prepared";
 MappingOps(uintptr_t p,const unsigned char*h):primary(p),host((uintptr_t)h),image(timeSnapshotCandidateImageSize(h)),calls(nativeTimeVerifiedCalls((uintptr_t)h)){}
 bool prepare(double request,double&origin,double&target,double&accepted){
  before=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primary,host,image);
  first=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primary,host,image,request,calls);
  if(!first.available){why=first.error;return false;}
  auto after=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primary,host,image);
  if(!sameContext(before,after)){why="nested_context_changed_during_native_query";return false;}
  map=(uintptr_t)before.legacy.descriptor58.payload8;origin=first.contextOriginNative;target=first.native;accepted=first.seconds;why=nullptr;return true;
 }
 double fromSeconds(double s){return calls.fromScalar((void*)map,s);}
 double toSeconds(double n){return calls.toScalar((void*)map,n);}
 bool stable(){auto again=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,primary,host,image,first.request,calls);auto after=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,primary,host,image);return again.available&&sameContext(before,after)&&again.native==first.native&&again.seconds==first.seconds&&again.secondNative==first.secondNative&&again.contextOriginNative==first.contextOriginNative&&again.fastMode==first.fastMode&&! compat_pins::compare(&again.fastBpm,&first.fastBpm,sizeof(float));}
 const char*error(){return why?why:"mapping_unqualified";}
};
struct Row{Item request;note_expression_time::Result result;uintptr_t context=0,owner=0,map=0;CorrectedTimeSnapshot snapshot;};
static BridgeUnknown*noteOwned(const MidiCensusFind&find,uintptr_t id,const unsigned char*h){
 auto image=midiCensusImage();using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);BridgeUnknown*out=nullptr;
 if(!midiCensusCallable(image,find.event,28,nullptr))return nullptr;auto it=slot<Iterator>(find.event,28)(find.event);if(!it)return nullptr;
 if(midiCensusCallable(image,it,3,nullptr)&&midiCensusCallable(image,it,4,nullptr)){int walked=0;while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);if((uintptr_t)child==id){if(child->query(genericEventID,(void**)&out)!=OK||(uintptr_t)out!=id){if(out)out->release();out=nullptr;}break;}}}it->release();return out;
}
static void inspect(FILE*f,const char*arg){
 Request request;if(!parse(arg,request)){controlError(f,"closed_current_NE_time_qualification_request_required");return;}
 auto*h=(const unsigned char*)GetModuleHandleW(nullptr);
 if(!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h)||!noteExpressionValuesBinary(h)||!midiNoteTimeBinary(h)){controlError(f,"shared_NE_census_time_and_value_profile_required");return;}
 auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=request.root){if(p)p->release();controlError(f,"fresh_NE_time_root_required");return;}
 MidiCensusFind find;std::vector<BridgeUnknown*>notes;
 auto cleanup=[&](){for(auto*n:notes)n->release();releaseMidiCensusFind(find);p->release();};
 if(!midiNoteTimeResolve(p,request.selector,find)||(uintptr_t)find.event!=request.part){cleanup();controlError(f,"fresh_NE_time_Part_membership_required");return;}
 const char*error=nullptr;auto*history=checkedProjectHistory(p,&error);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 if(!history||!partLengthHistoryTransitionBinary(history)||bridge_edit::historyBusy(slot<Flag>(history,14)(history))){cleanup();controlError(f,"stable_NE_time_history_required");return;}
 auto top=bridge_edit::top<Entry>(history),redo=bridge_edit::redo<Entry>(history);
 auto a=note_expression_census::capture(p,find,h),b=note_expression_census::capture(p,find,h);
 if(!a.complete||!b.complete||!note_expression_census::same(a,b)){cleanup();controlError(f,"two_complete_NE_time_baseline_frames_required");return;}
 std::vector<Row>rows;bool all=true;
 for(auto&item:request.items){
  const note_expression_census::Point*point=nullptr;bool member=false;
  for(auto&note:a.notes)if(note.id==item.leaf.note&&note.complete&&note.contentsComplete)for(int k=note.first;k<note.first+note.count;++k)if(a.points[k].id==item.leaf.id){point=&a.points[k];member=true;}
  if(!member||!point||!point->complete||point->kind!=3||point->nativeParameter!=item.leaf.parameter||point->contents||point->parent<0||a.points[point->parent].kind!=4){cleanup();controlError(f,"exact_existing_MNoteChangeEvent_Note_parent_and_parameter_required");return;}
  item.leaf.expected=point->value;item.leaf.owner=a.points[point->parent].contents;
  auto*note=noteOwned(find,item.leaf.note,h);if(!note){cleanup();controlError(f,"fresh_NE_Note_formal_generic_required");return;}notes.push_back(note);
  BridgeUnknown*leaf=nullptr,*context=nullptr,*primary=nullptr;auto release=[&](){if(primary)primary->release();if(context)context->release();if(leaf)leaf->release();};
  if(!note_expression_values::resolve(note,find.partContext,item.leaf,a,h,&leaf,&context)||!context||!leaf||!midiEventValueContext(context,h)){release();cleanup();controlError(f,"fresh_NE_nested_owner_context_required");return;}
  unsigned char iid[16];memcpy(iid,h+0x7794438,16);uintptr_t cv=0,owner=0,lv=0,get=0,set=0;
  if(context->query(iid,(void**)&primary)!=OK||!primary||!note_expression_census::field((uintptr_t)primary,0,cv)||cv!=(uintptr_t)h+0x61d4d78||!note_expression_census::field((uintptr_t)primary,0x30,owner)||owner!=item.leaf.owner||!note_expression_census::field((uintptr_t)leaf,0,lv)||lv!=(uintptr_t)h+0x5f3ebe0||!note_expression_census::field(lv,20*8,get)||get!=(uintptr_t)h+0x31a8d80||!note_expression_census::field(lv,21*8,set)||set!=(uintptr_t)h+0x31a8e30){release();cleanup();controlError(f,"qualified_NE_generic_time_and_context_owner_roles_required");return;}
  using Get=double(*)(void*,void*);double formal=((Get)get)(leaf,context);
  if(!note_expression_census::bits(formal,point->scalar)){release();cleanup();controlError(f,"NE_formal_time_changed_since_baseline");return;}
  MappingOps ops((uintptr_t)primary,h);Row row;row.request=item;row.context=(uintptr_t)primary;row.owner=owner;row.result=note_expression_time::qualify(point->native,formal,item.requested,ops);row.map=ops.map;row.snapshot=ops.before;all=all&&row.result.available;rows.push_back(row);release();
 }
 auto c=note_expression_census::capture(p,find,h),d=note_expression_census::capture(p,find,h);auto*root=currentProjectOwned();bool rootSame=root&&root==p;if(root)root->release();
 bool hist=rootSame&&checkedProjectHistory(p,&error)==history&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==top&&bridge_edit::redo<Entry>(history)==redo;
 bool stable=hist&&c.complete&&d.complete&&note_expression_census::same(a,c)&&note_expression_census::same(c,d);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"active_root_unchanged\":%s,\"history_unchanged\":%s,\"complete_before_after_NE_frames_unchanged\":%s,\"all_project_seconds_qualified\":%s,\"point_count\":%zu,\"points\":[",stable?"true":"false",rootSame?"true":"false",hist?"true":"false",stable?"true":"false",stable&&all?"true":"false",rows.size());
 for(size_t i=0;i<rows.size();++i){auto&x=rows[i];auto&r=x.result;if(i)fputc(',',f);bool known=stable&&r.available;
  fprintf(f,"{\"note_id\":\"%llx\",\"point_id\":\"%llx\",\"native_parameter_u32\":%u,\"context_primary\":\"%llx\",\"context_owner\":\"%llx\",\"tempo_mapping\":\"%llx\",\"context_snapshot_observed\":%s,\"context_descriptor_kind\":",(unsigned long long)x.request.leaf.note,(unsigned long long)x.request.leaf.id,x.request.leaf.parameter,(unsigned long long)x.context,(unsigned long long)x.owner,(unsigned long long)x.map,x.snapshot.legacy.available?"true":"false");
  if(x.snapshot.legacy.available)fprintf(f,"%u",x.snapshot.legacy.descriptor58.kind);else fputs("null",f);
  fprintf(f,",\"stored_native_position\":%.17g,\"formal_context_scalar\":%.17g,\"requested_project_seconds\":%.17g,\"project_seconds_qualified\":%s,\"project_seconds\":",r.stored,r.formal,r.requested,known?"true":"false");
  if(known)fprintf(f,"%.17g",r.currentSeconds);else fputs("null",f);fputs(",\"accepted_requested_project_seconds\":",f);if(known)fprintf(f,"%.17g",r.acceptedSeconds);else fputs("null",f);
  fputs(",\"requested_stored_local_native\":",f);if(known)fprintf(f,"%.17g",r.targetLocal);else fputs("null",f);fputs(",\"context_origin_native\":",f);if(known)fprintf(f,"%.17g",r.origin);else fputs("null",f);
  fputs(",\"formal_getter_equals_canonical_seconds\":",f);if(known)fputs(r.formalMatchesCanonical?"true":"false",f);else fputs("null",f);fputs(",\"error\":",f);jsonString(f,stable?r.error:"NE_root_history_or_storage_changed");fputc('}',f);
 }
 fputs("],\"qualification_source\":\"existing_verified_native_tempo_map_same_descriptor_origin_and_exact_stored_endpoint_roundtrip\",\"setter_called\":false,\"aggregate_created\":false,\"submit_called\":false,\"receipt_created\":false,\"selection_used\":false,\"create_delete_or_curve_edit_supported\":false}",f);cleanup();
}
}
