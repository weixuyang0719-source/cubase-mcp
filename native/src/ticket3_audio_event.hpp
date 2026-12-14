#pragma once
#include "ticket3_audio_owner.hpp"
#include "ticket3_audio_event_pins.hpp"
// Include after audio-event payload and geometry helpers, pool/clip preflight.
// Exact stock 15.0.30.287 roles only. Use normal project-thread sequencing.
// A NEW event is constructed, retaining its exact Clip and temporarily registering
// its native back-reference. No Pool insertion, transfer, Add, or Submit here.
namespace ticket3_audio_event {
using ticket3_audio_owner::Lease;
struct Event {
 Lease generic;
 uintptr_t primary=0, clip=0;
 double formalStart=0, formalDuration=0, rawStart=0, rawLength=0, rawOffset=0;
 bool attempted=false;
};
static bool make(const unsigned char* image, const ticket3_audio_owner::Target& target,
                  BridgeUnknown* clip, double seconds, long long frames, unsigned rate, Event& out) {
 out=Event{};
 if(!image || !profile(image) || !clip || !target.context || !target.owner ||
    !target.trackPrimary || !std::isfinite(seconds) || seconds<0 ||
    frames<=0 || frames>(1LL<<52) || rate<8000 || rate>384000 ||
    !audio_context_probe::secondsContext(target.context.get(),image)) return false;
 const auto base=(uintptr_t)image;
 auto field=[](uintptr_t at, uintptr_t& p){return nativeWindowContextRead(at,&p,sizeof(p));};
 auto exact=[&](uintptr_t o,uintptr_t v){uintptr_t got=0;return o&&field(o,got)&&got==base+v;};
 Lease time(normalLeftPrimary(target.context.get(),image));
 uintptr_t owner=0, track=0;
 if(!time || !audio_context_probe::contextRole(time.get(),image) ||
    !field((uintptr_t)time.get()+0x28,track) || track!=target.trackPrimary ||
    !field((uintptr_t)time.get()+0x30,owner) || owner!=target.owner ||
    !exact((uintptr_t)clip,0x5f97c08) ||
    !exact(base+0x5f97c08+0x218,0x1e3d240) ||
    !exact(base+0x5f97c08+0x220,0x1e3d280) ||
    !exact(base+0x5f968e8+0xd0,0x1e28da0) ||
    !exact(base+0x5f968e8+0xe0,0x1e28dc0) ||
    !exact(base+0x5f968e8+0x10,0x1e306d0) ||
    !exact(base+0x5f96c88+0x10,0x1e306d8) ||
    !exact(base+0x5f96c88+0xa0,0x31a8d80) ||
    !exact(base+0x5f96c88+0xb0,0x31a9020)) return false;
 using ClipFrames=long long(*)(void*);
 using ClipRate=float(*)(void*);
 if(((ClipFrames)(base+0x1e3d240))(clip)!=frames ||
    ((ClipRate)(base+0x1e3d280))(clip)!=(float)rate) return false;
 using Map=double(*)(void*,double);
 const auto nativeStart=((Map)(base+0x3187110))(time.get(),seconds);
 const auto canonical=((Map)(base+0x3186fe0))(time.get(),nativeStart);
 const double duration=(double)frames/(double)rate;
 // Reject time rounding beyond 1/100 of a source sample. Grid and selection
 // are not consulted; a narrower resolvable clock simply refuses this operation.
 const double epsilon=0.01/(double)rate;
 if(!std::isfinite(nativeStart) || !std::isfinite(canonical) ||
    std::fabs(canonical-seconds)>epsilon || !std::isfinite(seconds+duration)) return false;
 using Allocate=void*(*)(size_t);
 using Construct=BridgeUnknown*(*)(void*,void*);
 void* storage=((Allocate)(base+0x4ccb324))(0x140);
 if(!storage) return false;
 out.attempted=true;
 Lease event(((Construct)(base+0x1e28190))(storage,clip));
 if(!event || event.get()!=storage || !exact((uintptr_t)event.get(),0x5f968e8)) return false;
 BridgeUnknown* generic=nullptr;
 const auto status=event->query(genericEventID,(void**)&generic);
 Lease genericLease(generic);
 if(status!=OK || !genericLease || (uintptr_t)generic!=(uintptr_t)event.get()+0x20 ||
    !exact((uintptr_t)generic,0x5f96c88)) return false;
 using Set=void(*)(void*,double);
 ((Set)(base+0x1e28da0))(event.get(),nativeStart);
 using Length=double(*)(void*,void*,double);
 const auto nativeLength=((Length)(base+0x3187c10))(time.get(),event.get(),duration);
 if(!std::isfinite(nativeLength) || nativeLength<=0) return false;
 ((Set)(base+0x1e28dc0))(event.get(),nativeLength);
 const auto snapshot=audio_event_payload::capture(audio_event_geometry::read,nullptr,(uintptr_t)generic,base);
 if(!snapshot.complete || snapshot.primary!=(uintptr_t)event.get() ||
    snapshot.sourceClip!=(uintptr_t)clip || snapshot.nativeStart!=nativeStart ||
    snapshot.rawLength!=nativeLength || snapshot.rawOffset!=0) return false;
 using Formal=double(*)(void*,void*);
 const auto actualStart=slot<Formal>(generic,20)(generic,target.context.get());
 const auto actualDuration=slot<Formal>(generic,22)(generic,target.context.get());
 if(!std::isfinite(actualStart) || !std::isfinite(actualDuration) ||
    std::fabs(actualStart-seconds)>epsilon || std::fabs(actualDuration-duration)>epsilon) return false;
 out.primary=snapshot.primary;out.clip=snapshot.sourceClip;
 out.formalStart=actualStart;out.formalDuration=actualDuration;out.rawStart=nativeStart;
 out.rawLength=nativeLength;out.rawOffset=snapshot.rawOffset;out.generic=std::move(genericLease);
 return true;
}
}
