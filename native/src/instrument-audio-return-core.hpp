#include "bridge-collection-ceiling.hpp"
#pragma once
#ifndef INSTRUMENT_STATE_READER_FORMAL_TYPES_AVAILABLE
#include "vst-instrument-routing-core.hpp"
#endif
#include "instrument-audio-return-pins.hpp"
namespace instrument_audio_return {
enum class Role {Operator,ProcessUnit,ProcessChannel};
struct Row {unsigned ordinal=0;uintptr_t descriptor=0,model=0,unit=0,channel=0,canonicalChannel=0,mixerChannel=0;size_t canonicalMatches=0;std::vector<uintptr_t>operators;};
struct Snapshot {vst_instrument_routing::Instrument instrument;uintptr_t directory=0,directoryVT=0,payload=0,logicalBegin=0,logicalEnd=0,begin=0,end=0;std::vector<Row>rows;bool complete=false,mixerJoined=false;const char*error="not_captured";};
inline bool same(const Snapshot&a,const Snapshot&b){if(!a.complete||!b.complete||!a.mixerJoined||!b.mixerJoined||!(a.instrument==b.instrument)||std::tie(a.directory,a.directoryVT,a.payload,a.logicalBegin,a.logicalEnd,a.begin,a.end)!=std::tie(b.directory,b.directoryVT,b.payload,b.logicalBegin,b.logicalEnd,b.begin,b.end)||a.rows.size()!=b.rows.size())return false;for(size_t i=0;i<a.rows.size();++i){auto&x=a.rows[i];auto&y=b.rows[i];if(std::tie(x.ordinal,x.descriptor,x.model,x.unit,x.channel,x.canonicalChannel,x.mixerChannel,x.canonicalMatches,x.operators)!=std::tie(y.ordinal,y.descriptor,y.model,y.unit,y.channel,y.canonicalChannel,y.mixerChannel,y.canonicalMatches,y.operators))return false;}return true;}
template<class Read,class Ops>Snapshot capture(Read&read,Ops&ops,uintptr_t image,const vst_instrument_routing::Instrument&i,const std::vector<uintptr_t>&mixer,bool mixerDirectoryComplete){
 using namespace midi_track_routing_read;Snapshot out;out.instrument=i;auto fail=[&](const char*why){out.error=why;return out;};
 if(!mixerDirectoryComplete||mixer.size()>(size_t)bridge_ceiling::kMixerChannels||!ops.currentOwner()||!instrument_audio_return_pins::profile(read,image))return fail("complete_current_Mixer_directory_and_pinned_return_reader_required");
 for(size_t k=0;k<mixer.size();++k)if(!mixer[k]||std::count(mixer.begin(),mixer.end(),mixer[k])!=1)return fail("unique_formal_Mixer_channel_identities_required");
 std::vector<uintptr_t>canonicalMixer;
 for(auto node:mixer){auto id=ops.canonicalIdentity(node);if(!id||std::find(canonicalMixer.begin(),canonicalMixer.end(),id)!=canonicalMixer.end())return fail("unique_official_IUnknown_Mixer_identities_required");canonicalMixer.push_back(id);}
 vst_instrument_routing::Instrument fresh;std::string why;if(!vst_instrument_routing::receiver(read,image,i.track,i.primary,fresh,why)||!(fresh==i))return fail("fresh_formal_Instrument_SynthSlot_required");
 if(!pointer(read,i.slot,0x698,out.directory)||!out.directory||!pointer(read,out.directory,0,out.directoryVT)||!pointer(read,out.directory,0x170,out.payload)||!out.payload||!pointer(read,out.payload,0xc8,out.logicalBegin)||!pointer(read,out.payload,0xd0,out.logicalEnd)||out.logicalEnd<out.logicalBegin||(out.logicalEnd-out.logicalBegin)%112)return fail("formal_SynthSlot_return_directory_logical_inventory_unavailable");
 size_t count=(out.logicalEnd-out.logicalBegin)/112;
 if(count>64||!pointer(read,out.directory,0x190,out.begin)||!pointer(read,out.directory,0x198,out.end)||out.end<out.begin||(out.end-out.begin)%8||(out.end-out.begin)/8!=count||(count&&!out.begin))return fail("logical_and_indexed_return_directory_count_mismatch_or_bound_exceeded");
 for(size_t k=0;k<count;++k){Row row;row.ordinal=(unsigned)k;if(!pointer(read,out.begin,k*8,row.descriptor)||!row.descriptor||!pointer(read,row.descriptor,0x288,row.model)||!row.model)return fail("complete_return_descriptor_model_required");
  // Reproduce only the bounded read path of original unwrap369ef80; never run
  // its unbounded operator walk on an unexpected cycle.
  uintptr_t cursor=row.model;for(;;){uintptr_t next=0;if(!pointer(read,cursor,0x40,next)||!next)return fail("return_operator_parent_or_ProcessUnit_missing");if(std::find(row.operators.begin(),row.operators.end(),next)!=row.operators.end()||row.operators.size()==32)return fail("return_operator_cycle_or_depth_exceeded");row.operators.push_back(next);if(!ops.isType(next,Role::Operator)){row.unit=next;break;}cursor=next;}
  if(!ops.isType(row.unit,Role::ProcessUnit)||!ops.isType(row.unit,Role::ProcessChannel)||!pointer(read,row.unit,0x200,row.channel)||!row.channel)return fail("formal_VstProcessChannel_owned_return_channel_required");
  row.canonicalChannel=ops.canonicalIdentity(row.channel);
  for(size_t j=0;j<canonicalMixer.size();++j)if(row.canonicalChannel&&canonicalMixer[j]==row.canonicalChannel){++row.canonicalMatches;row.mixerChannel=mixer[j];}
  for(auto&r:out.rows)if(r.canonicalChannel==row.canonicalChannel||r.descriptor==row.descriptor)return fail("duplicate_owned_return_descriptor_or_channel");
  out.rows.push_back(row);if(!row.canonicalChannel||row.canonicalMatches!=1)return fail("owned_return_canonical_identity_not_uniquely_in_current_Mixer_directory");
 }
 // Header and formal-owner CAS after all class readers and Mixer joins.
 vst_instrument_routing::Instrument afterOwner;
 uintptr_t current=0;auto equal=[&](uintptr_t p,size_t off,uintptr_t v){return pointer(read,p,off,current)&&current==v;};
 if(!equal(i.slot,0x698,out.directory)||!equal(out.directory,0,out.directoryVT)||!equal(out.directory,0x170,out.payload)||!equal(out.payload,0xc8,out.logicalBegin)||!equal(out.payload,0xd0,out.logicalEnd)||!equal(out.directory,0x190,out.begin)||!equal(out.directory,0x198,out.end)||!vst_instrument_routing::receiver(read,image,i.track,i.primary,afterOwner,why)||!(afterOwner==i)||!ops.currentOwner())return fail("formal_return_directory_or_Instrument_owner_changed_during_capture");
 out.complete=out.mixerJoined=true;out.error=nullptr;return out;
}
}
