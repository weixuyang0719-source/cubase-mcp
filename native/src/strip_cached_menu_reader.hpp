#pragma once
#include "bridge-collection-ceiling.hpp"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <vector>
#include <string>
// Read callback only; NEVER invokes any native function. Caller holds owner and GUI-thread lease.
struct RouteRead{bool(*copy)(void*,uintptr_t,void*,size_t);void*context;uintptr_t imageBase;size_t imageSize;bool versionVerified;};
static bool rr(RouteRead&r,uintptr_t a,void*d,size_t n){return a&&n<=65536&&r.copy(r.context,a,d,n);}
static bool code(RouteRead&r,uintptr_t a,unsigned char*b,size_t n){return a>=r.imageBase&&a-r.imageBase<r.imageSize&&n<=r.imageSize-(a-r.imageBase)&&rr(r,a,b,n);}
// Decode only exact leaf getters; any other opcode returns false (no emulation/call).
static bool leafInteger(RouteRead&r,uintptr_t fn,uintptr_t object,int32_t*out){unsigned char b[8]={};if(!code(r,fn,b,8))return false;
 if(b[0]==0x8b&&b[1]==0x41&&b[3]==0xc3)return rr(r,object+(int8_t)b[2],out,4);
 if(b[0]==0x8b&&b[1]==0x81&&b[6]==0xc3){int32_t d;memcpy(&d,b+2,4);return rr(r,object+d,out,4);}
 if((b[0]==0x33||b[0]==0x31)&&b[1]==0xc0&&b[2]==0xc3){*out=0;return true;}
 return false;}
static bool leafPointer(RouteRead&r,uintptr_t fn,uintptr_t object,uintptr_t*out){unsigned char b[9]={};if(!code(r,fn,b,9))return false;
 if(b[0]==0x48&&b[1]==0x8b&&b[2]==0x41&&b[4]==0xc3)return rr(r,object+(int8_t)b[3],out,8);
 if(b[0]==0x48&&b[1]==0x8b&&b[2]==0x81&&b[7]==0xc3){int32_t d;memcpy(&d,b+3,4);return rr(r,object+d,out,8);}
 if(b[0]==0x48&&b[1]==0x8b&&b[2]==0xc1&&b[3]==0xc3){*out=object;return true;}
 if((b[0]==0x33||b[0]==0x31)&&b[1]==0xc0&&b[2]==0xc3){*out=0;return true;}
 return false;}
static bool classKey(RouteRead&r,uintptr_t object,std::string*out){uintptr_t vt=0,fn=0;if(!rr(r,object,&vt,8)||!rr(r,vt+48,&fn,8))return false;unsigned char b[8]={};if(!code(r,fn,b,8)||b[0]!=0x48||b[1]!=0x8d||b[2]!=5||b[7]!=0xc3)return false;
 int32_t disp;memcpy(&disp,b+3,4);uintptr_t text=fn+7+disp;out->clear();for(size_t i=0;i<96;++i){char ch=0;if(!rr(r,text+i,&ch,1))return false;if(!ch)return !out->empty();if(ch<32||ch>126)return false;out->push_back(ch);}return false;}
struct RouteOption{std::vector<int> path;bool idKnown;int32_t id;std::u16string display;bool nameKnown;uint32_t flags;bool flagsKnown;const char*availability;bool submenuKnown;uintptr_t submenu;uintptr_t itemAddress=0;};
struct RouteOptions{bool available;const char*status;int32_t currentID;uint32_t listFlags;bool selectedMatched;std::vector<RouteOption>items;bool truncated;};
// Native UMenuItem stores String+20. Bit30 is code-unit width, not an
// implicit guarantee of UTF16; unknown narrow codepage is not guessed.
static bool menuLabel(RouteRead&r,uintptr_t item,std::u16string*out){uintptr_t vt=0,data=0;uint32_t flags=0;if(!rr(r,item+0x20,&vt,8)||vt!=r.imageBase+0x5ec8c78||!rr(r,item+0x28,&data,8)||!rr(r,item+0x30,&flags,4))return false;uint32_t len=flags&0x3fffffff;bool wide=(flags&0x40000000)!=0;if(len>256||(len&&!data))return false;std::vector<unsigned char>bytes(size_t(len)*(wide?2:1)),again(bytes.size());if(!bytes.empty()&&!rr(r,data,bytes.data(),bytes.size()))return false;out->clear();for(size_t k=0;k<len;++k){unsigned c=bytes[k*(wide?2:1)]|(wide?unsigned(bytes[k*2+1])<<8:0);if(!c||(!wide&&c>=128))return false;out->push_back((char16_t)c);}uintptr_t afterVT=0,afterData=0;uint32_t afterFlags=0;return rr(r,item+0x20,&afterVT,8)&&afterVT==vt&&rr(r,item+0x28,&afterData,8)&&afterData==data&&rr(r,item+0x30,&afterFlags,4)&&afterFlags==flags&&(bytes.empty()||(rr(r,data,again.data(),again.size())&&bytes==again));}
// UCommandMenuItem46c2300 calls UMenuItem46c12b0, preserving string+20/flags+50.
// Derived primaryVT65be070, secondaryVT65be1b0 at+10, tag at object+d0.
static bool verifiedCommandMenuItem(RouteRead&r,uintptr_t item){uintptr_t vt=0,svt=0,name=0,tag=0;if(!r.versionVerified||!rr(r,item,&vt,8)||vt!=r.imageBase+0x65be070||!rr(r,item+0x10,&svt,8)||svt!=r.imageBase+0x65be1b0||!rr(r,vt+6*8,&name,8)||name!=r.imageBase+0x2bd40e0||!rr(r,svt+0x48,&tag,8)||tag!=r.imageBase+0x46c2490)return false;unsigned char bytes[7]={};static constexpr const auto& expected = ::compat_pins::tokens.k1249;return code(r,tag,bytes,7)&&! compat_pins::compare(bytes,expected,7);}
static bool walkOptions(RouteRead&r,uintptr_t menu,std::vector<int>path,RouteOptions&out,int depth,bool routing=false){
 // Only routing menus scale with project size. Other UI option lists keep their existing profile.
 const size_t total=routing?bridge_ceiling::kMixerChannels:128;
 const size_t siblings=routing?bridge_ceiling::kMixerChannels:1024;
 const int levels=routing?int(bridge_ceiling::kNestingDepth):5;
 if(depth>=levels||out.items.size()>=total){out.truncated=true;return true;}std::string kind;if(!classKey(r,menu,&kind)||kind!="UMenu"){out.status="option_menu_class_unverified";return false;}
 uintptr_t collection=0,vector=0,data=0;uint64_t bytes=0;if(!rr(r,menu+0xd8,&collection,8)||!rr(r,collection+0x28,&vector,8)||!rr(r,vector+0x68,&data,8)||!rr(r,vector+0x70,&bytes,8)||bytes%8||bytes>siblings*8){out.status="option_collection_layout_unverified";return false;}
 for(int i=0;i<(int)(bytes/8);++i){if(out.items.size()>=total){out.truncated=true;break;}uintptr_t item=0,vt=0,svt=0,tagFn=0,subFn=0;if(!rr(r,data+i*8,&item,8)||!item){out.status="option_item_unreadable";return false;}
  std::string cls;if(!classKey(r,item,&cls)||(cls!="UMenuItem"&&cls!="UMenu"&&cls!="UCommandMenuItem")){out.status="option_item_class_unverified";return false;}if(cls=="UCommandMenuItem"&&!verifiedCommandMenuItem(r,item)){out.status="command_menu_item_ABI_unverified";return false;}
  RouteOption q={};q.itemAddress=item;q.path=path;q.path.push_back(i);q.availability="unassessed";q.nameKnown=menuLabel(r,item,&q.display);q.flagsKnown=rr(r,item+0x50,&q.flags,4);
  if(rr(r,item,&vt,8)&&rr(r,item+0x10,&svt,8)&&rr(r,svt+0x48,&tagFn,8))q.idKnown=leafInteger(r,tagFn,item+0x10,&q.id);
  if(rr(r,vt+0xd8,&subFn,8))q.submenuKnown=leafPointer(r,subFn,item,&q.submenu);
  // Do not guess disabled/selection bits. They travel raw until descriptor proof closes them.
  if(q.idKnown&&q.id==out.currentID)out.selectedMatched=true;out.items.push_back(q);
  if(q.submenuKnown&&q.submenu&&!walkOptions(r,q.submenu,q.path,out,depth+1,routing))return false;
 }
 return true;}
// ENTRY IS UNDERLYING BINDING, NOT generic float HostParameter wrapper.
static RouteOptions readRoutingBindingOptions(RouteRead&r,uintptr_t binding,bool underlyingRoleVerified){RouteOptions o={};o.status="unassessed";
 if(!r.versionVerified||!underlyingRoleVerified){o.status="requires_verified_PE_and_underlying_binding_role";return o;}
 std::string cls;if(!classKey(r,binding,&cls)||cls!="VSTBusValue"){o.status="binding_class_not_supported";return o;}
 uintptr_t list=0;if(!rr(r,binding+0x40,&o.currentID,4)||!rr(r,binding+0x60,&o.listFlags,4)||!rr(r,binding+0x58,&list,8)){o.status="binding_layout_unreadable";return o;}
 if(!(o.listFlags&1)){o.status="ordinal_value_adapter_not_verified";return o;}if(!list){o.status="option_list_not_prepared_not_zero_options";return o;}
 o.available=walkOptions(r,list,{},o,0,true);if(o.available)o.status=o.items.empty()?"cache_empty_not_complete_enumeration":"read_snapshot_only_selectability_unassessed";
 return o;}