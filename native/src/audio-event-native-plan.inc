// Include after audio-context-probe.inc/normal-left and duration descriptor helpers.
#include "audio-event-payload.hpp"
#include "audio-event-geometry-pins.hpp"
#include "audio-effective-duration-native.hpp"
#include "audio-dynamic-trim-policy.hpp"
#include "audio-extend-policy.hpp"
#include "part-layer.hpp"
namespace audio_event_geometry {
enum class Action{Move,TrimLeft,TrimRight,ToFront,ToBack};   // build 49: ToFront/ToBack = event priority (layer)
struct Plan {
 bool available=false;Action action=Action::Move;const char*error="not_planned";
 // Deploy 25: outward Normal Sizing (extend_left / extend_right) uses the same Trim constructors.
 bool outward=false;int64_t clipFrames=0;audio_extend_policy::Reach reach;
 double requested=0,canonical=0,parentNativeTarget=0,beforeFormalStart=0,beforeFormalEnd=0;
 double nativeStart=0,rawLength=0,rawOffset=0,beforeNativeStart=0,beforeLength=0,beforeOffset=0;
 float sourceSampleRate=0;TimeRawDescriptor durationDescriptor{};audio_effective_duration::RateBinding independentRate;
 uintptr_t target=0,owner=0,source=0,sourceRateFunction=0;unsigned flags=0;audio_event_payload::Snapshot payload;
 // build 49: layer actions -- the priority the host allocator returned at queue time (queue takes the plan const).
 mutable int layerPriority=0;mutable bool layerQueued=false;uintptr_t layerOwnerVt=0;
 // R73 (build 50): the container class verified before any host priority call; queue's own refusal reason.
 char layerOwnerClass[48]{};mutable const char*layerError=nullptr;
};
static bool read(void*,uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);}
// Build 49 preserves host layering when events start simultaneously.
// Static (Cubase 15 exe, read-only): the layer is the event PRIORITY. Edit > Move to Front / Move to Back build one
// MPriorityCommand (ctor 0x3173460: +0x28 event, +0x30 container, +0x38 priority; vt 0x61d2a40) per event with
// priority = container MaxPrio+1 (0x318d700) / MinPrio-1 (0x318d850) -- attribute keys "MaxPrio"/"MinPrio" -- and
// execute (0x3173580) = event->vt[0x190](priority), container->vt[0xf8](event,1) (re-sort), notify; undo swaps back.
// Audio event primary: priority at +0x80 (vt 0x5f968e8 slots 0x188 get / 0x190 set) -- the word builds 45-48 called
// "start-mode". MIDI Part primary: +0x70 (vt 0x5f3f960, same slots). The container handed to the command is what the
// MEditContext getter slot 0xd0 returns (0x1b72c50 = mov rax,[rcx+30]): exactly context.owner_id, the owner the
// Audio Move command already receives.
static bool isLayer(Action a){return a==Action::ToFront||a==Action::ToBack;}
namespace layer_native{
static bool bytesAt(const unsigned char*h,size_t rva,const char*hex){const size_t n=compat_pins::length(hex);if(!readableNative(h+rva,n))return false;
 auto nib=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};if (!n || compat_pins::compare(h+rva, hex, n)) return false;return true;}
static bool slotIs(const unsigned char*h,size_t vt,size_t off,size_t fn){uintptr_t s=0;return nativeWindowContextRead((uintptr_t)h+vt+off,&s,8)&&s==(uintptr_t)h+fn;}
// Whole-function byte pins (the two allocators share their first 16 bytes; inc vs dec is inside).
static bool profile(const unsigned char*h){
 return bytesAt(h,0x3173460,::compat_pins::tokens.k1398)&&bytesAt(h,0x318d700,::compat_pins::tokens.k1399)&&bytesAt(h,0x318d850,::compat_pins::tokens.k1400)&&bytesAt(h,0x3173580,::compat_pins::tokens.k1401)
  &&bytesAt(h,0x1e29190,::compat_pins::tokens.k1402)&&bytesAt(h,0x1e291a0,::compat_pins::tokens.k1403)&&bytesAt(h,0x1b72c50,::compat_pins::tokens.k1404)
  &&slotIs(h,0x61d2a40,0xc8,0x3173580)&&slotIs(h,0x5f968e8,0x188,0x1e29190)&&slotIs(h,0x5f968e8,0x190,0x1e291a0)&&slotIs(h,0x61d4d78,0xd0,0x1b72c50);}
// R73 (build 50): the priority allocators 0x318d700/0x318d850 read [owner+0x50] and the attribute list at owner+0x10
// and MPriorityCommand::execute calls owner->vt[0xf8] (re-sort) and vt[0x50]. They are called ONLY on an owner whose
// vtable is one of the two known event containers (static, Cubase 15 exe, slot 6 = class name): MAudioPart 0x5fa2058
// (Audio events) and MPartNode 0x61d82b0 (Parts on a track), AND whose vtable carries the MDataNode-family slots the
// command uses (0x50 = 0x318d370, 0xf8 = 0x318cb10, 0x100 = 0x318d0d0, 0x108 = 0x318d0e0). Anything else is refused
// with event_priority_container_unrecognized and its vtable rva + class name -- no host call is made on it.
static bool readNative(uintptr_t a,void*o,size_t n){return nativeWindowContextRead(a,o,n);}
static bool knownContainer(const unsigned char*h,uintptr_t vt){return part_layer::knownContainer(readNative,(uintptr_t)h,vt);}
static void containerClass(const unsigned char*h,uintptr_t vt,char*out,size_t n){part_layer::containerClass(readNative,(uintptr_t)h,vt,out,n);}
}
static Plan layerPlan(Action action,BridgeUnknown*event,BridgeUnknown*parent,const unsigned char*h,double requested){
 Plan r;r.action=action;r.requested=r.canonical=requested;if(!event||!parent||!audioGeometryBinary(h)){r.error="typed_Audio_native_profile_and_boundary_required";return r;}
 if(!layer_native::profile(h)){r.error="unsupported_Cubase_binary_for_event_priority_command";return r;}
 r.payload=audio_event_payload::capture(read,nullptr,(uintptr_t)event,(uintptr_t)h);if(!r.payload.complete){r.error=r.payload.error;return r;}
 auto primary=normalLeftPrimary(event,h),pc=normalLeftPrimary(parent,h);auto done=[&](){if(pc)pc->release();if(primary)primary->release();};
 auto context=probeMidiTimeContext(parent,h);if(!primary||!pc||(uintptr_t)primary!=r.payload.primary||context.error||(uintptr_t)pc!=context.primary_id){r.error="fresh_Audio_parent_and_concrete_primary_required";done();return r;}
 using Locked=bool(*)(void*);if(!midiCensusCallable(midiCensusImage(),primary,90,nullptr)||slot<Locked>(primary,90)(primary)){r.error="Audio_native_editability_lock_guard_rejected";done();return r;}
 r.target=r.payload.primary;r.owner=context.owner_id;r.flags=1;
 r.beforeNativeStart=r.nativeStart=r.payload.nativeStart;r.beforeLength=r.rawLength=r.payload.rawLength;r.beforeOffset=r.rawOffset=r.payload.rawOffset;
 unsigned char probe[0x58]{};if(!r.owner||!nativeWindowContextRead(r.owner,probe,sizeof(probe))){r.error="event_priority_container_unreadable";done();return r;}memcpy(&r.layerOwnerVt,probe,8);
 layer_native::containerClass(h,r.layerOwnerVt,r.layerOwnerClass,sizeof(r.layerOwnerClass));
 if(!layer_native::knownContainer(h,r.layerOwnerVt)){r.error="event_priority_container_unrecognized";done();return r;}
 if(bridge_edit::fault().any){r.error="event_priority_refused_bridge_tainted";done();return r;}
 auto after=audio_event_payload::capture(read,nullptr,(uintptr_t)event,(uintptr_t)h);
 if(!audio_event_payload::same(r.payload,after)){r.error="Audio_readonly_plan_changed_payload";done();return r;}
 r.available=true;r.error=nullptr;done();return r;
}
static Plan plan(Action action,BridgeUnknown*event,BridgeUnknown*parent,const unsigned char*h,double requested,bool outward=false){
 if(isLayer(action))return layerPlan(action,event,parent,h,requested);
 Plan r;r.action=action;r.requested=requested;r.outward=outward&&action!=Action::Move;if(outward&&action==Action::Move){r.error="extend_requires_trim_side";return r;}if(!event||!parent||!std::isfinite(requested)||requested<0||!audioGeometryBinary(h)){r.error="typed_Audio_native_profile_and_boundary_required";return r;}
 r.payload=audio_event_payload::capture(read,nullptr,(uintptr_t)event,(uintptr_t)h);if(!r.payload.complete){r.error=r.payload.error;return r;}
 auto primary=normalLeftPrimary(event,h),pc=normalLeftPrimary(parent,h);auto done=[&](){if(pc)pc->release();if(primary)primary->release();};
 auto context=probeMidiTimeContext(parent,h);if(!primary||!pc||(uintptr_t)primary!=r.payload.primary||context.error||(uintptr_t)pc!=context.primary_id){r.error="fresh_Audio_parent_and_concrete_primary_required";done();return r;}
 using Locked=bool(*)(void*);if(!midiCensusCallable(midiCensusImage(),primary,90,nullptr)||slot<Locked>(primary,90)(primary)){r.error="Audio_native_editability_lock_guard_rejected";done();return r;}
 r.target=r.payload.primary;r.owner=context.owner_id;r.source=r.payload.sourceClip;r.beforeNativeStart=r.payload.nativeStart;r.beforeLength=r.payload.rawLength;r.beforeOffset=r.payload.rawOffset;
 // The original Audio SetSource1e293f0 calls this very float virtual samplerate
 // getter on the Audio source object, and balances this same object's slots1/2.
 uintptr_t sourceVt=0,rateFn=0;auto image=midiCensusImage();
 if(!nativeWindowContextRead(r.source,&sourceVt,8)||!nativeWindowContextRead(sourceVt+0x220,&rateFn,8)||!midiCensusCallable(image,(BridgeUnknown*)r.source,68,nullptr)){r.error="formal_Audio_source_sample_rate_role_unavailable";done();return r;}
 using Rate=float(*)(void*);r.sourceRateFunction=rateFn;r.sourceSampleRate=((Rate)rateFn)((void*)r.source);
 auto descriptor=readAudioEffectiveDurationDescriptor((uintptr_t)pc,r.target,r.source,h);
 if(!descriptor.available){r.error=descriptor.error?descriptor.error:"Audio_effective_duration_descriptor_unavailable";done();return r;}
 if(!std::isfinite(r.sourceSampleRate)||r.sourceSampleRate<=0||(descriptor.descriptor.kind!=10&&descriptor.descriptor.kind!=0)){r.error="effective_Audio_sample_descriptor_unavailable";done();return r;}
 r.durationDescriptor=descriptor.descriptor;double scale=0;memcpy(&scale,&r.durationDescriptor.payload8,8);
 if(r.outward){
  // Extend only in the plain sample domain (kind 10, 1/rate): raw length/offset are source frames, which is
  // what the clip-length bound below is measured in. Musical/dynamic (kind 0) and independent-rate clips refused.
  if(r.durationDescriptor.kind!=10||scale!=1.0/(double)r.sourceSampleRate){r.error="Audio_extend_requires_plain_sample_domain_source";done();return r;}
  auto readClip=[](uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);};
  if(!audio_extend_policy::clipFramesBinary(readClip,(uintptr_t)h,r.source)||!midiCensusCallable(image,(BridgeUnknown*)r.source,67,nullptr)){r.error="formal_PAudioClip_frame_count_role_unavailable";done();return r;}
  using Frames=int64_t(*)(void*);r.clipFrames=((Frames)((uintptr_t)h+audio_extend_policy::clipFramesFn))((void*)r.source);
  if(!audio_extend_policy::framesUsable(r.clipFrames)){r.error="Audio_clip_frame_count_unavailable";done();return r;}
 }
 if(r.durationDescriptor.kind==10&&scale!=1.0/(double)r.sourceSampleRate){
  if(action!=Action::Move||!descriptor.independentRate.owner){r.error="formal_source_sample_rate_and_duration_descriptor_disagree";done();return r;}
  if(r.sourceSampleRate!=descriptor.sampleRate||rateFn!=descriptor.rateFn||sourceVt!=descriptor.sourceVtable){
   r.error="Audio_independent_effective_duration_or_clip_rate_changed";done();return r;
  }
  r.independentRate=descriptor.independentRate;
 }
 if(r.durationDescriptor.kind==0&&action!=Action::Move){
  TimeRawDescriptor parentDescriptor{};
  if(!nativeWindowContextRead((uintptr_t)pc+0x58,&parentDescriptor,sizeof(parentDescriptor))||!audio_dynamic_trim::sameDomain(r.durationDescriptor,parentDescriptor)){
   r.error="Audio_dynamic_Trim_requires_original_equal_descriptor_branch";done();return r;
  }
 }
 using Get=double(*)(void*,void*);using Map=double(*)(void*,double);
 r.beforeFormalStart=slot<Get>(event,20)(event,parent);r.beforeFormalEnd=slot<Get>(event,24)(event,parent);
 if(!std::isfinite(r.beforeFormalStart)||!std::isfinite(r.beforeFormalEnd)||r.beforeFormalEnd<=r.beforeFormalStart){r.error="formal_Audio_positive_span_required";done();return r;}
 r.parentNativeTarget=((Map)(h+0x3187110))(pc,requested);r.canonical=((Map)(h+0x3186fe0))(pc,r.parentNativeTarget);
 if(r.outward){
  r.reach=audio_extend_policy::reach(r.beforeFormalStart,r.beforeFormalEnd,{r.beforeNativeStart,r.beforeLength,r.beforeOffset},r.clipFrames);
  // Outward only: right grows past the current end, left moves the start earlier.
  if(!std::isfinite(r.parentNativeTarget)||!std::isfinite(r.canonical)||r.canonical<0||(action==Action::TrimRight?r.canonical<=r.beforeFormalEnd:r.canonical>=r.beforeFormalStart)){r.error="finite_outward_extend_boundary_required";done();return r;}
 }else
 if(!std::isfinite(r.parentNativeTarget)||!std::isfinite(r.canonical)||r.canonical<0||(action!=Action::Move&&(r.canonical<=r.beforeFormalStart||r.canonical>=r.beforeFormalEnd))){r.error="finite_Move_or_inward_Normal_trim_only_no_reveal";done();return r;}
 alignas(16)unsigned char command[0x60]{};uintptr_t vt=0,cmdTarget=0,cmdOwner=0;
 r.nativeStart=r.beforeNativeStart;r.rawLength=r.beforeLength;r.rawOffset=r.beforeOffset;
 if(action==Action::Move){
  using Ctor=void*(*)(void*,void*,void*,double,int,int);using Dtor=void(*)(void*);
  ((Ctor)(h+0x31719f0))(command,(void*)r.target,(void*)r.owner,r.parentNativeTarget,(int)r.payload.startMode,(int)r.payload.endMode);
  uint16_t flags=0;int flag47=0,flag49=0;memcpy(&vt,command,8);memcpy(&flags,command+0x20,2);memcpy(&cmdTarget,command+0x28,8);memcpy(&cmdOwner,command+0x30,8);memcpy(&r.nativeStart,command+0x38,8);memcpy(&flag47,command+0x40,4);memcpy(&flag49,command+0x44,4);((Dtor)(h+0x3171a90))(command);
  r.flags=flags;if(vt!=(uintptr_t)h+0x61d1bd0||flags!=1||cmdTarget!=r.target||cmdOwner!=r.owner||flag47!=(int)r.payload.endMode||flag49!=(int)r.payload.startMode||r.nativeStart!=r.parentNativeTarget){r.error="original_Audio_Move_payload_mismatch";done();return r;}
 }else{
  using Left=void*(*)(void*,void*,void*,double);using Right=void*(*)(void*,void*,void*,double,const double*);using Dtor=void(*)(void*);
  if(action==Action::TrimLeft)((Left)(h+audio_trim_command::leftCtor))(command,(void*)r.target,pc,r.parentNativeTarget);
  else ((Right)(h+audio_trim_command::rightCtor))(command,(void*)r.target,pc,r.parentNativeTarget,nullptr);
  uint16_t flags=0;memcpy(&vt,command,8);memcpy(&flags,command+0x20,2);memcpy(&cmdTarget,command+0x50,8);memcpy(&cmdOwner,command+0x58,8);
  memcpy(&r.rawLength,command+0x30,8);if(action==Action::TrimLeft){memcpy(&r.nativeStart,command+0x28,8);memcpy(&r.rawOffset,command+0x38,8);}
  ((Dtor)(h+(action==Action::TrimLeft?audio_trim_command::leftDtor:audio_trim_command::rightDtor)))(command);r.flags=flags;
  // Build 53 (zero-effect classification): a trim to the edge the event already has builds a payload equal to the
  // current one; it was refused with the generic ..._trim_payload_not_positive_inward/outward code. It now answers the
  // same distinct pre-write code as a Move onto its own start: no_change_requested (nothing queued, nothing submitted).
  if(vt==(uintptr_t)h+(action==Action::TrimLeft?audio_trim_command::leftVT:audio_trim_command::rightVT)&&cmdTarget==r.target&&cmdOwner==r.owner&&std::isfinite(r.rawLength)&&r.rawLength==r.beforeLength&&(action!=Action::TrimLeft||r.nativeStart==r.beforeNativeStart)){r.error="no_change_requested";done();return r;}
  if(vt!=(uintptr_t)h+(action==Action::TrimLeft?audio_trim_command::leftVT:audio_trim_command::rightVT)||cmdTarget!=r.target||cmdOwner!=r.owner||flags!=(action==Action::TrimLeft?15:5)||!std::isfinite(r.nativeStart)||!std::isfinite(r.rawLength)||r.rawLength<=0||(r.outward?r.rawLength<=r.beforeLength:r.rawLength>=r.beforeLength)||!std::isfinite(r.rawOffset)){r.error=r.outward?"original_Audio_Normal_trim_payload_not_positive_outward":"original_Audio_Normal_trim_payload_not_positive_inward";done();return r;}
  // Deploy 25: the constructor does not clamp to the clip (see audio-extend-policy.hpp); the bridge does.
  if(r.outward&&!audio_extend_policy::outward(action==Action::TrimLeft,{r.beforeNativeStart,r.beforeLength,r.beforeOffset},{r.nativeStart,r.rawLength,r.rawOffset},r.clipFrames)){r.error="Audio_extend_beyond_clip_bounds";done();return r;}
 }
 if(r.durationDescriptor.kind==0&&action!=Action::Move&&!audio_dynamic_trim::constructorPayload(action==Action::TrimLeft,r.beforeNativeStart,r.beforeLength,r.beforeOffset,r.parentNativeTarget,r.nativeStart,r.rawLength,r.rawOffset)){
  r.error="original_dynamic_Audio_Trim_payload_not_equal_descriptor_semantics";done();return r;
 }
 if(action==Action::Move&&r.nativeStart==r.beforeNativeStart){r.error="no_change_requested";done();return r;}
 auto after=audio_event_payload::capture(read,nullptr,(uintptr_t)event,(uintptr_t)h);
 if(!audio_event_payload::same(r.payload,after)){r.error="Audio_readonly_plan_changed_payload";done();return r;}
 r.available=true;r.error=nullptr;done();return r;
}
}
