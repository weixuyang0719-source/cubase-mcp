#pragma once
#ifndef INSTRUMENT_STATE_READER_FORMAL_TYPES_AVAILABLE
#include "vst-instrument-routing-core.hpp"
#endif
namespace instrument_state_reader {
struct Roles {uintptr_t device=0,componentWrapper=0,controllerWrapper=0,componentBorrowed=0,controllerBorrowed=0;bool complete=false;};
inline bool same(const Roles&a,const Roles&b){return a.complete&&b.complete&&std::tie(a.device,a.componentWrapper,a.controllerWrapper,a.componentBorrowed,a.controllerBorrowed)==std::tie(b.device,b.componentWrapper,b.controllerWrapper,b.componentBorrowed,b.controllerBorrowed);}
// This layout is independently pinned from VstCtrlInternalEffect actual QI,
// official component bus proxies and original state-call argument acquisition.
template<class Read>bool profile(Read&read,uintptr_t image){
 static constexpr const auto& access = ::compat_pins::tokens.k373;
 static constexpr const auto& buses = ::compat_pins::tokens.k374;
 static constexpr const auto& stateComponent = ::compat_pins::tokens.k375;
 static constexpr const auto& stateController = ::compat_pins::tokens.k376;
 static constexpr const auto& qiAccess = ::compat_pins::tokens.k377;
 auto bytes=[&](uintptr_t r,const unsigned char*p,size_t n){unsigned char b[32]{};return read(image+r,b,n)&&! compat_pins::compare(b,p,n);};
 return vst_instrument_routing::receiverProfile(read,image)&&bytes(0x2c1f110,access,sizeof(access))&&bytes(0x2c015b0,buses,sizeof(buses))&&bytes(0x2c24dee,stateComponent,sizeof(stateComponent))&&bytes(0x2c24e07,stateController,sizeof(stateController))&&bytes(0x2c36eff,qiAccess,sizeof(qiAccess));
}
template<class Read>Roles borrowed(Read&read,uintptr_t image,const vst_instrument_routing::Instrument&i){
 Roles r;r.device=i.device;uintptr_t vt=0,qi=0;using namespace midi_track_routing_read;
 if(i.empty||!i.device||!profile(read,image)||!pointer(read,i.device,0,vt)||vt!=image+0x6175660||!pointer(read,vt,0,qi)||qi!=image+0x2c36c90)return r;
 if(!pointer(read,i.device,0x5a8,r.componentWrapper)||!r.componentWrapper||!pointer(read,i.device,0x5b0,r.controllerWrapper)||!r.controllerWrapper||!pointer(read,r.componentWrapper,0x28,r.componentBorrowed)||!r.componentBorrowed||!pointer(read,r.controllerWrapper,0x28,r.controllerBorrowed)||!r.controllerBorrowed)return r;
 r.complete=true;return r;
}
struct BusInfo {int32_t media=0,direction=0,channels=0;char16_t name[128]{};int32_t type=0;uint32_t flags=0;};
static_assert(sizeof(BusInfo)==276,"official SDK BusInfo ABI");
struct Bus {int32_t index=0;BusInfo info;};
struct RoutingInfo {int32_t media=0,bus=0,channel=0;};
static_assert(sizeof(RoutingInfo)==12,"official SDK RoutingInfo ABI");
inline bool same(const Bus&a,const Bus&b){return a.index==b.index&&a.info.media==b.info.media&&a.info.direction==b.info.direction&&a.info.channels==b.info.channels&&a.info.type==b.info.type&&a.info.flags==b.info.flags&&! compat_pins::compare(a.info.name,b.info.name,sizeof(a.info.name));}
struct Snapshot {vst_instrument_routing::Instrument instrument;Roles roles;uintptr_t component=0,controller=0;StripSdkStateBlob state;std::vector<Bus>buses;bool complete=false,busInventoryComplete=false,controllerOptionalUnsupported=false;bool audioReturnOwnershipVerified=false;const char*error="not_captured";};
inline bool same(const Snapshot&a,const Snapshot&b){if(!a.complete||!b.complete||!a.state.componentComplete||!b.state.componentComplete||a.controllerOptionalUnsupported!=b.controllerOptionalUnsupported||a.state.controllerComplete!=b.state.controllerComplete||a.state.controllerResult!=b.state.controllerResult||!(a.instrument==b.instrument)||!same(a.roles,b.roles)||a.component!=b.component||a.controller!=b.controller||a.state.component!=b.state.component||a.state.controller!=b.state.controller||a.buses.size()!=b.buses.size())return false;for(size_t i=0;i<a.buses.size();++i)if(!same(a.buses[i],b.buses[i]))return false;return true;}
// Ops owns official QI references for the entire read and balances them once.
// No setters, initialization, bus activation, module loading or file erasure.
template<class Read,class Ops>Snapshot capture(Read&read,Ops&ops,uintptr_t image,const vst_instrument_routing::Instrument&i){
 Snapshot out;out.instrument=i;auto fail=[&](const char*e){out.error=e;ops.releaseInterfaces();return out;};
 vst_instrument_routing::Instrument initial;std::string initialError;if(!ops.currentOwner()||!vst_instrument_routing::receiver(read,image,i.track,i.primary,initial,initialError)||!(i==initial))return fail("fresh_formal_Instrument_owner_chain_required_before_QI_or_state_read");
 out.roles=borrowed(read,image,i);if(!out.roles.complete)return fail("pinned_formal_Instrument_device_component_controller_roles_required");
 if(!ops.acquireOfficial(out.roles,out.component,out.controller)||!out.component||!out.controller)return fail("official_IComponent_and_IEditController_QI_required");
 out.state=ops.captureState();out.controllerOptionalUnsupported=ops.controllerUnsupportedClean;
 for(int media=0;media<2;++media)for(int direction=0;direction<2;++direction){int count=ops.busCount(media,direction);if(count<0||count>64)return fail("official_bus_count_bounded64_required");for(int index=0;index<count;++index){Bus b;b.index=index;if(!ops.busInfo(media,direction,index,b.info)||b.info.media!=media||b.info.direction!=direction||b.info.channels<0||b.info.channels>256||(b.info.type!=0&&b.info.type!=1))return fail("complete_official_bus_info_required");out.buses.push_back(b);}if(ops.busCount(media,direction)!=count)return fail("official_bus_count_changed_during_read");}
 out.busInventoryComplete=true;
 vst_instrument_routing::Instrument current;std::string error;if(!vst_instrument_routing::receiver(read,image,i.track,i.primary,current,error)||!(i==current)||!same(out.roles,borrowed(read,image,current))||!ops.currentOwner())return fail("Instrument_owner_chain_or_official_roles_changed_during_read");
 if(!out.state.componentComplete||(!out.state.controllerComplete&&!out.controllerOptionalUnsupported))return fail("component_state_or_supported_controller_state_incomplete");
 out.complete=true;out.error=nullptr;ops.releaseInterfaces();return out;
}
}
