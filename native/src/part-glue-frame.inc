#include "glue-native-payload.hpp"
// Structural Glue reuses the independently verified complete Split frame reader.
namespace part_glue {
using part_split::Frame;using part_split::Part;using part_split::capture;
using part_split::same;using part_split::find;using part_split::samePart;
struct Target {std::vector<int>path;uintptr_t id=0;};
static bool parseTargets(const char*text,std::vector<Target>&out){
 if(!text||strlen(text)>=bridge_ceiling::kWireBytes)return false;   /* build 45: was 1600 bytes / depth 8 / index 511 */std::string s=text;size_t at=0;
 while(at<s.size()){size_t end=s.find(';',at);if(end==std::string::npos)end=s.size();auto token=s.substr(at,end-at);auto mark=token.find('@');if(mark==std::string::npos)return false;Target t;std::string path=token.substr(0,mark),id=token.substr(mark+1);if(id.empty()||id.size()>16)return false;for(char c:id){if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;t.id=t.id*16+(c<='9'?c-'0':c-'a'+10);}if(t.id<0x20)return false;
 size_t p=0;while(p<path.size()){size_t q=path.find('.',p);if(q==std::string::npos)q=path.size();auto n=path.substr(p,q-p);if(n.empty()||n.size()>7||(n.size()>1&&n[0]=='0'))return false;int v=0;for(char c:n){if(c<'0'||c>'9')return false;v=v*10+c-'0';}if((size_t)v>=bridge_ceiling::kChildrenPerNode)return false;t.path.push_back(v);if(t.path.size()>size_t(bridge_ceiling::kNestingDepth))return false;p=q+1;if(p==path.size())return false;}
 if(t.path.size()<2)return false;for(auto&old:out)if(old.id==t.id||old.path==t.path)return false;out.push_back(t);if(out.size()>size_t(bridge_ceiling::kRequestItems))return false;at=end+1;if(at==s.size())return false;}
 return out.size()>=2;
}
static bool selectedTarget(uintptr_t id,const std::vector<Target>&targets){for(auto&t:targets)if(t.id==id)return true;return false;}
static const char*targetsGuard(const Frame&f,const std::vector<Target>&targets){
 if(!f.complete||targets.size()<2||targets.size()>size_t(bridge_ceiling::kRequestItems))return "complete_frame_and_2_or_more_explicit_Parts_required"; /* build 45: was 2..64 */const Part*first=nullptr;
 for(auto&t:targets){auto p=find(f,t.id);if(!p||p->path!=t.path)return "fresh_explicit_Glue_Part_path_identity_mismatch";if(first&&!part_split::sameTrack(*first,*p))return "Glue_explicit_Parts_must_share_one_track";first=p;
 for(auto&peer:f.parts)if(peer.id!=p->id&&peer.data==p->data)return "source_shared_content_aliases_not_authorized_for_Glue";
 auto&v=p->target->first;for(auto&e:v.events)if(e.start.endpoint.scalar<v.start.endpoint.scalar||e.start.endpoint.scalar>=v.end.endpoint.scalar||(e.durationApplicable&&e.end.endpoint.scalar>v.end.endpoint.scalar))return "stored_events_outside_source_Part_boundaries_require_additional_Glue_visibility_contract";
 }return nullptr;
}

static glue_native_payload::Descriptor nativeDescriptor(const TimeRawDescriptor&d){return {d.kind,d.payload8,d.payload16};}
static glue_native_payload::Coordinate nativeCoordinate(const Part&p,unsigned i){auto&c=p.target->first;auto&e=c.events[i];glue_native_payload::Coordinate n;n.descriptor=nativeDescriptor(c.child.legacy.descriptor58);n.originDescriptor=nativeDescriptor(c.child.origin.descriptor88);n.descriptorKnown=c.child.legacy.available;n.originKnown=c.child.originLayoutPinned&&c.child.origin.observed;n.local=c.frame->part.childNativeStart[i];n.origin=c.child.origin.coordinate;n.durationApplicable=e.durationApplicable;n.length=c.frame->part.childNativeLength[i];n.durationKnown=e.durationDescriptorKnown&&e.duration.available;n.durationDescriptor=nativeDescriptor(e.duration.descriptor);n.formalEndKnown=e.formalEndKnown;n.formalEnd=e.formalEnd;return n;}
static bool sameNativePayload(const Part&a,unsigned i,const Part&b,unsigned j,glue_native_payload::Comparison&comparison){
 auto&x=a.target->first;auto&y=b.target->first;auto&r=x.frame->part.all.read.rows[i];auto&s=y.frame->part.all.read.rows[j];auto u=midiUnifiedExtra(x.frame->part.all,r.eventId),v=midiUnifiedExtra(y.frame->part.all,s.eventId);
 if(!u||!v||u->kind!=v->kind||u->channel!=v->channel||u->typedWord!=v->typedWord||u->typedNorm!=v->typedNorm||u->releaseNorm!=v->releaseNorm||u->releaseByte!=v->releaseByte||u->releaseVelocity!=v->releaseVelocity||r.vtableRaw!=s.vtableRaw||r.vtableMatchesNoteClass!=s.vtableMatchesNoteClass||r.isController!=s.isController||r.pitch!=s.pitch||r.velocityNormalized!=s.velocityNormalized||r.controller!=s.controller||r.controllerNormalized!=s.controllerNormalized)return false;
 if(u->kind==MidiUnifiedCC){auto c=ccEnvelopeFind(x.frame->part.all,r.eventId),d=ccEnvelopeFind(y.frame->part.all,s.eventId);if(!c||!d||c->kind!=d->kind||(c->kind==1&& compat_pins::compare(c->xyw,d->xyw,sizeof(c->xyw))))return false;}
 comparison=glue_native_payload::compare(nativeCoordinate(a,i),nativeCoordinate(b,j));return comparison.same;
}

struct Effect {bool okay=false;uintptr_t merged=0;size_t sourceEvents=0,derivedEndBitDifferences=0,formalEndBitDifferences=0;const char*error="native_Glue_structure_or_payload_unverified";};
static Effect effect(const Frame&before,const Frame&after,const std::vector<Target>&targets){
 Effect out;if(targetsGuard(before,targets)||!after.complete||after.parts.size()+targets.size()!=before.parts.size()+1)return out;const Part*merged=nullptr,*first=nullptr;double start=0,end=0;std::vector<std::pair<const Part*,unsigned>>source;
 for(auto&t:targets){auto p=find(before,t.id);if(!first){first=p;start=p->target->first.start.endpoint.scalar;end=p->target->first.end.endpoint.scalar;}else{start=(std::min)(start,p->target->first.start.endpoint.scalar);end=(std::max)(end,p->target->first.end.endpoint.scalar);}for(unsigned i=0;i<p->target->first.events.size();++i)source.push_back({p,i});}
 for(auto&p:before.parts)if(!selectedTarget(p.id,targets)){auto next=find(after,p.id);if(!next||!samePart(p,*next)){out.error="unrelated_Part_changed_by_Glue";return out;}}
 for(auto&p:after.parts)if(selectedTarget(p.id,targets)||!find(before,p.id)){if(merged)return out;merged=&p;}
 if(!merged||!part_split::sameTrack(*first,*merged)||merged->target->first.start.endpoint.scalar!=start||merged->target->first.end.endpoint.scalar!=end||merged->target->first.events.size()!=source.size())return out;
 std::vector<bool>used(source.size(),false);for(unsigned j=0;j<merged->target->first.events.size();++j){bool matched=false;for(unsigned i=0;i<source.size();++i)if(!used[i]){glue_native_payload::Comparison comparison;if(sameNativePayload(*source[i].first,source[i].second,*merged,j,comparison)){used[i]=true;matched=true;out.derivedEndBitDifferences+=comparison.derivedEndBitsDiffer;out.formalEndBitDifferences+=comparison.formalEndBitsDiffer;break;}}if(!matched){out.error="Glue_typed_payload_CC_shape_global_native_start_length_or_descriptor_changed";return out;}}
 out.okay=true;out.merged=merged->id;out.sourceEvents=source.size();out.error=nullptr;return out;
}
}
