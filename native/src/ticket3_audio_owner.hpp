#pragma once
// Include after project-track-tree.inc and audio-context-probe.inc.
// Caller holds active project, current PID/root and idle history guards.
// Retains a qualified exact Audio-track time context for native Add only;
// no edits, aggregate creation, numeric DestTrack, selection or fallback.
namespace ticket3_audio_owner {
using P = BridgeUnknown*;
struct Release { void operator()(P p) const {if(p) p->release();} };
using Lease = std::unique_ptr<BridgeUnknown, Release>;
struct Target {
 Lease event, context;
 uintptr_t root=0, generic=0, trackPrimary=0, owner=0;
 std::vector<unsigned> path;
 bool sameIdentity(const Target& rhs) const {
  return root && root==rhs.root && generic==rhs.generic && trackPrimary==rhs.trackPrimary && owner==rhs.owner && path==rhs.path;
 }
};
// Called synchronously with the tree from this exact check. Walk the live path
// and qualify the event and both primary interfaces again; do not keep the tree.
static bool captureFromFrame(P project, uintptr_t expectedRoot, uintptr_t trackRef,
                    const unsigned char* image, const project_track_tree::Frame& frame, Target& out) {
 out=Target{};
 if(!project || (uintptr_t)project!=expectedRoot || !trackRef || !image ||
    !audioContextProbeBinary(image) || !normalLeftProfile(image)) return false;
 if(!frame.complete) return false;
 const project_track_tree::Node* node=nullptr;
 for(const auto& n:frame.nodes) if(n.id==trackRef) {
  if(node) return false;
  node=&n;
 }
 if(!node || !node->track || node->path.empty() || !node->type.verified ||
    !node->type.type || strcmp(node->type.type->name,"MAudioTrackEvent")) return false;
 using Context=P(*)(void*,void*);
 using Iter=P(*)(void*);
 using End=bool(*)(void*);
 P generic=nullptr;
 const auto rootStatus=project->query(genericEventID,(void**)&generic);
 Lease event(generic);
 if(rootStatus!=OK || !event) return false;
 Lease context(slot<Context>(project,16)(project,nullptr));
 if(!context) return false;
 for(auto index:node->path) {
  Lease it(slot<Iter>(event.get(),28)(event.get()));
  if(!it) return false;
  P child=nullptr;
  for(unsigned j=0;;++j) {
   if(slot<End>(it.get(),4)(it.get())) return false;
   child=slot<Iter>(it.get(),3)(it.get());
   if(!child) return false;
   if(j==index) break;
  }
  generic=nullptr;
  const auto childStatus=child->query(genericEventID,(void**)&generic);
  Lease childEvent(generic);
  if(childStatus!=OK || !childEvent) return false;
  Lease childContext(slot<Context>(context.get(),3)(context.get(),childEvent.get()));
  if(!childContext) return false;
  event=std::move(childEvent);
  context=std::move(childContext);
 }
 if((uintptr_t)event.get()!=trackRef) return false;
 Lease primary(normalLeftPrimary(event.get(), image));
 Lease contextPrimary(normalLeftPrimary(context.get(), image));
 if(!primary || (uintptr_t)primary.get()!=node->type.primary || !contextPrimary ||
    !audio_context_probe::contextRole(contextPrimary.get(),image) ||
    !audio_context_probe::secondsContext(context.get(),image)) return false;
 const auto role=probeMidiTimeContext(context.get(),image);
 uintptr_t contextTrack=0, model=0, modelGetter=0;
 static constexpr const auto& ownerPin = ::compat_pins::tokens.k253;
 unsigned char bytes[sizeof(ownerPin)]{};
 const auto base=(uintptr_t)image;
 if(role.error || role.primary_id!=(uintptr_t)contextPrimary.get() ||
    !nativeWindowContextRead(role.primary_id+0x28,&contextTrack,8) ||
    contextTrack!=(uintptr_t)primary.get() ||
    !nativeWindowContextRead(base+0x5fa2448+0x230,&modelGetter,8) ||
    modelGetter!=base+0x31eb980 || !nativeWindowContextRead(modelGetter,bytes,sizeof(bytes)) ||
     compat_pins::compare(bytes,ownerPin,sizeof(bytes)) ||
    !nativeWindowContextRead(contextTrack+0x58,&model,8) || !model ||
    role.owner_id!=model) return false;
 // Caller compares two captures and guards project/history again immediately
 // before native Add and again before Submit; keep final event/context leases.
 out.root=expectedRoot;out.generic=trackRef;out.trackPrimary=contextTrack;out.owner=role.owner_id;
 out.path=node->path;out.event=std::move(event);out.context=std::move(context);
 return true;
}
[[maybe_unused]] static inline bool capture(P project, uintptr_t expectedRoot, uintptr_t trackRef,
                    const unsigned char* image, Target& out) {
 out=Target{};
 if(!project || (uintptr_t)project!=expectedRoot || !trackRef || !image ||
    !audioContextProbeBinary(image) || !normalLeftProfile(image)) return false;
 const auto frame=project_track_tree::captureTracksIteratively(project);
 return captureFromFrame(project,expectedRoot,trackRef,image,frame,out);
}
}
