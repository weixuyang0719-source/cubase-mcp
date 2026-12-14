#pragma once
#include "strip_cached_menu_reader.hpp"
#include "plugin-selector1530-profile.hpp"
#ifndef STRIP_MENU_DESCRIPTOR_LOOKUP
#define STRIP_MENU_DESCRIPTOR_LOOKUP(factory,index) ((void*(*)(void*,const char*,int32_t))(memory.imageBase+0x4573510))((void*)factory,"Audio Module Class",index)
#endif
static bool stripDescriptorUIDLeaf(RouteRead&r,uintptr_t getter,uintptr_t descriptor,uintptr_t*out){if(leafPointer(r,getter,descriptor,out))return true;unsigned char bytes[8]={};if(!code(r,getter,bytes,8))return false;if(bytes[0]==0x48&&bytes[1]==0x8d&&bytes[2]==0x41&&bytes[4]==0xc3){*out=descriptor+(int8_t)bytes[3];return true;}if(bytes[0]==0x48&&bytes[1]==0x8d&&bytes[2]==0x81&&bytes[7]==0xc3){int32_t offset=0;memcpy(&offset,bytes+3,4);*out=descriptor+offset;return true;}return false;}
static bool stripCIDLookupProfile(RouteRead&r){static constexpr const auto& expected = ::compat_pins::tokens.k1251;unsigned char actual[sizeof(expected)]={};return code(r,r.imageBase+0x4573510,actual,sizeof(actual))&&! compat_pins::compare(actual,expected,sizeof(expected));}
struct StripMenuCIDRead{bool available=false;NativePluginUID cid={};int32_t descriptorIndex=-1;uintptr_t descriptorGetterRVA=0;const char*status="unassessed";};
// Only IDs witnessed in this freshly prepared slot-specific menu, never catalog/name/ordinal guesses.
static StripMenuCIDRead readStripMenuTypedCID(RouteRead&memory,const RouteOptions&slotMenu,int32_t nativeID){StripMenuCIDRead out;auto fail=[&](const char*e){out.status=e;return out;};if(!memory.versionVerified||!stripCIDLookupProfile(memory)||!slotMenu.available||slotMenu.truncated)return fail("requires_verified_fresh_complete_slot_menu");unsigned matches=0;for(auto&i:slotMenu.items)if(i.idKnown&&i.id==nativeID)++matches;if(matches!=1)return fail("native_item_ID_not_unique_in_this_slot_menu");if(nativeID<=0)return fail("empty_or_command_item_has_no_module_CID");
 // 2c39052 reads this exact registry, also initialized by 18dc460 and 4574100.
 uintptr_t factory=0,factoryVT=0,registryTree=0;
 if(!rr(memory,memory.imageBase+0x77b95a8,&factory,8)||
    !rr(memory,factory,&factoryVT,8)||factoryVT!=memory.imageBase+0x6598690||
    !rr(memory,factory+0x78,&registryTree,8)||!registryTree)return fail("native_module_registry_unavailable");
 uintptr_t descriptor=(uintptr_t)STRIP_MENU_DESCRIPTOR_LOOKUP(factory,nativeID-1);if(!descriptor)return fail("native_descriptor_index_unavailable");if(!rr(memory,descriptor+0xd4,&out.descriptorIndex,4)||out.descriptorIndex!=nativeID-1)return fail("native_descriptor_index_identity_mismatch");uintptr_t vt=0,getter=0,uid=0,uidVT=0;if(!rr(memory,descriptor,&vt,8)||!rr(memory,vt+0xe0,&getter,8))return fail("native_descriptor_CID_getter_unreadable");out.descriptorGetterRVA=getter>=memory.imageBase?getter-memory.imageBase:0;
 // The stock selector at 2c39078 reads the descriptor's +e0 getter.
 // Decode only an in-image leaf and require the FUID type from the current selector profile.
 if(!stripDescriptorUIDLeaf(memory,getter,descriptor,&uid)||!uid||!rr(memory,uid,&uidVT,8)||uidVT!=memory.imageBase+plugin_selector1530::uidVT||!rr(memory,uid+8,out.cid.bytes,16))return fail("native_descriptor_FUID_leaf_or_layout_unverified");if(pluginUIDZero(out.cid))return fail("native_descriptor_CID_zero");out.cid.vtable=(void*)uidVT;out.available=true;out.status="typed_CID_from_witnessed_slot_native_ID_load_not_verified";return out;
}
