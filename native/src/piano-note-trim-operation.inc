#pragma once
#include "bridge-collection-ceiling.hpp"
#include "piano-note-trim-core.hpp"
// Original typed setters/aggregate/history own all actual edits. No UI messages,
// MIDI signals, native structure writes, event removal or implicit selection.
namespace piano_note_trim {
struct Request {unsigned pid=0;uintptr_t root=0;bool head=false,skip=false,line=false;int p0=0,p1=127;double t0=0,t1=0;MidiNoteBatchRequest cuts;ExistingDeleteRequest ids;};
static bool parse(const char*arg,Request&r){
 unsigned long long root=0;char side[8]{},outside[8]{};int n=0;
 if(!arg||strlen(arg)>=bridge_ceiling::kWireBytes||   /* L5 (build 46a): was 7800 */ strpbrk(arg," \t\r\n")||sscanf(arg,"expected_pid=%u:expected_root=%llx:side=%7[^:]:outside=%7[^:]:%n",&r.pid,&root,side,outside,&n)!=4||!n||!r.pid||!root)return false;
 if(strcmp(side,"head")&&strcmp(side,"tail"))return false;if(strcmp(outside,"skip")&&strcmp(outside,"refuse"))return false;r.root=(uintptr_t)root;r.head=!strcmp(side,"head");r.skip=!strcmp(outside,"skip");
 char prefix[140]{};snprintf(prefix,sizeof(prefix),"expected_pid=%u:expected_root=%llx:side=%s:outside=%s:",r.pid,root,side,outside);if((size_t)n!=strlen(prefix)|| compat_pins::compare(arg,prefix,n))return false;auto body=arg+n;
 if(!strncmp(body,"line=",5)){int used=0;if(sscanf(body,"line=%lf,%d,%lf,%d:%n",&r.t0,&r.p0,&r.t1,&r.p1,&used)!=4||!used||!std::isfinite(r.t0)||!std::isfinite(r.t1)||r.t0<0||r.t1<0||r.t0>1000000||r.t1>1000000||r.p0<0||r.p0>127||r.p1<0||r.p1>127||r.p0==r.p1)return false;r.line=true;return parseExistingDeleteRequest(body+used,r.ids)&&r.ids.count>=1&&r.ids.count<=midiNoteBatchCap&&r.ids.part.hasPartId&&r.ids.part.hasPartPath;}
 if(!parseMidiNoteBatchRequest(body,r.cuts)||!r.cuts.part.hasPartId||!r.cuts.part.hasPartPath)return false;
 for(int i=0;i<r.cuts.count;++i){auto&t=r.cuts.items[i];if(!t.move||t.length||t.pitch||t.velocity||t.mute||t.ccValue)return false;}return true;
}
struct Target {uintptr_t id=0;double requested=0,accepted=0,beforeNativeStart=0,beforeNativeEnd=0,afterNativeStart=0,afterNativeEnd=0;bool changed=false,hit=true,mapped=false;};
static int index(const MidiUnifiedSnapshot&s,uintptr_t id){for(int i=0;i<s.read.count;++i)if(s.read.rows[i].eventId==id)return i;return -1;}
static void reorder(PartStartFrame&f){
 for(int i=0;i<f.all.read.count;++i)for(int j=i+1;j<f.all.read.count;++j)if(f.all.read.rows[j].eventId<f.all.read.rows[i].eventId){std::swap(f.all.read.rows[i],f.all.read.rows[j]);std::swap(f.childNativeStart[i],f.childNativeStart[j]);std::swap(f.childNativeLength[i],f.childNativeLength[j]);}
 std::sort(f.all.extra.upto(f.all.extraCount),f.all.extra.upto(f.all.extraCount)+f.all.extraCount,[](const auto&a,const auto&b){return a.eventId<b.eventId;});
}
static void reorder(MidiUnifiedSnapshot&f){std::sort(f.read.rows.upto(f.read.count),f.read.rows.upto(f.read.count)+f.read.count,[](const auto&a,const auto&b){return a.eventId<b.eventId;});std::sort(f.extra.upto(f.extraCount),f.extra.upto(f.extraCount)+f.extraCount,[](const auto&a,const auto&b){return a.eventId<b.eventId;});}
struct Protection {
 unsigned pid=0;uintptr_t root=0,part=0;bool head=false;part_geometry::Frame before,after;std::vector<Target>targets;midi_note_mute::States mutes;bool afterComplete=false;
 bool changed(uintptr_t id)const{for(auto&t:targets)if(t.id==id)return t.changed;return false;}
 static bool sameMutes(midi_note_mute::States a,midi_note_mute::States b){auto less=[](const auto&x,const auto&y){return x.part!=y.part?x.part<y.part:x.id<y.id;};std::sort(a.begin(),a.end(),less);std::sort(b.begin(),b.end(),less);return midi_note_mute::same(a,b);}
 bool effect(const part_geometry::Frame&now){
  if(!part_geometry::peersSame(before,now))return false;
  std::vector<uintptr_t>a,b;for(int i=0;i<before.part.all.read.count;++i)if(!changed(before.part.all.read.rows[i].eventId))a.push_back(before.part.all.read.rows[i].eventId);for(int i=0;i<now.part.all.read.count;++i)if(!changed(now.part.all.read.rows[i].eventId))b.push_back(now.part.all.read.rows[i].eventId);if(a!=b)return false;
  auto x=std::make_unique<part_geometry::Frame>(before),y=std::make_unique<part_geometry::Frame>(now);
  for(auto&t:targets){if(!t.changed)continue;int bi=index(before.part.all,t.id),ai=index(now.part.all,t.id);if(bi<0||ai<0)return false;auto end=endpoint_native_addition::add(now.part.childNativeStart[ai],now.part.childNativeLength[ai]);if(!end.available||native_time_endpoint::bits(now.part.childNativeStart[ai])!=native_time_endpoint::bits(t.afterNativeStart)||native_time_endpoint::bits(end.end)!=native_time_endpoint::bits(t.afterNativeEnd))return false;
   y->part.childNativeStart[ai]=x->part.childNativeStart[bi];y->part.childNativeLength[ai]=x->part.childNativeLength[bi];y->part.all.read.rows[ai].start=x->part.all.read.rows[bi].start;y->part.all.read.rows[ai].duration=x->part.all.read.rows[bi].duration;
   int bc=index(x->curves,t.id),ac=index(y->curves,t.id);if(bc<0||ac<0)return false;y->curves.read.rows[ac].start=x->curves.read.rows[bc].start;y->curves.read.rows[ac].duration=x->curves.read.rows[bc].duration;
  }
  reorder(x->part);reorder(y->part);reorder(x->curves);reorder(y->curves);return part_geometry::same(*x,*y);
 }
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto f=std::make_unique<part_geometry::Frame>();midi_note_mute::States states;auto*h=(const unsigned char*)GetModuleHandleW(nullptr);bool read=part_geometry::capture(p,part,h,*f)&&midi_note_mute::collect(*f,h,states);p->release();if(!read||!sameMutes(mutes,states))return false;if(phase==0||phase==3)return part_geometry::same(before,*f);if(phase==1){after=*f;afterComplete=true;return effect(*f);}return afterComplete&&part_geometry::same(after,*f);}
};
static void run(FILE*f,unsigned long long requestId,const char*arg){
 Request req;if(!parse(arg,req)){controlError(f,"explicit_PID_root_Part_ID_path_head_tail_boundaries_or_pitch_time_line_required");return;}if(req.pid!=GetCurrentProcessId()){controlError(f,"expected_pid_mismatch_no_project_access");return;}
 auto refuse=[&](const char*e){fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":",f);jsonString(f,e);fputc('}',f);};if(collectNativeOrdinaryEditPending().any()){refuse("finish_pending_tool_receipts_before_new_note_trim");return;}
 auto*p=currentProjectOwned();MidiCensusFind find;BridgeUnknown*primary=nullptr;auto done=[&]{if(primary)primary->release();releaseMidiCensusFind(find);if(p)p->release();};auto fail=[&](const char*e){done();refuse(e);};
 if(!p||(uintptr_t)p!=req.root){fail("expected_active_project_root_required");return;}auto part=req.line?req.ids.part:req.cuts.part;if(!midiNoteTimeResolve(p,part,find)||(uintptr_t)find.event!=part.partId){fail("fresh_exact_Part_ID_and_path_required");return;}auto*h=(const unsigned char*)GetModuleHandleW(nullptr);primary=normalLeftPrimary(find.partContext,h);if(!primary){fail("retained_formal_child_context_required");return;}
 auto protect=std::make_shared<Protection>();protect->pid=req.pid;protect->root=req.root;protect->part=part.partId;protect->head=req.head;
 if(!part_geometry::capture(p,part.partId,h,protect->before)||!midi_note_mute::collect(protect->before,h,protect->mutes)){fail("complete_known_Part_CCshape_Note_mutes_and_peers_required");return;}for(auto&peer:protect->before.peers)if(peer.container==protect->before.container){fail("shared_content_requires_later_peer_contract_not_implicit_edit");return;}
 MidiNoteBatchRequest out;out.part=part;int count=req.line?req.ids.count:req.cuts.count;auto calls=nativeTimeVerifiedCalls((uintptr_t)h);
 for(int i=0;i<count;++i){uintptr_t id=req.line?req.ids.ids[i]:req.cuts.items[i].eventId;for(auto&t:protect->targets)if(t.id==id){fail("duplicate_trim_target");return;}int at=index(protect->before.part.all,id);auto*extra=midiUnifiedExtra(protect->before.part.all,id);if(at<0||!extra||extra->kind!=MidiUnifiedNote){fail("trim_targets_must_be_existing_readable_Notes");return;}auto&row=protect->before.part.all.read.rows[at];auto add=endpoint_native_addition::add(protect->before.part.childNativeStart[at],protect->before.part.childNativeLength[at]);auto start=readVerifiedContextNativeEndpoint((uintptr_t)primary,h,protect->before.part.childNativeStart[at]);auto end=add.available?readVerifiedContextNativeEndpoint((uintptr_t)primary,h,add.end):NativeContextInverseRead{};
  if(!start.available||!end.available||!start.endpoint.canonicalIdempotent||!end.endpoint.canonicalIdempotent||start.endpoint.scalar!=row.start){fail("source_exact_canonical_native_endpoints_required_no_epsilon_or_guessed_PPQ");return;}double cut=req.line?0:req.cuts.items[i].start;bool pitchHit=!req.line||piano_note_trim_math::lineCut(row.pitch,req.p0,req.t0,req.p1,req.t1,cut);Target target;target.id=id;target.requested=cut;target.beforeNativeStart=protect->before.part.childNativeStart[at];target.beforeNativeEnd=add.end;
  if(!pitchHit){target.hit=false;if(!req.skip){fail("note_pitch_outside_explicit_sweep_segment");return;}protect->targets.push_back(target);continue;}
  auto raw=piano_note_trim_math::decide(req.head,start.endpoint.scalar,end.endpoint.scalar,cut,req.skip);if(!raw.valid){fail(raw.error);return;}if(!raw.change){target.accepted=cut;protect->targets.push_back(target);continue;}
  auto q=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,(uintptr_t)primary,(uintptr_t)h,timeSnapshotCandidateImageSize(h),cut,calls);if(!q.available||q.native!=q.secondNative){fail("stable_native_projected_cut_required");return;}target.accepted=q.seconds;target.mapped=true;auto decision=piano_note_trim_math::decide(req.head,start.endpoint.scalar,end.endpoint.scalar,target.accepted,req.skip);if(!decision.valid){fail(decision.error);return;}if(!decision.change){protect->targets.push_back(target);continue;}
  target.afterNativeStart=req.head?q.native-q.contextOriginNative:target.beforeNativeStart;target.afterNativeEnd=req.head?target.beforeNativeEnd:q.native-q.contextOriginNative;if(!(target.afterNativeStart>=target.beforeNativeStart&&target.afterNativeEnd<=target.beforeNativeEnd&&target.afterNativeEnd>target.afterNativeStart)){fail("native_trim_must_shorten_without_extension_or_deletion");return;}auto&t=out.items[out.count++];t.eventId=id;t.move=req.head;t.length=true;t.start=req.head?target.accepted:row.start;t.duration=req.head?end.endpoint.scalar-target.accepted:target.accepted-row.start;target.changed=true;protect->targets.push_back(target);
 }
 if(!protect->boundary(0)){fail("source_changed_before_trim_delegate");return;}
 fprintf(f,"\"semantic_action\":\"trim_note_edges\",\"trim_side\":\"%s\",\"scope_pid\":%u,\"scope_root\":\"%llx\",\"scope_part\":\"%llx\",\"ui_selection_used\":false,\"implicit_Snap_used\":false,\"requested_targets\":%d,\"changed_targets\":%d,\"cut_mapping\":\"native_projected_exact\",\"boundaries\":[",req.head?"head":"tail",req.pid,(unsigned long long)req.root,(unsigned long long)part.partId,count,out.count);
 for(size_t i=0;i<protect->targets.size();++i){auto&t=protect->targets[i];fprintf(f,"%s{\"event_id\":\"%llx\",\"pitch_segment_hit\":%s,\"requested_seconds\":",i?",":"",(unsigned long long)t.id,t.hit?"true":"false");if(t.hit){fprintf(f,"%.17g,\"accepted_seconds\":",t.requested);if(t.mapped)fprintf(f,"%.17g",t.accepted);else fputs("null",f);}else fputs("null,\"accepted_seconds\":null",f);fprintf(f,",\"changed\":%s}",t.changed?"true":"false");}fputs("],",f);
 done();if(!out.count){fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true}",f);return;}
 runNativePlannedNotesBatchTransaction(f,requestId,out,false,&protect->before.part.all,[protect](int phase){return protect->boundary(phase);},req.head);
}
}
