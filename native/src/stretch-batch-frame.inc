#include "stretch-batch-core.hpp"
namespace part_stretch_batch {
using Single=part_stretch_content::Frame;using Stage=part_stretch_content::Stage;
struct Frame{std::vector<Single>targets;bool complete=false;const char*error=nullptr;};
static std::vector<uintptr_t>captureTargets;
static bool capture(BridgeUnknown*p,uintptr_t anchor,const unsigned char*h,Frame&out){
 out={};if(captureTargets.size()<2||captureTargets.size()>8||captureTargets[0]!=anchor){out.error="StretchBatch_explicit_capture_set_required";return false;}
 // One complete graph (including two endpoint/NE observations per Part) per
 // capture phase. Only target-specific raw fields differ between batch members.
 out.targets.emplace_back();if(!part_stretch_content::capture(p,anchor,h,out.targets.back())){out.error=out.targets.back().error;return false;}
 for(size_t i=1;i<captureTargets.size();++i){Single next=out.targets.front();next.target=captureTargets[i];next.raw.clear();next.complete=false;
  auto selected=part_split::find(next.core,next.target);if(!selected){out.error="Stretch_explicit_target_not_in_complete_project";return false;}
  MidiNoteReadArgument arg;arg.hasPartId=true;arg.partId=next.target;MidiCensusFind find;
  if(!midiNoteTimeResolve(p,arg,find)){releaseMidiCensusFind(find);out.error="Stretch_expression_Part_resolution_failed";return false;}
  auto pp=probeMidiTimeContext(find.parentContext,h),cp=probeMidiTimeContext(find.partContext,h);bool ok=!pp.error&&!cp.error;stretch_command_plan::Target raw;
  if(ok)ok=part_stretch_content::rawTarget(selected->id,pp.owner_id,true,h,raw);if(ok)next.raw.push_back(raw);
  for(auto&e:selected->target->first.events){if(!ok)break;if(e.kind!=MidiUnifiedNote&&e.kind!=MidiUnifiedCC){next.error="Stretch_first_contract_only_Note_and_CC_children";ok=false;break;}ok=part_stretch_content::rawTarget(e.id,cp.owner_id,false,h,raw);if(ok)next.raw.push_back(raw);}
  releaseMidiCensusFind(find);if(!ok){out.error=next.error?next.error:"Stretch_complete_stable_expression_or_raw_storage_required";return false;}
  next.complete=true;out.targets.push_back(std::move(next));
 }
 out.complete=true;return true;
}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.targets.size()!=b.targets.size())return false;for(size_t i=0;i<a.targets.size();++i)if(!part_stretch_content::same(a.targets[i],b.targets[i]))return false;return true;}
static const char*guard(const Frame&f,const stretch_batch_request::Request&r){
 if(!f.complete||f.targets.size()!=r.targets.size())return "StretchBatch_complete_explicit_before_set_required";
 for(size_t i=0;i<r.targets.size();++i){auto&single=f.targets[i];auto&t=r.targets[i];if(single.target!=t.id)return "StretchBatch_target_order_mismatch";if(auto why=part_stretch_content::guard(single))return why;
  auto p=part_split::find(single.core,t.id);if(!p||p->target->first.start.endpoint.scalar!=t.start||p->target->first.end.endpoint.scalar!=t.end)return "StretchBatch_observed_anchor_boundaries_changed";
 }
 return nullptr;
}
// Other explicit targets are projected only for the existing single-target
// predicate; every target gets its own unprojected raw/music/NE proof below.
static bool effect(const Frame&a,const Frame&b,const std::vector<Stage>&stages){
 if(!a.complete||!b.complete||a.targets.size()!=b.targets.size()||a.targets.size()!=stages.size()||a.targets.size()<2)return false;
 for(size_t i=0;i<a.targets.size();++i){auto&old=a.targets[i];auto&now=b.targets[i];if(old.target!=now.target||old.core.parts.size()!=now.core.parts.size()||old.expression.size()!=old.core.parts.size()||now.expression.size()!=now.core.parts.size())return false;
  Single projected=now;
  for(size_t j=0;j<a.targets.size();++j)if(j!=i){uintptr_t other=a.targets[j].target;size_t oi=old.core.parts.size(),ni=now.core.parts.size();for(size_t k=0;k<old.core.parts.size();++k)if(old.core.parts[k].id==other)oi=k;for(size_t k=0;k<now.core.parts.size();++k)if(now.core.parts[k].id==other)ni=k;
   if(oi==old.core.parts.size()||ni==now.core.parts.size()||old.core.parts[oi].data!=now.core.parts[ni].data||!part_split::sameTrack(old.core.parts[oi],now.core.parts[ni]))return false;
   projected.core.parts[ni]=old.core.parts[oi];projected.expression[ni]=old.expression[oi];
  }
  if(!part_stretch_content::effect(old,projected,stages[i]))return false;
 }
 return true;
}
}
