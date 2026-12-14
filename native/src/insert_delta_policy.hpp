#pragma once
// Include after production CcEnvelopeSnapshot, raw readers and equality helpers.
#include "cc-derived-duration-policy.hpp"
#include <unordered_map>
#include <vector>
#include <cstring>
struct EpiExpectedEvent{MidiNoteRow row;MidiUnifiedEventExtra extra;CcEnvelopeContent curve;bool hasCurve=false;};
static bool epiExtraPayloadEqual(const MidiUnifiedEventExtra&a,const MidiUnifiedEventExtra&b){
 return a.sysex==b.sysex&&a.kind==b.kind&&a.channel==b.channel&&a.typedWord==b.typedWord&&a.typedNorm==b.typedNorm&&a.releaseNorm==b.releaseNorm&&a.releaseVelocity==b.releaseVelocity&&a.releaseByte==b.releaseByte;
}
static bool epiNewPayloadEqual(const EpiExpectedEvent&e,const MidiNoteRow&r,const MidiUnifiedEventExtra&x,const CcEnvelopeContent*c,bool derivedCCDuration=false){
 const auto&a=e.row;
 if(a.vtableRaw!=r.vtableRaw||a.start!=r.start||((!ccSamePointRole(a,e.extra,r,x)||!derivedCCDuration)&&a.duration!=r.duration)||a.vtableMatchesNoteClass!=r.vtableMatchesNoteClass||a.isController!=r.isController||a.pitch!=r.pitch||a.velocity!=r.velocity||a.velocityNormalized!=r.velocityNormalized||a.controller!=r.controller||a.controllerValue!=r.controllerValue||a.controllerNormalized!=r.controllerNormalized||!epiExtraPayloadEqual(e.extra,x))return false;
 if(e.hasCurve){if(!c||e.curve.kind!=c->kind||(c->kind==1&& compat_pins::compare(e.curve.xyw,c->xyw,sizeof(c->xyw))))return false;}
 return true;
}
// Projection verifies every old event/curve by fresh identity; multiset matching
// permits duplicate requested notes but forbids an extra/missing foreign event.
// Build 50 (live build 46: "above 32 the edit is applied and then rolled back"): no request-count cap. The added
// events are matched to the requested ones through buckets keyed by (start bits, vtable, pitch, controller) -- the
// fields epiNewPayloadEqual compares exactly -- and inside a bucket the lowest unmatched request index wins, which is
// the order the build-46 scan used. O(n) instead of O(n*count); 2,000 inserted events match in well under 1 ms.
static uint64_t epiMatchKey(const MidiNoteRow&r){uint64_t s=0;const double st=r.start==0?0.0:r.start;memcpy(&s,&st,8);   /*+0 and -0 compare equal*/uint64_t k=s*0x9E3779B97F4A7C15ULL;k^=(uint64_t)(uintptr_t)r.vtableRaw+0x7F4A7C159E3779B9ULL+(k<<6)+(k>>2);k^=(uint64_t)(uint32_t)r.pitch*0xC2B2AE3D27D4EB4FULL;k^=(uint64_t)(uint32_t)r.controller*0x165667B19E3779F9ULL;return k;}
template<class Frame> static bool epiInsertionDelta(const Frame&before,const Frame&after,const EpiExpectedEvent*expected,int count,Frame&projection,uintptr_t*newIds,bool derivedCCDuration=false){
 if(!before.complete||!after.complete||count<1||after.read.count!=before.read.count+count||after.extraCount!=after.read.count||before.partId!=after.partId||before.partStart!=after.partStart||before.partDuration!=after.partDuration)return false;
 int newNotes=0;for(int i=0;i<count;++i)if(expected[i].row.vtableMatchesNoteClass)++newNotes;
 if(!expected||!newIds)return false;
 if(after.read.notes!=before.read.notes+newNotes||after.read.otherChildren!=before.read.otherChildren+count-newNotes)return false;
 projection=before;
 int previousOldIndex=-1;
 for(int i=0;i<before.read.count;++i){const auto*r=midiNoteTimeRow(after.read,before.read.rows[i].eventId);const auto*x=midiUnifiedExtra(after,before.read.rows[i].eventId);if(!r||!x)return false;int index=(int)(r-&after.read.rows[0]);if(index<=previousOldIndex)return false;previousOldIndex=index;projection.read.rows[i]=*r;projection.extra[i]=*x;}
 for(int i=0;i<before.curveCount;++i){auto*c=ccEnvelopeFind(after,before.curves[i].eventId);if(!c)return false;projection.curves[i]=*c;}
 if(!ccNormalizeDerivedDurationProjection(before,projection,derivedCCDuration)||!ccEnvelopeEqual(before,projection))return false;
 std::vector<char>matched(size_t(count),0);int added=0,addedCurves=0;
 std::unordered_map<uint64_t,std::vector<int>>bucket;bucket.reserve(size_t(count)*2);for(int k=0;k<count;++k)bucket[epiMatchKey(expected[k].row)].push_back(k);   // ascending k per bucket
 for(int i=0;i<after.read.count;++i){const auto&r=after.read.rows[i];if(midiNoteTimeRow(before.read,r.eventId))continue;
  const auto*x=midiUnifiedExtra(after,r.eventId);if(!x)return false;auto*c=ccEnvelopeFind(after,r.eventId);int found=-1;
  auto b=bucket.find(epiMatchKey(r));if(b!=bucket.end())for(int k:b->second)if(!matched[size_t(k)]&&epiNewPayloadEqual(expected[k],r,*x,c,derivedCCDuration)){found=k;break;}
  if(found<0)return false;matched[size_t(found)]=1;newIds[found]=r.eventId;++added;if(c)++addedCurves;
 }
 return added==count&&after.curveCount==before.curveCount+addedCurves;
}
