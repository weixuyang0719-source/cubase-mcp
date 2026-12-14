#include "part-split-native-pins.hpp"
#include <set>
#include <optional>
#include "p0_split_policy_observe.inc"
namespace part_split {
// Complete read-only protection uses the existing dynamic endpoint frame.
// Original Split/Glue/Stretch dispatch, target guards and native ABI are unchanged.
struct Part {uintptr_t id=0,data=0;std::vector<int>path;std::shared_ptr<part_endpoint_batch::DynamicTarget>target;std::optional<p0_split::Notes> policyNotes;};
struct Frame {std::vector<Part>parts;bool complete=false;const char*error=nullptr;};
static const Part*find(const Frame&f,uintptr_t id){for(auto&p:f.parts)if(p.id==id)return &p;return nullptr;}
static bool capture(BridgeUnknown*p,uintptr_t,const unsigned char*h,Frame&f,const std::array<uintptr_t,3>& guarded={}){
 f={};auto list=project_part_repeat::census(p,h);if(!list.complete){f.error=list.error?list.error:"complete_known_MIDI_Part_census_required";return false;}
 for(auto&r:list.parts){Part row;row.id=r.id;row.data=r.data;row.path.assign(r.path,r.path+r.depth);row.target=std::make_shared<part_endpoint_batch::DynamicTarget>();for(int i=0;i<r.depth;++i){if(i)row.target->path+='.';row.target->path+=std::to_string(r.path[i]);}auto&t=*row.target;if(!part_endpoint_batch::acquire(p,h,t)||t.part!=r.id){f.error=row.target->error?row.target->error:"fresh_explicit_structural_Part_target_unavailable";return false;}part_endpoint_batch::capture(p,h,t,t.first,false,false);part_endpoint_batch::capture(p,h,t,t.second,false,false);if(!t.first.complete||!part_endpoint_batch::sameFrames(t.first,t.second)||!midiUnifiedEqual(r.snapshot,t.first.frame->part.all)){f.error=!t.first.complete?(t.first.error?t.first.error:"first_endpoint_frame_incomplete"):!part_endpoint_batch::sameFrames(t.first,t.second)?(t.second.error?t.second.error:"two_endpoint_frames_differ"):"census_and_endpoint_unified_payload_differ";return false;}if(std::find(guarded.begin(),guarded.end(),row.id)!=guarded.end()){
   row.policyNotes.emplace();
   if(!p0_split::readOrdinaryNotes(t,h,*row.policyNotes)){
    f.error="complete_ordinary_Note_payload_without_expressions_or_attributes_required";return false;
   }
  }f.parts.push_back(std::move(row));}
 f.complete=true;return true;
}
static bool sameTrack(const Part&a,const Part&b){return a.path.size()==b.path.size()&&a.path.size()>1&&std::equal(a.path.begin(),a.path.end()-1,b.path.begin());}
static bool samePart(const Part&a,const Part&b){return a.id==b.id&&a.data==b.data&&a.policyNotes==b.policyNotes&&sameTrack(a,b)&&normalLeftFramesEqual(*a.target->first.frame,*b.target->first.frame)&&part_endpoint_batch::sameFrames(a.target->first,b.target->first);}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.parts.size()!=b.parts.size())return false;for(auto&p:a.parts){auto q=find(b,p.id);if(!q||!samePart(p,*q))return false;}return true;}
static bool samePayload(const Part&a,int i,const Part&b,int j){
 auto&x=a.target->first;auto&y=b.target->first;auto&ar=x.frame->part.all;auto&br=y.frame->part.all;auto&r=ar.read.rows[i];auto&s=br.read.rows[j];auto u=midiUnifiedExtra(ar,r.eventId),v=midiUnifiedExtra(br,s.eventId);if(!u||!v||u->kind!=v->kind||u->channel!=v->channel||u->typedWord!=v->typedWord||u->typedNorm!=v->typedNorm||u->releaseNorm!=v->releaseNorm||u->releaseByte!=v->releaseByte||u->releaseVelocity!=v->releaseVelocity||r.vtableRaw!=s.vtableRaw||r.vtableMatchesNoteClass!=s.vtableMatchesNoteClass||r.isController!=s.isController||r.pitch!=s.pitch||r.velocityNormalized!=s.velocityNormalized||r.controller!=s.controller||r.controllerNormalized!=s.controllerNormalized)return false;
 auto&e=x.events[i];auto&z=y.events[j];if(e.start.endpoint.scalar!=z.start.endpoint.scalar||e.durationApplicable!=z.durationApplicable||(e.durationApplicable&&e.end.endpoint.scalar!=z.end.endpoint.scalar))return false;
 if(u->kind==MidiUnifiedCC){auto c=ccEnvelopeFind(x.frame->part.all,r.eventId),d=ccEnvelopeFind(y.frame->part.all,s.eventId);if(!c||!d||c->kind!=d->kind||(c->kind==1&& compat_pins::compare(c->xyw,d->xyw,sizeof(c->xyw))))return false;}return true;
}
static bool cleanCut(const Part&p,double cut){for(auto&e:p.target->first.events)if(e.durationApplicable&&e.start.endpoint.scalar<cut&&e.end.endpoint.scalar>cut)return false;return true;}
static bool slice(const Part&source,const Part&result,double start,double end){
 auto&from=source.target->first;auto&to=result.target->first;std::vector<bool>used(from.events.size(),false);unsigned visible=0,expected=0;for(auto&e:from.events)expected+=e.start.endpoint.scalar>=start&&e.start.endpoint.scalar<end;
 for(unsigned j=0;j<to.events.size();++j){bool matched=false;for(unsigned i=0;i<from.events.size();++i)if(!used[i]&&samePayload(source,i,result,j)){used[i]=true;matched=true;break;}if(!matched)return false;double s=to.events[j].start.endpoint.scalar;visible+=s>=start&&s<end;}
 if(visible!=expected)return false;for(unsigned i=0;i<from.events.size();++i){double s=from.events[i].start.endpoint.scalar;if(s>=start&&s<end&&!used[i])return false;}return true;
}
struct Effect {bool okay=false;uintptr_t left=0,right=0;unsigned hiddenLeft=0,hiddenRight=0;bool outputShared=false;const char*error="native_Split_structure_or_payload_unverified";};
static Effect effect(const Frame&a,const Frame&b,uintptr_t target,double cut){
 Effect e;auto p=find(a,target);if(!p||!a.complete||!b.complete||b.parts.size()!=a.parts.size()+1||!cleanCut(*p,cut))return e;std::vector<const Part*>results;
 for(auto&old:a.parts)if(old.id!=target){auto next=find(b,old.id);if(!next||!samePart(old,*next)){e.error="unrelated_Part_changed_by_Split";return e;}}
 for(auto&next:b.parts)if(next.id==target||!find(a,next.id))results.push_back(&next);if(results.size()!=2)return e;auto left=results[0],right=results[1];if(left->target->first.start.endpoint.scalar>right->target->first.start.endpoint.scalar)std::swap(left,right);
 double start=p->target->first.start.endpoint.scalar,end=p->target->first.end.endpoint.scalar;
 if(!sameTrack(*p,*left)||!sameTrack(*p,*right)||left->target->first.start.endpoint.scalar!=start||left->target->first.end.endpoint.scalar!=cut||right->target->first.start.endpoint.scalar!=cut||right->target->first.end.endpoint.scalar!=end||!slice(*p,*left,start,cut)||!slice(*p,*right,cut,end))return e;
 // Every stored original payload must survive at least once, including outside
 // original boundaries. Native copies hidden in both results are reported, not
 // mistaken for duplicated audible notes or certified chase/playback behavior.
 auto&old=p->target->first;for(unsigned i=0;i<old.events.size();++i){std::set<uintptr_t>ids;unsigned multiplicity=0;for(unsigned k=0;k<old.events.size();++k)if(samePayload(*p,i,*p,k))++multiplicity;for(auto result:results)for(unsigned j=0;j<result->target->first.events.size();++j)if(samePayload(*p,i,*result,j))ids.insert(result->target->first.events[j].id);if(ids.size()<multiplicity)return e;}
 for(auto&x:left->target->first.events)e.hiddenLeft+=x.start.endpoint.scalar<start||x.start.endpoint.scalar>=cut;for(auto&x:right->target->first.events)e.hiddenRight+=x.start.endpoint.scalar<cut||x.start.endpoint.scalar>=end;
 e.left=left->id;e.right=right->id;e.outputShared=left->data==right->data;e.okay=true;e.error=nullptr;return e;
}
}
