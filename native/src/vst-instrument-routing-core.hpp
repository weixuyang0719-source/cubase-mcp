#pragma once
#include "midi-output-routing-core.hpp"
#include "vst-insert-event-inputs.hpp"
namespace vst_instrument_routing {
using namespace midi_track_routing_read;
struct Instrument{uintptr_t track=0,primary=0,data=0,channel=0,slot=0,device=0;std::vector<Port> inputs;std::vector<int32_t>busIndices,channelCounts;bool empty=false;bool operator==(const Instrument&z)const{return std::tie(track,primary,data,channel,slot,device,inputs,busIndices,channelCounts,empty)==std::tie(z.track,z.primary,z.data,z.channel,z.slot,z.device,z.inputs,z.busIndices,z.channelCounts,z.empty);}};
struct Catalog{midi_output_routing::Catalog graph;std::vector<Instrument>instruments;std::vector<InsertEventInput>effectInputs;std::vector<uintptr_t>MMEowners;bool effectInputsKnown=false,complete=false;std::string error;};
// Same original PDevice input directory used by Count32f39c0/GetIndex32f3a70.
// Port owner+18 and exact VstMidiInput/PMmeMidiOutSocket roles distinguish inputs.
template<class Read>bool directory(Read&read,uintptr_t image,uintptr_t owner,uintptr_t inputVT,std::vector<Port>&ports,std::string&error){
 uintptr_t storage=0;int32_t count=0,capacity=0;if(!inputDirectoryHeader(read,owner,image,storage,count,capacity)){error="bounded_formal_PDevice_input_directory_unavailable";return false;}
 for(int i=0;i<count;++i){uintptr_t id=0;if(!pointer(read,storage,size_t(i)*8,id)||!id){error="input_directory_member_unreadable";return false;}auto p=port(read,image,id);if(!p.complete||p.self.vt!=image+inputVT||p.self.owner!=owner){error="input_port_exact_role_owner_or_complete_graph_unverified";return false;}for(auto&q:ports)if(q.self.id==id){error="duplicate_input_directory_identity";return false;}ports.push_back(p);}return true;
}
// Receiver identity is a dependency shared by state and host MIDI routing.
// State does not require or claim an unrelated host MIDI connection inventory.
template<class Read>bool receiverProfile(Read&read,uintptr_t image){
 static constexpr const auto& getSlot = ::compat_pins::tokens.k1385;
 static constexpr const auto& getPlugin = ::compat_pins::tokens.k741;
 unsigned char a[sizeof(getSlot)]{},b[sizeof(getPlugin)]{};
 return read(image+0x1f913f0,a,sizeof(a))&&! compat_pins::compare(a,getSlot,sizeof(a))&&read(image+0x1d4ee00,b,sizeof(b))&&! compat_pins::compare(b,getPlugin,sizeof(b));
}
template<class Read>bool receiver(Read&read,uintptr_t image,uintptr_t track,uintptr_t primary,Instrument&out,std::string&error){
 out={};out.track=track;out.primary=primary;uintptr_t vt=0,fn=0;
 if(!receiverProfile(read,image)){error="formal_Instrument_receiver_getter_code_profile_unverified";return false;}
 if(!pointer(read,primary,0x50,out.data)||!out.data||!pointer(read,out.data,0,vt)||vt!=image+0x6084120||!pointer(read,out.data,0xc8,out.channel)||!out.channel||!pointer(read,out.channel,0,vt)||vt!=image+0x6085b20||!pointer(read,vt,0x4f0,fn)||fn!=image+0x1f913f0||!pointer(read,out.channel,0x16d0,out.slot)||!out.slot||!pointer(read,out.slot,0,vt)||vt!=image+0x5f7e2c8||!pointer(read,vt,0x3a8,fn)||fn!=image+0x1d4ee00||!pointer(read,out.slot,0x260,out.device)){error="formal_InstrumentTrack_Channel_SynthSlot_GetPlugin_chain_unverified";return false;}
 if(!out.device){out.empty=true;return true;}
 if(!pointer(read,out.device,0,vt)||vt!=image+0x6175660){error="loaded_plugin_not_assessed_VstCtrlInternalEffect";return false;}return true;
}
template<class Read>bool instrument(Read&read,uintptr_t image,uintptr_t track,uintptr_t primary,Instrument&out,std::string&error){
 if(!receiver(read,image,track,primary,out,error))return false;if(out.empty)return true;
 // Existing MIDI routing graph gates are preserved. Its separate 15.0.30 port
 // layout migration is NOT implied by qualifying the shared state receiver.
 if(!directory(read,image,out.device,0x616dd30,out.inputs,error))return false;
 for(auto&p:out.inputs){int32_t bus=-1,channels=0;if(!field(read,p.self.id,0x1c8,&bus,4)||!field(read,p.self.id,0x1cc,&channels,4)||bus<0||bus>63||channels<1||channels>256){error="VstMidiInput_native_bus_index_or_channel_count_unreadable";return false;}out.busIndices.push_back(bus);out.channelCounts.push_back(channels);}return true;
}

inline bool sameIdentity(const Catalog&a,const Catalog&b){if(!a.complete||!b.complete||a.MMEowners!=b.MMEowners||a.instruments.size()!=b.instruments.size()||a.effectInputsKnown!=b.effectInputsKnown||a.effectInputs.size()!=b.effectInputs.size())return false;for(size_t i=0;i<a.instruments.size();++i){auto x=a.instruments[i],y=b.instruments[i];x.inputs.clear();y.inputs.clear();if(!(x==y))return false;}
 for(size_t i=0;i<a.effectInputs.size();++i){const auto& x=a.effectInputs[i];const auto& y=b.effectInputs[i];if(x.channel!=y.channel||x.instance!=y.instance||x.slot!=y.slot||x.bus!=y.bus||x.channels!=y.channels||!(x.port.self==y.port.self))return false;}return true;}
inline bool same(const Catalog&a,const Catalog&b){return sameIdentity(a,b)&&a.instruments==b.instruments&&a.effectInputsKnown==b.effectInputsKnown&&a.effectInputs==b.effectInputs&&midi_output_routing::same(a.graph,b.graph);}
}
