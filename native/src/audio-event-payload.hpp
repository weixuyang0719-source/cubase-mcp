#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <type_traits>
#include "cc_curve_shape.hpp"
#include "note-expression-attributes.hpp"
#include "audio-event-string.hpp"
#include "p0_audio_event_fades_core.hpp"
#include "p0_audio_event_crossfade_core.hpp"
// This raw payload reader assigns no sample/time units; the future caller must
// bind the effective duration/offset descriptor and formal source sample-rate.
// Audio concrete offsets are verified from the Audio primary getter/setter and
// copy ctor, not inherited from the different MMidiPartEvent storage layout.
namespace audio_event_payload {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Fade {uintptr_t id=0,vt=0,curve[2]{};uint64_t raw=0;CcCurveShape shape[2];p0_audio_event_fades::Linear linear[2];bool complete=false;const char*error=nullptr;};
struct Snapshot {
 uintptr_t primary=0,vt=0,sourceClip=0,auxiliaryModel=0,attributes=0;
 uint32_t flags=0,gainBits=0,startMode=0,endMode=0;uint16_t audioFlags=0;uint8_t rawByteA0=0;
 double nativeStart=0,rawLength=0,rawOffset=0,snap=0;Fade fades[2];
 note_native_attributes::Snapshot attributeFrame;audio_event_string::Snapshot ownText;
 bool complete=false;const char*error="not_read";
};
template<class T>static bool field(Read read,void*ctx,uintptr_t p,size_t off,T&out){return p&&p<=UINTPTR_MAX-off&&read&&read(ctx,p+off,&out,sizeof(out));}
static Fade fade(Read read,void*ctx,uintptr_t p,uintptr_t image,bool out){Fade f;f.id=p;if(!p){f.complete=true;return f;}
 //1e28500 native copy ctor distinguishes concrete FadeIn and FadeOut wrappers;
 //1f3b250 copies two retained curve objects and the raw64 payload at+20.
 if(!field(read,ctx,p,0,f.vt)||f.vt!=image+(out?0x5f96f10:0x5f96e30)||!field(read,ctx,p,0x10,f.curve[0])||!field(read,ctx,p,0x18,f.curve[1])||!field(read,ctx,p,0x20,f.raw)){f.error="unassessed_Audio_fade_wrapper";return f;}
 // A stock empty wrapper with no saved curve is an inactive fade.
 // The native curve command leaves that wrapper after clearing the curve.
 if(!f.curve[0]&&!f.curve[1]&&f.raw==p0_audio_event_fades::idleWrapperCoefficient){
  f=Fade{};f.complete=true;return f;
 }
 for(int i=0;i<2;++i)if(f.curve[i]){
  f.linear[i]=p0_audio_event_fades::captureLinear(read,ctx,f.curve[i],image);
  if(!f.linear[i].available){
   f.shape[i]=ccReadCurveShape(ctx,read,f.curve[i],image);
   if(!f.shape[i].available){f.error="unassessed_Audio_fade_inner_curve";return f;}
  }
 }
 f.complete=true;return f;
}
static Snapshot capture(Read read,void*ctx,uintptr_t generic,uintptr_t image){Snapshot s;if(generic<0x20||!image){s.error="explicit_Audio_identity_required";return s;}s.primary=generic-0x20;uintptr_t gv=0;
 bool known=field(read,ctx,generic,0,gv)&&gv==image+0x5f96c88&&field(read,ctx,s.primary,0,s.vt)&&s.vt==image+0x5f968e8&&field(read,ctx,s.primary,0x28,s.attributes)&&field(read,ctx,s.primary,0x30,s.flags)&&field(read,ctx,s.primary,0x48,s.sourceClip)&&field(read,ctx,s.primary,0x50,s.auxiliaryModel)&&field(read,ctx,s.primary,0x58,s.gainBits)&&field(read,ctx,s.primary,0x60,s.nativeStart)&&field(read,ctx,s.primary,0x68,s.rawLength)&&field(read,ctx,s.primary,0x70,s.rawOffset)&&field(read,ctx,s.primary,0x78,s.snap)&&field(read,ctx,s.primary,0x80,s.startMode)&&field(read,ctx,s.primary,0x84,s.endMode)&&field(read,ctx,s.primary,0x88,s.audioFlags)&&field(read,ctx,s.primary,0xa0,s.rawByteA0);
 float gain=0;memcpy(&gain,&s.gainBits,4);if(!known||!s.sourceClip||!std::isfinite(gain)||!std::isfinite(s.nativeStart)||!std::isfinite(s.rawLength)||s.rawLength<=0||!std::isfinite(s.rawOffset)||!std::isfinite(s.snap)){s.error="Audio_typed_identity_source_or_finite_scalar_fields_unavailable";return s;}
 for(int i=0;i<2;++i){uintptr_t p=0;if(!field(read,ctx,s.primary,0x90+i*8,p)){s.error="Audio_fade_reference_unreadable";return s;}s.fades[i]=fade(read,ctx,p,image,i!=0);if(!s.fades[i].complete){s.error=s.fades[i].error;return s;}}
 s.ownText=audio_event_string::capture(read,ctx,s.primary+0xa8,image);if(!s.ownText.complete){s.error=s.ownText.error;return s;}
 s.attributeFrame=note_native_attributes::capture(read,ctx,s.attributes,image);p0_audio_event_crossfade::completeLinks(s.attributeFrame,read,ctx,image);if(!s.attributeFrame.valuesComplete){s.error="Audio_native_attributes_not_completely_observed";return s;}
 s.complete=true;s.error=nullptr;return s;
}
template<class T>static bool bitsEqual(const T&a,const T&b){static_assert(std::is_trivially_copyable<T>::value,"raw scalar only");return ! compat_pins::compare(&a,&b,sizeof(T));}
static bool sameShape(const CcCurveShape&a,const CcCurveShape&b){return a.available&&b.available&&a.ownerSize==b.ownerSize&&!strcmp(a.ownerClass,b.ownerClass)&&a.parameterNamesVerified==b.parameterNamesVerified&&a.interpolator==b.interpolator&&a.interpolatorVtable==b.interpolatorVtable&&bitsEqual(a.x,b.x)&&bitsEqual(a.y,b.y)&&bitsEqual(a.w,b.w);}
// Owner refcounts/padding are not curve data. Compare every typed field instead.
static bool sameFade(const Fade&a,const Fade&b){if(!a.complete||!b.complete||a.id!=b.id||a.vt!=b.vt||a.raw!=b.raw)return false;for(int i=0;i<2;++i){if(a.curve[i]!=b.curve[i])return false;if(a.curve[i]){
  if(a.linear[i].available||b.linear[i].available){
   if(!p0_audio_event_fades::sameLinear(a.linear[i],b.linear[i]))return false;
  }else if(!sameShape(a.shape[i],b.shape[i]))return false;
 }}return true;}
static bool sameAttributes(const Snapshot&a,const Snapshot&b){auto&x=a.attributeFrame;auto&y=b.attributeFrame;bool empty=a.complete&&b.complete&&x.enumerated&&y.enumerated&&x.valuesComplete&&y.valuesComplete&&x.count==0&&y.count==0&&x.items.empty()&&y.items.empty();return empty||note_native_attributes::same(x,y);}
static bool payloadSame(const Snapshot&a,const Snapshot&b){return a.complete&&b.complete&&a.primary==b.primary&&a.vt==b.vt&&a.sourceClip==b.sourceClip&&a.auxiliaryModel==b.auxiliaryModel&&a.flags==b.flags&&a.gainBits==b.gainBits&&bitsEqual(a.snap,b.snap)&&a.startMode==b.startMode&&a.endMode==b.endMode&&a.audioFlags==b.audioFlags&&a.rawByteA0==b.rawByteA0&&sameFade(a.fades[0],b.fades[0])&&sameFade(a.fades[1],b.fades[1])&&sameAttributes(a,b)&&audio_event_string::same(a.ownText,b.ownText);}
static bool same(const Snapshot&a,const Snapshot&b){return payloadSame(a,b)&&bitsEqual(a.nativeStart,b.nativeStart)&&bitsEqual(a.rawLength,b.rawLength)&&bitsEqual(a.rawOffset,b.rawOffset);}
// Build 51 (live build 49, crossfaded split): CONTENT equality. Fade objects, curve objects, interpolator objects,
// attribute storage and crossfade link objects may be re-created by Cubase (its Undo of a crossfade change rebuilds
// them). Their addresses are therefore not compared; every value they carry is. A crossfade link item must still be
// present with the same key/type/kind, and must point at a live crossfade object (checked at capture, kind 3).
static bool shapeContentSame(const CcCurveShape&a,const CcCurveShape&b){return a.available&&b.available&&a.ownerSize==b.ownerSize&&!strcmp(a.ownerClass,b.ownerClass)&&a.parameterNamesVerified==b.parameterNamesVerified&&a.interpolatorVtable==b.interpolatorVtable&&bitsEqual(a.x,b.x)&&bitsEqual(a.y,b.y)&&bitsEqual(a.w,b.w);}
static bool fadeContentSame(const Fade&a,const Fade&b){if(!a.complete||!b.complete||a.vt!=b.vt||a.raw!=b.raw||!a.id!=!b.id)return false;for(int i=0;i<2;++i){if(!a.curve[i]!=!b.curve[i])return false;if(a.curve[i]){
  if(a.linear[i].available||b.linear[i].available){if(!p0_audio_event_fades::sameLinear(a.linear[i],b.linear[i]))return false;}
  else if(!shapeContentSame(a.shape[i],b.shape[i]))return false;
 }}return true;}
static bool attributesContentSame(const Snapshot&a,const Snapshot&b){auto&x=a.attributeFrame;auto&y=b.attributeFrame;if(!a.complete||!b.complete||x.enumerated!=y.enumerated||!x.valuesComplete||!y.valuesComplete||x.count!=y.count||x.items.size()!=y.items.size()||(x.count&&x.vt!=y.vt))return false;
 for(size_t i=0;i<x.items.size();++i){auto&u=x.items[i];auto&v=y.items[i];if(u.vt!=v.vt||u.key!=v.key||u.type!=v.type||u.kind!=v.kind||u.header!=v.header||u.complete!=v.complete)return false;/* R88 (build 52): a crossfade link item (key CFNt/CFPv) holds the PARTNER Audio event's primary (vt 0x5f968e8, checked
   at capture); the restore must link the SAME partner, so the partner identity is compared, never only its presence */if(u.kind==3?(!u.raw||!v.raw||u.raw!=v.raw):u.raw!=v.raw)return false;}return true;}
static bool payloadSameContent(const Snapshot&a,const Snapshot&b){return a.complete&&b.complete&&a.primary==b.primary&&a.vt==b.vt&&a.sourceClip==b.sourceClip&&a.auxiliaryModel==b.auxiliaryModel&&a.flags==b.flags&&a.gainBits==b.gainBits&&bitsEqual(a.snap,b.snap)&&a.startMode==b.startMode&&a.endMode==b.endMode&&a.audioFlags==b.audioFlags&&a.rawByteA0==b.rawByteA0&&fadeContentSame(a.fades[0],b.fades[0])&&fadeContentSame(a.fades[1],b.fades[1])&&attributesContentSame(a,b)&&audio_event_string::same(a.ownText,b.ownText);}
static bool sameContent(const Snapshot&a,const Snapshot&b){return payloadSameContent(a,b)&&bitsEqual(a.nativeStart,b.nativeStart)&&bitsEqual(a.rawLength,b.rawLength)&&bitsEqual(a.rawOffset,b.rawOffset);}
static bool crossfadeLinked(const Snapshot&a){for(auto&i:a.attributeFrame.items)if(i.kind==3)return true;return false;}
}
