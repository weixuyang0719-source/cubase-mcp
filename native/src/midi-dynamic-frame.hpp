#pragma once
// Complete transaction data; legacy MidiNoteRead remains a bounded POD reader.
#include <vector>
#include <unordered_map>
#include <climits>
#include <new>
#include <stdexcept>
#include <utility>
#include <type_traits>
struct MidiDynamicRead {
 std::vector<MidiNoteRow> rows;
 std::unordered_map<uintptr_t,int> index;
 int count=0,notes=0,otherChildren=0,factoryMatches=0;
 bool truncated=false,timeUnreadable=false;
 uintptr_t firstChildVtable=0,firstOtherVtable=0;
};
struct MidiDynamicFrame {
 MidiDynamicRead read;
 std::vector<MidiUnifiedEventExtra> extra;
 std::vector<CcEnvelopeContent> curves;
 std::unordered_map<uintptr_t,int> curveIndex;
 std::vector<unsigned long long> nativeStarts,nativeNoteLengths;
 unsigned long long nativePart[2]={};
 int extraCount=0,curveCount=0;
 bool complete=false;
 uintptr_t partId=0;
 double partStart=0,partDuration=0;
};
static int midiDynamicIndex(const MidiDynamicRead&r,uintptr_t id){auto i=r.index.find(id);return i==r.index.end()?-1:i->second;}
static const MidiNoteRow*midiNoteTimeRow(const MidiDynamicRead&r,uintptr_t id){int i=midiDynamicIndex(r,id);return i<0?nullptr:&r.rows[i];}
static const MidiUnifiedEventExtra*midiUnifiedExtra(const MidiDynamicFrame&r,uintptr_t id){int i=midiDynamicIndex(r.read,id);return i<0||i>=r.extraCount?nullptr:&r.extra[i];}
static MidiUnifiedEventExtra*midiUnifiedExtra(MidiDynamicFrame&r,uintptr_t id){return const_cast<MidiUnifiedEventExtra*>(midiUnifiedExtra(static_cast<const MidiDynamicFrame&>(r),id));}
static const CcEnvelopeContent*ccEnvelopeFind(const MidiDynamicFrame&r,uintptr_t id){auto i=r.curveIndex.find(id);return i==r.curveIndex.end()?nullptr:&r.curves[i->second];}

// Reader owns the native iterator. True completion requires its End predicate;
// null/failed Next, duplicate IDs and unreadable payloads remain incomplete.
template<class Reader> static bool midiDynamicCollect(Reader&reader,MidiDynamicFrame&out,const char**error)try{
 auto fail=[&](const char*e){out.complete=false;if(error)*error=e;return false;};
 out.complete=false;size_t sysexTotal=0;
 while(!reader.ended()){
  if(out.read.count==INT_MAX)return fail("complete_MIDI_count_unrepresentable");
  MidiNoteRow row{};MidiUnifiedEventExtra extra;CcEnvelopeContent curve;
  bool hasCurve=false;unsigned long long nativeStart=0,nativeLength=0;
  if(!reader.read(out.read,row,extra,curve,hasCurve,nativeStart,nativeLength,error))return false;
  if(!row.eventId||!row.timeRead||!std::isfinite(row.start)||!std::isfinite(row.duration)||
     (row.vtableMatchesNoteClass&&!row.valuesRead)||(row.isController&&!row.controllerValuesRead))return fail("complete_MIDI_event_unreadable");
  if(extra.eventId!=row.eventId||(hasCurve&&curve.eventId!=row.eventId))return fail("complete_MIDI_payload_identity_mismatch");
  if(!out.read.index.emplace(row.eventId,out.read.count).second)return fail("unified_duplicate_event_identity");
  if(extra.sysex.size()>1048576-sysexTotal)return fail("complete_SysEx_snapshot_exceeds_one_MiB");
  sysexTotal+=extra.sysex.size();
  out.read.rows.push_back(row);out.extra.push_back(std::move(extra));
  out.nativeStarts.push_back(nativeStart);out.nativeNoteLengths.push_back(nativeLength);
  if(hasCurve){out.curveIndex.emplace(row.eventId,out.curveCount);out.curves.push_back(curve);++out.curveCount;}
  ++out.read.count;++out.extraCount;
 }
 out.complete=true;if(error)*error=nullptr;return true;
}catch(const std::bad_alloc&){out.complete=false;if(error)*error="complete_MIDI_allocation_failed";return false;}
 catch(const std::length_error&){out.complete=false;if(error)*error="complete_MIDI_size_unrepresentable";return false;}

// Same exact fields as midiNoteTimeEqual + midiEventValueEqual + midiUnifiedEqual.
// The template also supports the legacy family endpoint snapshot for its existing scope.
template<class Left,class Right> static bool midiDynamicUnifiedEqual(const Left&a,const Right&b){
 if(!a.complete||!b.complete||a.partId!=b.partId||a.partStart!=b.partStart||a.partDuration!=b.partDuration||
    a.extraCount!=b.extraCount||a.extraCount!=a.read.count||b.extraCount!=b.read.count||
    a.read.count!=b.read.count||a.read.notes!=b.read.notes||a.read.otherChildren!=b.read.otherChildren)return false;
 for(int i=0;i<a.read.count;++i){const auto&r=a.read.rows[i];auto s=midiNoteTimeRow(b.read,r.eventId);
  if(!s||r.vtableRaw!=s->vtableRaw||r.valuesRead!=s->valuesRead||r.vtableMatchesNoteClass!=s->vtableMatchesNoteClass||r.isController!=s->isController||r.controllerValuesRead!=s->controllerValuesRead||r.pitch!=s->pitch||r.velocity!=s->velocity||r.velocityNormalized!=s->velocityNormalized||r.controller!=s->controller||r.controllerValue!=s->controllerValue||r.controllerNormalized!=s->controllerNormalized||r.start!=s->start||r.duration!=s->duration)return false;
  auto x=midiUnifiedExtra(a,r.eventId);auto y=midiUnifiedExtra(b,r.eventId);
  if(!x||!y||x->kind!=y->kind||x->sysex!=y->sysex||x->channel!=y->channel||x->typedWord!=y->typedWord||x->typedNorm!=y->typedNorm||x->releaseNorm!=y->releaseNorm||x->releaseByte!=y->releaseByte||x->releaseVelocity!=y->releaseVelocity)return false;
 }
 return true;
}
static bool midiUnifiedEqual(const MidiDynamicFrame&a,const MidiDynamicFrame&b){return midiDynamicUnifiedEqual(a,b);}
static bool midiUnifiedEqual(const MidiUnifiedSnapshot&a,const MidiDynamicFrame&b){return midiDynamicUnifiedEqual(a,b);}
static bool midiUnifiedEqual(const MidiDynamicFrame&a,const MidiUnifiedSnapshot&b){return midiDynamicUnifiedEqual(a,b);}
static bool ccEnvelopeEqual(const MidiDynamicFrame&a,const MidiDynamicFrame&b){
 if(!midiUnifiedEqual(a,b)||a.curveCount!=b.curveCount)return false;
 for(int i=0;i<a.curveCount;++i){auto c=ccEnvelopeFind(b,a.curves[i].eventId);if(!c||!ccEnvelopeContentEqual(a.curves[i],*c))return false;}
 return true;
}
