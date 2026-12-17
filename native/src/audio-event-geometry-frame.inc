#include "normal-left-dynamic-protection.inc"
#include "bridge-collection-ceiling.hpp"
#include <unordered_map>
#include "audio-bound-page.hpp"
#include <unordered_set>
#include "audio-source-unit-domain.hpp"
#include "audio-event-native-plan.inc"
#include "audio-sample-unit-join.hpp"
namespace audio_event_geometry {
struct Pin {std::shared_ptr<BridgeUnknown>p;};
static std::shared_ptr<BridgeUnknown>pin(BridgeUnknown*p){if(!p)return {};p->addRef();return std::shared_ptr<BridgeUnknown>(p,[](BridgeUnknown*x){x->release();});}
struct Audio {
 uintptr_t id=0;std::vector<int>path;wchar_t name[256]{};audio_event_payload::Snapshot payload;audio_context_probe::Frame context;
 double formalEnd=0;float sampleRate=0;uintptr_t rateFn=0,sourceVtable=0;TimeRawDescriptor durationDescriptor{};
 bool durationDescriptorObserved=false;audio_effective_duration::RateBinding independentRate;
 std::shared_ptr<BridgeUnknown>eventPin,sourcePin,auxPin;bool complete=false;const char*error=nullptr;
};
// frame is null only in a read-only lite capture (MIDI Part identity kept, content not read).
struct Midi {uintptr_t id=0;std::shared_ptr<DynamicNormalLeftFrame>frame;};
struct Node {uintptr_t id=0,parent=0,vt=0;wchar_t name[256]{};bool track=false,audio=false,midi=false;};
// Deploy 22: a read-only inspect only reports its target (and, for geometry, every Audio event). It does not need
// the content of every MIDI Part in the project (all notes), nor -- for properties/fades -- every other Audio
// event's deep payload. Lite captures keep the full node walk (identity, parent, roles), keep two captures that must
// agree and the history checks; they skip only what the reply never uses. Every write keeps full captures.
struct CaptureMode {bool midiContent=true;uintptr_t onlyAudio=0;};
static CaptureMode captureMode;
// D104. A MIDI insertion never consumes an unrelated clip's converted
// duration or a trim plan. Store a distinct, fresh content witness; never
// pass it to an audio editor as a complete Audio. Retain the pin lifetimes.
struct PeerAudio {
 uintptr_t id=0,parent=0;
 audio_event_payload::Snapshot payload;
 std::shared_ptr<BridgeUnknown> eventPin,sourcePin,auxPin;
};
static bool readPeerAudio(BridgeUnknown*g,uintptr_t parent,const unsigned char*h,PeerAudio&row){
 row.id=(uintptr_t)g;row.parent=parent;
 row.payload=audio_event_payload::capture(read,nullptr,row.id,(uintptr_t)h);
 if(!parent||!row.payload.complete)return false;
 auto source=(BridgeUnknown*)row.payload.sourceClip;
 auto aux=(BridgeUnknown*)row.payload.auxiliaryModel;
 auto image=midiCensusImage();
 for(auto x:{source,aux})if(x&&(!midiCensusCallable(image,x,1,nullptr)||!midiCensusCallable(image,x,2,nullptr)))return false;
 row.eventPin=pin(g);row.sourcePin=pin(source);if(aux)row.auxPin=pin(aux);
 return audio_event_payload::same(row.payload,audio_event_payload::capture(read,nullptr,row.id,(uintptr_t)h));
}
struct Graph {bool audioProfilesChecked=false;bool midiBoundary=false;std::vector<PeerAudio>audioPeers;double captureMilliseconds=0,audioMilliseconds=0,midiMilliseconds=0;bool lite=false;unsigned liteSkippedAudio=0;
 // Deploy 23: where one Audio event read spends its time (sum over the capture), VirtualQuery count/time, and reuse.
 double phaseMs[6]{};unsigned long long virtualQueries=0,virtualQueryHits=0;double virtualQueryMs=0;unsigned audioReused=0,midiReused=0;unsigned toleratedChildren=0;std::vector<Node>nodes;std::unordered_set<uintptr_t>seen;/*build 44: O(1) duplicate/cycle check*/std::vector<Audio>audio;std::vector<Midi>midi;bool complete=false;const char*error=nullptr;};
static bool independentEffectiveDurationQualified(const TimeRawDescriptor&duration,const audio_context_probe::Frame&context){
 const auto&own=context.own.legacy.descriptor58;
 const auto&origin=context.own.origin.descriptor88;
 double scale=0;memcpy(&scale,&duration.payload8,8);
 return context.secondsVerified&&audio_sample_unit_join::sameKind10Scale(duration,own)&&
        audio_sample_unit_join::sameKind10Scale(duration,origin)&&context.nativeLength>0&&
        context.nativeLength*scale==context.parentLength;
}
// Phases: 0 name+first payload, 1 seconds context, 2 context capture, 3 duration descriptor+formal end,
// 4 source rate/ownership methods, 5 second payload.
static double audioPhaseMs[6]{};
struct PhaseClock{int i;std::chrono::steady_clock::time_point t=std::chrono::steady_clock::now();explicit PhaseClock(int k):i(k){}
 void advance(int next){const auto now=std::chrono::steady_clock::now();audioPhaseMs[i]+=std::chrono::duration<double,std::milli>(now-t).count();i=next;t=now;}
 ~PhaseClock(){advance(i);}};
// Deploy 23: per-handler reuse of Audio-event / MIDI-Part reads. A write handler runs on the UI thread without pumping,
// so between two of its own captures nothing on that thread can change the project; it still re-reads, which is the
// cost (~0.1 s per Audio event). An AudioCacheScope lets the handler's captures reuse the reads of events that are
// NOT its target. The node walk (identity, parent, roles, names) and the target event are read fresh in every capture.
// invalidateCaptureCache() is called right before every submit (the write), so every capture after the write reads
// every event fresh at least once; the scope clears on every exit. Lite (read-only) captures never use it.
struct CachedAudio{uintptr_t id=0,parent=0;Audio audio;};
struct CachedMidi{uintptr_t id=0,parent=0;std::shared_ptr<DynamicNormalLeftFrame>frame;};
struct CaptureCache{
 // The two independent complete graphs retained by the property writer own
 // all pins already. Borrow only within one side of Submit. No raw pointers
 // into growing vectors and no reuse after invalidation or outside the call.
 std::shared_ptr<const Graph> propertySource;
 bool enabled=false;uintptr_t fresh[2]{};std::unordered_set<uintptr_t> freshCopies;std::vector<CachedAudio>audio;std::vector<CachedMidi>midi;std::vector<Graph>steps;std::unordered_map<uintptr_t,size_t>audioAt,midiAt;/*build 45 (R39): id -> row, was a linear scan per node*/};
static CaptureCache captureCache;
static void invalidateCaptureCache(){captureCache.propertySource.reset();captureCache.audio.clear();captureCache.midi.clear();captureCache.audioAt.clear();captureCache.midiAt.clear();clearNativeRegionCache();}
struct CaptureCacheScope{
 NativeRegionCacheScope regions;
 explicit CaptureCacheScope(uintptr_t target,uintptr_t second=0){captureCache=CaptureCache{};captureCache.enabled=true;captureCache.fresh[0]=target;captureCache.fresh[1]=second;}
 ~CaptureCacheScope(){captureCache=CaptureCache{};}
 CaptureCacheScope(const CaptureCacheScope&)=delete;CaptureCacheScope&operator=(const CaptureCacheScope&)=delete;
};
// Build 54.1 (Round 21 LOW): the capture cache (and the native region stretch) is OFF during the Submit call itself: a
// capture the host triggers re-entrantly inside Submit (an observer, a notification) reads fresh. The pause invalidates
// on entry, disables, and on exit restores the enabled flag (still empty) and the stretch state; every submit site uses it.
struct CaptureCacheSubmitPause{
 bool wasEnabled;bool regionsWereSuspended;
 CaptureCacheSubmitPause():wasEnabled(captureCache.enabled),regionsWereSuspended(nativeRegionCache.suspended){invalidateCaptureCache();captureCache.enabled=false;suspendNativeRegionCache();}
 ~CaptureCacheSubmitPause(){invalidateCaptureCache();captureCache.enabled=wasEnabled;nativeRegionCache.suspended=regionsWereSuspended;}
 CaptureCacheSubmitPause(const CaptureCacheSubmitPause&)=delete;CaptureCacheSubmitPause&operator=(const CaptureCacheSubmitPause&)=delete;
};
static bool cacheUsable(uintptr_t id){return captureCache.enabled&&captureMode.midiContent&&!captureMode.onlyAudio&&id&&id!=captureCache.fresh[0]&&id!=captureCache.fresh[1]&&!captureCache.freshCopies.count(id);}
static Audio audio(BridgeUnknown*g,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<int>&path,const unsigned char*h,bool profilesChecked=false){Audio a;PhaseClock clock(0);a.id=(uintptr_t)g;a.path=path;if(!copiedEventName(g,a.name)){a.error="bounded_Audio_name_unreadable";return a;}
 a.payload=audio_event_payload::capture(read,nullptr,a.id,(uintptr_t)h);if(!a.payload.complete){a.error=a.payload.error;return a;}
 clock.advance(1);if(!audio_context_probe::secondsContext(parent,h)){a.error="qualified_parent_project_seconds_context_required";return a;}
 auto pc=normalLeftPrimary(parent,h),oc=normalLeftPrimary(own,h);if(!pc||!oc){if(pc)pc->release();if(oc)oc->release();a.error="formal_Audio_context_leases_required";return a;}
 clock.advance(2);audio_context_probe::Target t;t.event=g;g->addRef();t.parent=parent;parent->addRef();t.own=own;own->addRef();a.context=audio_context_probe::capture(t,pc,oc,h,true,profilesChecked);
 clock.advance(3);auto descriptor=readAudioEffectiveDurationDescriptor((uintptr_t)pc,a.payload.primary,a.payload.sourceClip,h,profilesChecked);using Get=double(*)(void*,void*);a.formalEnd=slot<Get>(g,24)(g,parent);pc->release();oc->release();
 a.durationDescriptor=descriptor.descriptor;a.durationDescriptorObserved=descriptor.descriptorObserved;
 a.sampleRate=descriptor.sampleRate;a.independentRate=descriptor.independentRate;
 if(!descriptor.available){a.error=descriptor.error?descriptor.error:"Audio_effective_duration_descriptor_unavailable";return a;}
 if(!a.context.known||!a.context.secondsVerified||!std::isfinite(a.formalEnd)||a.formalEnd<=a.context.parentStart||a.context.nativeStart!=a.payload.nativeStart||a.context.nativeLength!=a.payload.rawLength){a.error="complete_Audio_parent_formal_and_raw_time_roles_required";return a;}
 if(a.independentRate.owner&&!independentEffectiveDurationQualified(a.durationDescriptor,a.context)){
  a.error="Audio_independent_effective_duration_and_own_context_not_joined";return a;
 }
 clock.advance(4);auto image=midiCensusImage();if(!midiCensusCallable(image,(BridgeUnknown*)a.payload.sourceClip,68,nullptr)){a.error="formal_source_sample_rate_method_unavailable";return a;}
 nativeWindowContextRead(a.payload.sourceClip,&a.sourceVtable,8);nativeWindowContextRead(a.sourceVtable+0x220,&a.rateFn,8);using Rate=float(*)(void*);a.sampleRate=((Rate)a.rateFn)((void*)a.payload.sourceClip);
 // Source duration is formally qualified above. Its equality to the own
 // content context is a Trim requirement, not an observation or Move prerequisite.
 // Keep both descriptors unchanged; no raw duration/offset conversion is done.
 // Preserve the positive finite rate condition formerly implied by qualify().
 if(!std::isfinite(a.sampleRate)||a.sampleRate<=0){a.error="formal_source_sample_rate_not_positive_finite";return a;}
 if(a.independentRate.owner&&(a.sampleRate!=descriptor.sampleRate||a.rateFn!=descriptor.rateFn||a.sourceVtable!=descriptor.sourceVtable)){
  a.error="Audio_independent_effective_duration_or_clip_rate_changed";return a;
 }
 // The exact original SetSource1e293f0 uses slots1/2 on this source field.
 if(!midiCensusCallable(image,(BridgeUnknown*)a.payload.sourceClip,1,nullptr)||!midiCensusCallable(image,(BridgeUnknown*)a.payload.sourceClip,2,nullptr)){a.error="source_reference_ownership_methods_unavailable";return a;}
 a.eventPin=pin(g);a.sourcePin=pin((BridgeUnknown*)a.payload.sourceClip);
 if(a.payload.auxiliaryModel){if(!midiCensusCallable(image,(BridgeUnknown*)a.payload.auxiliaryModel,1,nullptr)||!midiCensusCallable(image,(BridgeUnknown*)a.payload.auxiliaryModel,2,nullptr)){a.error="auxiliary_model_reference_methods_unavailable";return a;}a.auxPin=pin((BridgeUnknown*)a.payload.auxiliaryModel);}
 clock.advance(5);auto last=audio_event_payload::capture(read,nullptr,a.id,(uintptr_t)h);if(!audio_event_payload::same(a.payload,last)){a.error="Audio_payload_changed_during_source_and_context_read";return a;}a.complete=true;return a;
}
static audio_source_unit_domain::Kind sourceDomain(const Audio&a){
 return audio_source_unit_domain::qualify(a.durationDescriptor,a.context.parent.legacy.descriptor58,a.context.parent.origin.descriptor88,a.context.own.legacy.descriptor58,a.context.own.origin.descriptor88,a.sampleRate);
}
static bool actionDomainQualified(const Audio&a,Action action){return action==Action::Move||action==Action::ToFront||action==Action::ToBack||sourceDomain(a)!=audio_source_unit_domain::Kind::Unknown;}
static bool markerTrackLeaf(BridgeUnknown*g,const unsigned char*h){
 void*vt=nullptr;using Iter=BridgeUnknown*(*)(void*);
 return h&&g&&nativePointerAt(g,0,&vt)&&(uintptr_t)vt==(uintptr_t)(h+0x60a2bb0)&&(uintptr_t)slot<Iter>(g,28)==(uintptr_t)(h+0x31a9890);
}
// Deploy-9 audit: only MIDI/Instrument/Audio/Folder tracks own the Audio events and MIDI Parts this graph protects.
// Every other track class (Marker, Chord, Tempo, Signature, Video, Ruler, Arranger, Group/FX, VCA, unknown) may own
// events that have no child context or are neither Audio nor MIDI; those children are tolerated (skipped) instead of
// refusing every graph-protected op in the project. Audio events / MIDI Parts found under them are still captured.
static bool musicTrackClass(const unsigned char*h,uintptr_t id,uintptr_t vt){
 auto type=project_track_type::inspect((uintptr_t)h,id,vt,nativeWindowContextRead);if(!type.verified||!type.type)return false;const char*k=type.type->kind;
 return !strcmp(k,"native_midi_track_event")||!strcmp(k,"native_instrument_track_event")||!strncmp(k,"native_audio_track_event",24)||!strcmp(k,"native_folder_track");
}
static bool walk(BridgeUnknown*p,BridgeUnknown*g,BridgeUnknown*own,BridgeUnknown*parent,uintptr_t parentId,std::vector<int>&path,Graph&out,const unsigned char*h,bool tolerant=false,audio_bound_page::Span scope={}){
 // build 44 (R25): no project-size cap; only named memory/stack-safety ceilings far above any real project.
 if(out.nodes.size()>=bridge_ceiling::kProjectNodes){out.error="project_graph_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_NODES_TEXT "_nodes";return false;}
 if(path.size()>bridge_ceiling::kNestingDepth){out.error="project_nesting_exceeds_stack_safety_ceiling_" BRIDGE_CEILING_DEPTH_TEXT "_levels";return false;}
 Node node;node.id=(uintptr_t)g;node.parent=parentId;void*vt=nullptr;if(!nativePointerAt(g,0,&vt)||!copiedEventName(g,node.name)){out.error="generic_project_node_identity_name_unavailable";return false;}node.vt=(uintptr_t)vt;if(!out.seen.insert(node.id).second){out.error="duplicate_or_cyclic_project_node";return false;}
 BridgeUnknown*track=nullptr;node.track=g->query(trackCompatibleID,(void**)&track)==OK&&track;if(track)track->release();node.audio=audio_context_probe::eventRole(g,h);node.midi=midiPartConcreteRole(g,h);out.nodes.push_back(node);
 if(scope){
  // A bounds request cannot open an unrelated subtree, reinterpret a moved event, or hydrate MIDI.
  const bool leaf=scope.leaf(path.size());
  if(scope.done()||(leaf?(!node.audio||scope.first->id!=node.id||scope.first->track!=parentId):
     (node.audio||node.midi||(!path.empty()&&(!node.track||markerTrackLeaf(g,h)))))){
   out.error="Audio_page_event_or_parent_changed";return false;
  }
 }
 if(node.audio&&captureMode.onlyAudio&&node.id!=captureMode.onlyAudio){if(!parent){out.error="Audio_event_parent_role";return false;}out.liteSkippedAudio++;return true;}
 if(node.audio&&out.midiBoundary){
  out.audioPeers.emplace_back();
  if(!parent||!readPeerAudio(g,parentId,h,out.audioPeers.back())){out.error="existing_audio_event_payload_changed_or_incomplete";return false;}
  return true;
 }
 if(node.audio){
  if(!parent){out.error="Audio_event_parent_role";return false;}
  const auto audioStarted=std::chrono::steady_clock::now();bool reused=false;
  if(!scope&&cacheUsable(node.id)){
   if(auto*origin=captureCache.propertySource.get()){
    const size_t j=out.audio.size(),i=out.nodes.size()-1;
    if(origin!=&out&&origin->complete&&i<origin->nodes.size()&&j<origin->audio.size()){
     const auto&n=origin->nodes[i];const auto&a=origin->audio[j];
     if(n.id==node.id&&n.audio&&n.parent==parentId&&a.id==node.id&&a.path==path&&a.complete){
      out.audio.push_back(a);out.audioReused++;reused=true;
     }
    }
   }else{
    auto at=captureCache.audioAt.find(node.id);
    if(at!=captureCache.audioAt.end()&&at->second<captureCache.audio.size()){
     auto&c=captureCache.audio[at->second];
     if(c.id==node.id&&c.parent==parentId&&c.audio.path==path){out.audio.push_back(c.audio);out.audioReused++;reused=true;}
    }
   }
  }
  if(!reused){
   out.audio.push_back(audio(g,parent,own,path,h,out.audioProfilesChecked));
   if(out.audio.back().complete){
    out.audioProfilesChecked=true;
    if(!scope&&cacheUsable(node.id)&&!captureCache.propertySource){
     captureCache.audioAt[node.id]=captureCache.audio.size();captureCache.audio.push_back({node.id,parentId,out.audio.back()});
    }
   }
  }
  out.audioMilliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-audioStarted).count();
  if(!out.audio.back().complete){out.error=out.audio.back().error;return false;}return true;
 }
 if(node.midi){Midi m;m.id=node.id;if(!captureMode.midiContent){out.midi.push_back(m);return true;}const auto midiStarted=std::chrono::steady_clock::now();bool midiReused=false;if(cacheUsable(node.id)){auto at=captureCache.midiAt.find(node.id);if(at!=captureCache.midiAt.end()&&at->second<captureCache.midi.size()){auto&c=captureCache.midi[at->second];if(c.id==node.id&&c.parent==parentId){m.frame=c.frame;midiReused=true;out.midiReused++;}}}bool midiOk=true;if(!midiReused){m.frame=std::make_shared<DynamicNormalLeftFrame>();midiOk=captureNormalLeftFrameResolved(g,parent,own,h,*m.frame);if(midiOk&&cacheUsable(node.id)){captureCache.midiAt[node.id]=captureCache.midi.size();captureCache.midi.push_back({node.id,parentId,m.frame});}}out.midiMilliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-midiStarted).count();if(!midiOk){out.error="complete_unrelated_MIDI_Part_frame_unavailable";return false;}out.midi.push_back(m);return true;}
 if(!path.empty()&&!node.track){if(tolerant){out.toleratedChildren++;return true;}out.error="project_object_outside_known_track_AudioEvent_MIDI_Part_scope";return false;}
 using Iter=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);using Context=BridgeUnknown*(*)(void*,void*);
 // Stage E r3: a Marker Track (generic vt 0x60a2bb0, child iterator slot 28 = 0x31a9890, the same pins the
 // marker inspect/edit ops bind) owns marker events. They are neither Audio events nor MIDI Parts and the
 // track's own context gives them no child context, so descending refused every graph-protected op
 // (part create, track selection, Audio edits) once one marker existed. Enumerate them as generic children so
 // the scan stays complete, but keep them out of the Audio/MIDI graph.
 if(markerTrackLeaf(g,h)){
  auto it=slot<Iter>(g,28)(g);if(!it){out.error="complete_marker_track_iterator_required";return false;}MidiDynamicRef iteratorLease(it);unsigned index=0;
  while(!slot<End>(it,4)(it)){
   if(index++>=bridge_ceiling::kChildrenPerNode){out.error="marker_track_children_exceed_memory_safety_ceiling_" BRIDGE_CEILING_CHILDREN_TEXT;return false;}auto child=slot<Next>(it,3)(it);BridgeUnknown*cg=nullptr;
   if(!child||child->query(genericEventID,(void**)&cg)!=OK||!cg){out.error="non_generic_marker_track_child";return false;}MidiDynamicRef childLease(cg);
  }
  return true;
 }
 const bool childTolerant=node.track&&!musicTrackClass(h,node.id,node.vt);
 auto it=slot<Iter>(g,28)(g);
 // Deploy 17: a Ruler track (generic vt 0x62cdcf8) is track-compatible with no child iterator and no events.
 if(!it&&node.track&&node.vt==(uintptr_t)(h+0x62cdcf8))return true;
 if(!it){out.error="complete_known_track_iterator_required";return false;}MidiDynamicRef iteratorLease(it);bool ok=true;unsigned index=0;
 while((!scope||!scope.done())&&!slot<End>(it,4)(it)){
  if(index>=bridge_ceiling::kChildrenPerNode){out.error="track_children_exceed_memory_safety_ceiling_" BRIDGE_CEILING_CHILDREN_TEXT;ok=false;break;}auto child=slot<Next>(it,3)(it);
  audio_bound_page::Span selected;
  if(scope){
   selected=scope.child(path.size(),int(index));
   if(selected.done()){++index;continue;}
  }
  BridgeUnknown*cg=nullptr,*cc=nullptr;
  if(child&&child->query(genericEventID,(void**)&cg)==OK&&cg){
   // A single-event inspect only needs identity for the OTHER audio leaves.
   // Keep identity, parent, vtable, role, name and cycle checks on both walks.
   // Do not ask Cubase to materialize an unused time context for those leaves.
   // Unknown/tolerant track classes and every write retain their old path.
   if(!scope&&!childTolerant&&captureMode.onlyAudio&&!captureMode.midiContent&&
      (uintptr_t)cg!=captureMode.onlyAudio&&audio_context_probe::eventRole(cg,h)){
    MidiDynamicRef audioLease(cg);
    if(out.nodes.size()>=bridge_ceiling::kProjectNodes){out.error="project_graph_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_NODES_TEXT "_nodes";return false;}
    if(path.size()+1>bridge_ceiling::kNestingDepth){out.error="project_nesting_exceeds_stack_safety_ceiling_" BRIDGE_CEILING_DEPTH_TEXT "_levels";return false;}
    if(!out.seen.insert((uintptr_t)cg).second){out.error="duplicate_or_cyclic_project_node";return false;}
    out.nodes.emplace_back();auto&peer=out.nodes.back();
    peer.id=(uintptr_t)cg;peer.parent=node.id;peer.audio=true;
    void*vt=nullptr;
    if(!nativePointerAt(cg,0,&vt)||!copiedEventName(cg,peer.name)){out.error="generic_project_node_identity_name_unavailable";return false;}
    peer.vt=(uintptr_t)vt;
    BridgeUnknown* compatible=nullptr;
    peer.track=cg->query(trackCompatibleID,(void**)&compatible)==OK&&compatible;
    if(compatible)compatible->release();
    peer.midi=midiPartConcreteRole(cg,h);
    ++out.liteSkippedAudio;++index;continue;
   }
   cc=slot<Context>(own,3)(own,cg);
  }
  MidiDynamicRef childLease(cg),contextLease(cc);if(!child||!cg||!cc){if(!scope&&childTolerant&&child){++index;out.toleratedChildren++;continue;}out.error="non_generic_or_uncontextualized_project_child";ok=false;break;}
  path.push_back((int)index++);ok=walk(p,cg,cc,own,node.id,path,out,h,childTolerant,selected);path.pop_back();if(!ok)break;
 }
 if(ok&&scope&&!scope.done()){out.error="Audio_page_path_no_longer_present";return false;}
 return ok;
}
// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool captureGraphUnguarded(BridgeUnknown*p,const unsigned char*h,Graph&out,audio_bound_page::Span,bool,const Graph*);
static bool captureGraph(BridgeUnknown*p,const unsigned char*h,Graph&out,audio_bound_page::Span scope={},bool midiBoundary=false,const Graph* capacity=nullptr){bool r=false;auto body=[&]{r=captureGraphUnguarded(p,h,out,scope,midiBoundary,capacity);};if(!nativeGuardedWindow(body,"captureGraph")){out.error="host_fault_during_cached_read_window_nothing_submitted";return false;}return r;}
static bool captureGraphUnguarded(BridgeUnknown*p,const unsigned char*h,Graph&out,audio_bound_page::Span scope,bool midiBoundary,const Graph* capacity)try{NativeRegionCacheScope regions;auto started=std::chrono::steady_clock::now();out=Graph{};const auto vh0=nativeVirtualQueryHits;for(auto&x:audioPhaseMs)x=0;const auto vq0=nativeVirtualQueryCount,vqt0=nativeVirtualQueryTicks;struct Collect{Graph&o;unsigned long long c,t,h0;~Collect(){for(int i=0;i<6;++i)o.phaseMs[i]=audioPhaseMs[i];o.virtualQueries=nativeVirtualQueryCount-c;o.virtualQueryHits=nativeVirtualQueryHits-h0;LARGE_INTEGER f;QueryPerformanceFrequency(&f);o.virtualQueryMs=f.QuadPart?(double)(nativeVirtualQueryTicks-t)*1000.0/(double)f.QuadPart:0;
  if(captureCache.enabled&&captureCache.steps.size()<16){Graph g;g.captureMilliseconds=o.captureMilliseconds;g.audioMilliseconds=o.audioMilliseconds;g.midiMilliseconds=o.midiMilliseconds;for(int i=0;i<6;++i)g.phaseMs[i]=o.phaseMs[i];g.virtualQueries=o.virtualQueries;g.virtualQueryHits=o.virtualQueryHits;g.virtualQueryMs=o.virtualQueryMs;g.audioReused=o.audioReused;g.midiReused=o.midiReused;captureCache.steps.push_back(std::move(g));}}}collect{out,vq0,vqt0,vh0};
 // D149. Only use counts to reserve storage. Every node, peer, path, and the
 // edited event still goes through the original walk, even after a resize.
 if(capacity){
  out.nodes.reserve(capacity->nodes.size());out.seen.reserve(capacity->nodes.size());
  out.audio.reserve(capacity->audio.size());out.midi.reserve(capacity->midi.size());
 }
 BridgeUnknown*g=nullptr;using Context=BridgeUnknown*(*)(void*,void*);
 bool generic=p&&p->query(genericEventID,(void**)&g)==OK&&g;MidiDynamicRef genericLease(g);
 if(!generic){out.error="active_root_generic_and_context_required";return false;}
 auto context=slot<Context>(p,16)(p,nullptr);MidiDynamicRef contextLease(context);
 if(!context){out.error="active_root_generic_and_context_required";return false;}
 out.lite=scope||!captureMode.midiContent||captureMode.onlyAudio;
 if(midiBoundary&&out.lite){out.error="mixed_capture_purpose";return false;}
 out.midiBoundary=midiBoundary;out.lite|=midiBoundary;std::vector<int>path;out.complete=walk(p,g,context,nullptr,0,path,out,h,false,scope);
 // Immutable decoder profiles only, never sample data, parameters or time.
 // A changed profile at the end of the traversal invalidates this pass.
 if(out.complete&&out.audioProfilesChecked&&out.audio.size()>1&&
    (!audio_context_probe::secondsDestination(h)||!audioEffectiveDurationBinary(h))){
  out.complete=false;out.error="Audio_time_profile_changed_during_capture";
 }
 out.captureMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();return out.complete;
}catch(const std::bad_alloc&){out.complete=false;out.error="complete_project_graph_allocation_failed";return false;}
 catch(const std::length_error&){out.complete=false;out.error="complete_project_graph_size_unrepresentable";return false;}
// Read-only callers only. Restores the full mode on every exit, so a write can never inherit a lite capture.
static bool captureGraphLite(BridgeUnknown*p,const unsigned char*h,Graph&out,uintptr_t onlyAudio,const Graph*capacity=nullptr){
 struct Restore{~Restore(){captureMode=CaptureMode{};}} restore;captureMode.midiContent=false;captureMode.onlyAudio=onlyAudio;
 return captureGraph(p,h,out,{},false,capacity);
}
static void emitGraphTiming(FILE*f,const Graph&g){
 fprintf(f,"{\"graph_capture_ms\":%.3f,\"audio_read_ms\":%.3f,\"midi_content_ms\":%.3f,\"audio_phase_ms\":{\"name_payload\":%.3f,\"seconds_context\":%.3f,\"context_capture\":%.3f,\"duration_descriptor\":%.3f,\"source_rate_methods\":%.3f,\"second_payload\":%.3f},\"virtual_queries\":%llu,\"virtual_query_cache_hits\":%llu,\"virtual_query_ms\":%.3f,\"audio_reused\":%u,\"midi_reused\":%u}",
  g.captureMilliseconds,g.audioMilliseconds,g.midiMilliseconds,g.phaseMs[0],g.phaseMs[1],g.phaseMs[2],g.phaseMs[3],g.phaseMs[4],g.phaseMs[5],g.virtualQueries,g.virtualQueryHits,g.virtualQueryMs,g.audioReused,g.midiReused);
}
static void emitCaptureDiagnostics(FILE*f,const Graph&a,const Graph&b){
 fprintf(f,"\"capture_diagnostics\":{\"lite\":%s,\"graph_capture_ms\":[%.3f,%.3f],\"audio_read_ms\":[%.3f,%.3f],\"midi_content_ms\":[%.3f,%.3f],\"nodes\":%zu,\"audio_events_read\":%zu,\"audio_events_identity_only\":%u,\"midi_parts\":%zu,\"first\":",
  a.lite&&b.lite?"true":"false",a.captureMilliseconds,b.captureMilliseconds,a.audioMilliseconds,b.audioMilliseconds,a.midiMilliseconds,b.midiMilliseconds,b.nodes.size(),b.audio.size(),b.liteSkippedAudio,b.midi.size());
 emitGraphTiming(f,a);fputc('}',f);
}
// Deploy 23: write handlers report every capture they made (in order) so the cost per step is visible.
static void emitCaptureSteps(FILE*f){
 fputs(",\"capture_steps\":[",f);bool first=true;for(auto&g:captureCache.steps){if(!first)fputc(',',f);first=false;emitGraphTiming(f,g);}fputc(']',f);
}
static const Audio*find(const Graph&g,uintptr_t id){for(auto&a:g.audio)if(a.id==id)return &a;return nullptr;}
// D103. Most protected inventories keep the exact same order. Compare in
// place. On the first displaced id use the original unordered matching path.

static bool nodesSame(const Graph&a,const Graph&b){if(a.midiBoundary||b.midiBoundary||a.lite!=b.lite||!a.complete||!b.complete||a.nodes.size()!=b.nodes.size()||a.audio.size()!=b.audio.size()||a.midi.size()!=b.midi.size())return false;bool aligned=true;
 for(size_t i=0;i<a.nodes.size();++i){const auto&x=a.nodes[i];const auto&y=b.nodes[i];if(x.id!=y.id){aligned=false;break;}
 if(x.parent!=y.parent||x.vt!=y.vt||x.track!=y.track||x.audio!=y.audio||x.midi!=y.midi||wcscmp(x.name,y.name))return false;}
 if(aligned)return true;
 std::unordered_map<uintptr_t,size_t>at;at.reserve(b.nodes.size());for(size_t i=0;i<b.nodes.size();++i)at.emplace(b.nodes[i].id,i);for(auto&x:a.nodes){auto k=at.find(x.id);if(k==at.end())return false;auto z=b.nodes.begin()+(ptrdiff_t)k->second;if(x.parent!=z->parent||x.vt!=z->vt||x.track!=z->track||x.audio!=z->audio||x.midi!=z->midi||wcscmp(x.name,z->name))return false;}return true;}
// Paths are transient enumeration positions; Node IDs and parent IDs bind membership.
// A legitimate Audio Move/left trim may reorder the same Track event list.
static bool metadataSame(const Audio&a,const Audio&b){return a.complete&&b.complete&&a.id==b.id&&!wcscmp(a.name,b.name)&&audio_event_payload::payloadSame(a.payload,b.payload)&&a.sampleRate==b.sampleRate&&a.rateFn==b.rateFn&&a.sourceVtable==b.sourceVtable&&a.independentRate==b.independentRate&&audio_context_probe::dsame(a.durationDescriptor,b.durationDescriptor)&&a.context.parentOwner==b.context.parentOwner&&a.context.ownOwner==b.context.ownOwner&&audio_context_probe::csame(a.context.parent,b.context.parent)&&audio_context_probe::dsame(a.context.own.legacy.descriptor58,b.context.own.legacy.descriptor58)&&audio_context_probe::dsame(a.context.own.origin.descriptor88,b.context.own.origin.descriptor88);}
static bool audioSame(const Audio&a,const Audio&b){return metadataSame(a,b)&&audio_event_payload::same(a.payload,b.payload)&&audio_context_probe::same(a.context,b.context)&&audio_event_payload::bitsEqual(a.formalEnd,b.formalEnd);}
static bool sameAudioInventory(const Graph&a,const Graph&b){
 if(a.midiBoundary||b.midiBoundary){
  if(!a.midiBoundary||!b.midiBoundary||!a.complete||!b.complete||
     !a.audio.empty()||!b.audio.empty()||a.audioPeers.size()!=b.audioPeers.size())return false;
  for(size_t i=0;i<a.audioPeers.size();++i){
   const auto&x=a.audioPeers[i];const auto&y=b.audioPeers[i];
   if(x.id!=y.id||x.parent!=y.parent||!audio_event_payload::same(x.payload,y.payload))return false;
  }
  return true;
 }
 if(a.audio.size()!=b.audio.size())return false;
 for(size_t i=0;i<a.audio.size();++i){
  const auto&x=a.audio[i];const auto&y=b.audio[i];
  if(x.id!=y.id){
   std::unordered_map<uintptr_t,const Audio*>byId;byId.reserve(b.audio.size());
   for(const auto&row:b.audio)if(!byId.emplace(row.id,&row).second)return false;
   for(const auto&row:a.audio){auto k=byId.find(row.id);if(k==byId.end()||!audioSame(row,*k->second))return false;}
   return true;
  }
  if(!audioSame(x,y))return false;
 }
 return true;
}
static bool nonTargetSame(const Graph&a,const Graph&b,uintptr_t target){if(!nodesSame(a,b))return false;
 if(!target){if(!sameAudioInventory(a,b))return false;}else{std::unordered_map<uintptr_t,const Audio*>audioAt;audioAt.reserve(b.audio.size());for(auto&y:b.audio)audioAt.emplace(y.id,&y);for(auto&x:a.audio)if(x.id!=target){auto k=audioAt.find(x.id);if(k==audioAt.end()||!audioSame(x,*k->second))return false;}}std::unordered_map<uintptr_t,size_t>midiAt;midiAt.reserve(b.midi.size());for(size_t i=0;i<b.midi.size();++i)midiAt.emplace(b.midi[i].id,i);for(auto&x:a.midi){auto k=midiAt.find(x.id);if(k==midiAt.end())return false;auto z=b.midi.begin()+(ptrdiff_t)k->second;if(!x.frame!=!z->frame||(x.frame&&!normalLeftFramesEqual(*x.frame,*z->frame)))return false;}return true;}
static bool same(const Graph&a,const Graph&b){if(!nonTargetSame(a,b,0))return false;return true;}
// Build 51 (live build 49, crossfaded split): the same whole-frame comparison with Audio payloads compared by CONTENT
// (audio_event_payload::payloadSameContent: fade/crossfade object addresses not compared, their values are). Used only
// where Cubase itself re-creates those objects: after the host Undo/Redo of the bridge's OWN verified History entry,
// and for the split's peer events when the source is crossfade-linked. Node identities, parents, every event id,
// geometry and MIDI content stay exact.
static bool metadataSameContent(const Audio&a,const Audio&b){return a.complete&&b.complete&&a.id==b.id&&!wcscmp(a.name,b.name)&&audio_event_payload::payloadSameContent(a.payload,b.payload)&&a.sampleRate==b.sampleRate&&a.rateFn==b.rateFn&&a.sourceVtable==b.sourceVtable&&a.independentRate==b.independentRate&&audio_context_probe::dsame(a.durationDescriptor,b.durationDescriptor)&&a.context.parentOwner==b.context.parentOwner&&a.context.ownOwner==b.context.ownOwner&&audio_context_probe::csame(a.context.parent,b.context.parent)&&audio_context_probe::dsame(a.context.own.legacy.descriptor58,b.context.own.legacy.descriptor58)&&audio_context_probe::dsame(a.context.own.origin.descriptor88,b.context.own.origin.descriptor88);}
static bool audioSameContent(const Audio&a,const Audio&b){return metadataSameContent(a,b)&&audio_event_payload::sameContent(a.payload,b.payload)&&audio_context_probe::same(a.context,b.context)&&audio_event_payload::bitsEqual(a.formalEnd,b.formalEnd);}
static bool sameContent(const Graph&a,const Graph&b){if(!nodesSame(a,b))return false;std::unordered_map<uintptr_t,const Audio*>audioAt;audioAt.reserve(b.audio.size());for(auto&y:b.audio)audioAt.emplace(y.id,&y);for(auto&x:a.audio){auto k=audioAt.find(x.id);if(k==audioAt.end()||!audioSameContent(x,*k->second))return false;}std::unordered_map<uintptr_t,size_t>midiAt;midiAt.reserve(b.midi.size());for(size_t i=0;i<b.midi.size();++i)midiAt.emplace(b.midi[i].id,i);for(auto&x:a.midi){auto k=midiAt.find(x.id);if(k==midiAt.end())return false;auto z=b.midi.begin()+(ptrdiff_t)k->second;if(!x.frame!=!z->frame||(x.frame&&!normalLeftFramesEqual(*x.frame,*z->frame)))return false;}return true;}
static bool anyCrossfadeLinked(const Graph&g){for(auto&a:g.audio)if(audio_event_payload::crossfadeLinked(a.payload))return true;return false;}
// Build 47 (equal start): an event moved or trimmed exactly onto the start of ANOTHER event on the same parent track is
// re-stacked by Cubase, which sets the moved event's start-mode word (payload +0x80) itself -- the same host behaviour
// build 45/46a accepted for duplicate. Accepted only then, and only that word; every other field is still compared
// exactly, and every other event (the one already at that start included) must be unchanged.
static bool equalStartLanding(const Graph&before,const Audio&target,const Audio&after){for(auto&o:before.audio)if(o.id!=target.id&&o.context.parentOwner==after.context.parentOwner&&std::fabs(o.context.parentStart-after.context.parentStart)<=1e-9)return true;return false;}
static bool startModeOnlyDiffers(const Audio&b,const Audio&a){if(b.payload.startMode==a.payload.startMode)return false;Audio c=b;c.payload.startMode=a.payload.startMode;return metadataSame(c,a);}
// Build 49: the layer of an Audio event among the events of its own container (same context owner = same track
// event list). Higher priority = front (Move to Front = MaxPrio+1). front_among_overlapping: no overlapping event of
// the container has a higher or equal priority. Audibility of the front event where events overlap is the documented
// Cubase behaviour, not re-measured here.
struct Layer{bool known=false;int priority=0;unsigned overlapping=0,rank=0,sameStart=0,equalPriority=0;bool front=false,frontAtStart=false,containerTop=false,containerBottom=false;};
static int layerPriority(const Audio&a){return (int)a.payload.startMode;}
// R74 (build 50): one index per listing instead of a scan of the whole graph per row (O(n^2) at 100,000 events).
// Events are bucketed ONCE by container (context.parentOwner), each bucket sorted by start. Per row: the candidates
// are the events whose start lies in [start - longest, end) of the bucket (lower_bound), plus the few events longer
// than 8x the bucket's median length, which are kept apart so that one very long event does not widen every
// window. Every candidate then goes through EXACTLY the original overlap / rank / same-start / cover tests, so the
// answer is the one the build-49 scan gave (the test compares the two on random graphs). track_top / track_bottom
// come from the bucket's max/min priority with their counts and the runner-up, minus the row itself.
// Worst case: when most events of one track overlap one another the window still holds them all; such a track has
// no fast answer under this definition (every pair overlaps).
struct LayerIndex{
 const Graph*g=nullptr;const Audio*data=nullptr;size_t n=0;
 std::unordered_map<uintptr_t,size_t>byId;   // first row of each id, as find()
 struct Bucket{std::vector<size_t>byStart,longRows;double window=0;int max=INT_MIN,max2=INT_MIN,min=INT_MAX,min2=INT_MAX;unsigned maxN=0,minN=0;};
 std::unordered_map<uintptr_t,Bucket>buckets;
 explicit LayerIndex(const Graph&graph):g(&graph),data(graph.audio.data()),n(graph.audio.size()){
  byId.reserve(n*2+1);std::unordered_map<uintptr_t,std::vector<size_t>>rows;
  for(size_t i=0;i<n;++i){auto&o=graph.audio[i];byId.emplace(o.id,i);if(o.complete)rows[o.context.parentOwner].push_back(i);}
  for(auto&kv:rows){auto&b=buckets[kv.first];auto&v=kv.second;std::vector<double>len;len.reserve(v.size());
   for(size_t i:v){auto&o=graph.audio[i];const double d=o.formalEnd-o.context.parentStart;len.push_back(std::isfinite(d)&&d>0?d:0);const int p=layerPriority(o);
    if(p>b.max){b.max2=b.max;b.max=p;b.maxN=1;}else if(p==b.max)++b.maxN;else if(p>b.max2)b.max2=p;
    if(p<b.min){b.min2=b.min;b.min=p;b.minN=1;}else if(p==b.min)++b.minN;else if(p<b.min2)b.min2=p;}
   std::vector<double>sorted(len);std::nth_element(sorted.begin(),sorted.begin()+sorted.size()/2,sorted.end());const double cut=sorted[sorted.size()/2]*8;
   for(size_t k=0;k<v.size();++k){auto&o=graph.audio[v[k]];const bool finite=std::isfinite(o.context.parentStart)&&std::isfinite(o.formalEnd);
    if(!finite||len[k]>cut)b.longRows.push_back(v[k]);else{b.byStart.push_back(v[k]);if(len[k]>b.window)b.window=len[k];}}
   std::sort(b.byStart.begin(),b.byStart.end(),[&](size_t x,size_t y){return graph.audio[x].context.parentStart<graph.audio[y].context.parentStart;});}
 }
 bool fresh(const Graph&graph)const{return g==&graph&&data==graph.audio.data()&&n==graph.audio.size();}
 const Audio*find(uintptr_t id)const{auto it=byId.find(id);return it==byId.end()?nullptr:&g->audio[it->second];}
};
static Layer layerOf(const LayerIndex&x,const Audio&a){Layer L;if(!a.complete)return L;L.known=true;L.priority=layerPriority(a);L.containerTop=L.containerBottom=true;bool coveredHigher=false;
 auto bi=x.buckets.find(a.context.parentOwner);if(bi==x.buckets.end())return L.front=L.frontAtStart=true,L;auto&b=bi->second;const auto&all=x.g->audio;
 const Audio*self=x.find(a.id);if(self&&!(self->complete&&self->context.parentOwner==a.context.parentOwner))self=nullptr;const int sp=self?layerPriority(*self):0;
 // others = bucket minus the row with a's id (the scan skipped it)
 const int maxO=self&&sp==b.max&&b.maxN==1?b.max2:b.max,minO=self&&sp==b.min&&b.minN==1?b.min2:b.min;const bool anyOther=b.byStart.size()+b.longRows.size()>(self?1u:0u);
 if(anyOther){if(maxO>=L.priority)L.containerTop=false;if(minO<=L.priority)L.containerBottom=false;}
 auto test=[&](const Audio&o){if(o.id==a.id)return;const int p=layerPriority(o);
  if(!(o.context.parentStart<a.formalEnd&&a.context.parentStart<o.formalEnd))return;++L.overlapping;if(p>L.priority)++L.rank;if(p==L.priority)++L.equalPriority;if(std::fabs(o.context.parentStart-a.context.parentStart)<=1e-9)++L.sameStart;
  if(o.context.parentStart<=a.context.parentStart&&a.context.parentStart<o.formalEnd&&p>=L.priority)coveredHigher=true;};
 if(std::isfinite(a.context.parentStart)&&std::isfinite(a.formalEnd)){
  const double lo=a.context.parentStart-b.window-(std::fabs(a.context.parentStart)+b.window)*1e-12-1e-12;
  auto it=std::lower_bound(b.byStart.begin(),b.byStart.end(),lo,[&](size_t i,double v){return all[i].context.parentStart<v;});
  for(;it!=b.byStart.end()&&all[*it].context.parentStart<a.formalEnd;++it)test(all[*it]);
 }else for(size_t i:b.byStart)test(all[i]);
 for(size_t i:b.longRows)test(all[i]);
 L.front=L.rank==0&&L.equalPriority==0;L.frontAtStart=!coveredHigher;return L;}
// The build-49 definition, kept as the reference the test compares the index against (and used by nothing else).
static Layer layerOfScan(const Graph&g,const Audio&a){Layer L;if(!a.complete)return L;L.known=true;L.priority=layerPriority(a);L.containerTop=L.containerBottom=true;bool coveredHigher=false;
 for(auto&o:g.audio){if(o.id==a.id||!o.complete||o.context.parentOwner!=a.context.parentOwner)continue;const int p=layerPriority(o);if(p>=L.priority)L.containerTop=false;if(p<=L.priority)L.containerBottom=false;
  if(!(o.context.parentStart<a.formalEnd&&a.context.parentStart<o.formalEnd))continue;++L.overlapping;if(p>L.priority)++L.rank;if(p==L.priority)++L.equalPriority;if(std::fabs(o.context.parentStart-a.context.parentStart)<=1e-9)++L.sameStart;
  if(o.context.parentStart<=a.context.parentStart&&a.context.parentStart<o.formalEnd&&p>=L.priority)coveredHigher=true;}
 L.front=L.rank==0&&L.equalPriority==0;L.frontAtStart=!coveredHigher;return L;}
// emitAudio reports the layer among the events of the graph the caller publishes here (one scope per reply). The
// scope builds the index once; layerOf(graph,row) uses it while it is fresh for that graph, else builds one.
static const Graph* layerGraph=nullptr;static const LayerIndex* layerIndex=nullptr;
struct LayerGraphScope{const Graph*old;const LayerIndex*oldIndex;std::unique_ptr<LayerIndex>own;
 explicit LayerGraphScope(const Graph*g):old(layerGraph),oldIndex(layerIndex){if(g)own.reset(new LayerIndex(*g));layerGraph=g;layerIndex=own.get();}
 ~LayerGraphScope(){layerGraph=old;layerIndex=oldIndex;}LayerGraphScope(const LayerGraphScope&)=delete;LayerGraphScope&operator=(const LayerGraphScope&)=delete;};
static Layer layerOf(const Graph&g,const Audio&a){if(layerIndex&&layerIndex->fresh(g))return layerOf(*layerIndex,a);LayerIndex x(g);return layerOf(x,a);}
static void emitLayer(FILE*f,const Audio&a){fprintf(f,"{\"priority\":%d,\"host_concept\":\"event_priority_Move_to_Front_Back\",\"payload_offset\":\"0x80\",\"higher_is_front\":true,\"audible\":\"front_only\",\"audible_source\":\"Cubase manual: overlapping Audio events on one track play only the front one\",",layerPriority(a));
 const Graph*g=layerGraph;if(g&&layerIndex&&layerIndex->fresh(*g)&&layerIndex->find(a.id)){auto L=layerOf(*layerIndex,a);fprintf(f,"\"overlapping_events_same_track\":%u,\"rank_among_overlapping\":%u,\"equal_priority_overlaps\":%u,\"same_start_events\":%u,\"front_among_overlapping\":%s,\"front_at_own_start\":%s,\"track_top\":%s,\"track_bottom\":%s}",
  L.overlapping,L.rank,L.equalPriority,L.sameStart,L.front?"true":"false",L.frontAtStart?"true":"false",L.containerTop?"true":"false",L.containerBottom?"true":"false");}
 else fputs("\"overlapping_events_same_track\":null,\"rank_among_overlapping\":null,\"front_among_overlapping\":null}",f);}
struct EffectNote{bool startModeSetByHost=false;uint32_t before=0,after=0;bool layerKnown=false,frontAfter=false;unsigned rankAfter=0,overlappingAfter=0;};
static EffectNote lastEffectNote;
static void noteLayer(const Graph&after,const Audio&a){auto L=layerOf(after,a);lastEffectNote.layerKnown=L.known;lastEffectNote.frontAfter=L.front;lastEffectNote.rankAfter=L.rank;lastEffectNote.overlappingAfter=L.overlapping;}
// Build 49: to_front / to_back. Expected after-state: every other event unchanged, the target unchanged except its
// priority, which is the value the host allocator returned and puts it above (below) every other event of its track.
static bool layerEffect(const Graph&after,const Audio&b,const Audio&a,const Plan&plan){if(!plan.layerQueued)return false;Audio c=b;c.payload.startMode=a.payload.startMode;if(!metadataSame(c,a)||layerPriority(a)!=plan.layerPriority)return false;
 noteLayer(after,a);auto L=layerOf(after,a);if(plan.action==Action::ToFront?!L.containerTop:!L.containerBottom)return false;
 return audio_event_payload::bitsEqual(a.payload.nativeStart,b.payload.nativeStart)&&audio_event_payload::bitsEqual(a.payload.rawLength,b.payload.rawLength)&&audio_event_payload::bitsEqual(a.payload.rawOffset,b.payload.rawOffset);}
static bool effect(const Graph&before,const Graph&after,uintptr_t target,const Plan&plan){lastEffectNote=EffectNote{};auto b=find(before,target),a=find(after,target);if(!(b&&a&&plan.available&&nonTargetSame(before,after,target)))return false;if(isLayer(plan.action))return layerEffect(after,*b,*a,plan);bool meta=metadataSame(*b,*a);if(!meta&&equalStartLanding(before,*b,*a)&&startModeOnlyDiffers(*b,*a)){meta=true;lastEffectNote={true,b->payload.startMode,a->payload.startMode};noteLayer(after,*a);}return meta&&audio_event_payload::bitsEqual(a->payload.nativeStart,plan.nativeStart)&&audio_event_payload::bitsEqual(a->payload.rawLength,plan.rawLength)&&audio_event_payload::bitsEqual(a->payload.rawOffset,plan.rawOffset);}
// Build 47 (equal start): resolve the target by IDENTITY. A request path is a transient enumeration position; when two
// events share a start Cubase may re-stack them, so the path can point at the other event. The path is tried first;
// on a mismatch the current path of the same identity is taken from a fresh complete graph and resolved again (the
// resolved event must still be that identity). relocated = the request path was stale.
static bool resolveByIdentity(BridgeUnknown*p,const audio_context_probe::Request&scope,uintptr_t event,const Graph&g,audio_context_probe::Target&t,bool&relocated){
 relocated=false;
 if(audio_context_probe::resolve(p,scope,t)&&(uintptr_t)t.event==event)return true;
 auto a=find(g,event);if(!a||a->path==scope.path)return false;
 if(t.event)t.event->release();if(t.own)t.own->release();if(t.parent)t.parent->release();t.event=t.own=t.parent=nullptr;
 audio_context_probe::Request moved{scope.pid,scope.root,a->path};
 if(!audio_context_probe::resolve(p,moved,t)||(uintptr_t)t.event!=event)return false;
 relocated=true;return true;
}
}
