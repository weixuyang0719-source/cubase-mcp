#pragma once
#include "media-browser-results.hpp"
namespace media_browser_search {
static const media_browser_selected_path::Pin pins[]={
{0x23df720,279,0xc9bf4522d0f5bc4cULL},
{0x23ea970,407,0x8f605730232e7898ULL},
{0x23e9bd0,626,0x54be9c3469a8eebdULL},
{0x23e59f0,87,0x2ceabcf23a8aaae6ULL},
{0x23eae60,72,0x5ebc0bde92e39a50ULL},
{0x39c19c0,65,0x1931c6575e96dbc1ULL},

{0x23e1130,289,0xa3898ff68ee35d2ULL},
{0x23e1680,8,0x7b21a287006b4fbeULL},
{0x23e16a0,210,0x5bb189488564a497ULL},
{0x23ddd20,468,0x3871fc15d5459881ULL},
{0x2479e20,145,0x245aab46b70e7d79ULL},
{0x23d9bf0,58,0x810ccd973c8698baULL},
{0x23dff50,14,0xf85f33a9a940629fULL},
{0x46cfb30,175,0xf266fa14ca3f6269ULL},
{0x23e9930,487,0x826e1b3d250f8095ULL},
{0x23e5f00,179,0x4bb98783515f802aULL},
{0x23e8c10,176,0x9015db3c8df2585bULL},
{0x455c2e0,51,0xe914fd8f992cace5ULL},
{0x455c320,144,0xacf1d37d74bb354bULL},
{0x23e8fb0,51,0xd48e18f06aaea957ULL},
{0x4559080,10,0x34672ebac976bd05ULL},
{0x45509f0,121,0x2fbcacac1522c923ULL},
{0x19b73c0,4,0x1d4566f6ff6acefcULL},
};
template<class Read>bool profile(uintptr_t b,Read read){if(!media_browser_results::profile(b,read))return false;for(auto&p:pins){std::vector<unsigned char>v(p.n);if(!read(b+p.rva,v.data(),v.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:v){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;}
template<class Read>bool name(uintptr_t a,Read read,char*out){unsigned char raw[32]{};if(!read(a,raw,32))return false;uintptr_t n=0,cap=0,p=0;memcpy(&n,raw+16,8);memcpy(&cap,raw+24,8);if(n>127||cap<n)return false;if(cap<=15){if(n>15)return false;p=a;}else memcpy(&p,raw,8);if(!p||!read(p,out,n+1)||out[n]||memchr(out,0,n))return false;return true;}
template<class Read>bool find(uintptr_t manager,const char*key,bool component,Read read,uintptr_t&object){uintptr_t v[3]{};if(!read(manager+0x28,v,24)||v[1]<v[0]||v[2]<v[1]||(v[1]-v[0])%40||(v[2]-v[0])%40||(v[1]-v[0])/40>512||(v[1]!=v[0]&&!v[0]))return false;unsigned count=0;object=0;for(uintptr_t a=v[0];a<v[1];a+=40){char keyText[128]{};uintptr_t p=0;if(!name(a+(component?0:8),read,keyText)||!read(a+(component?32:0),&p,8))return false;if(!strcmp(keyText,key)){object=p;++count;}}uintptr_t after[3]{};return count==1&&object&&read(manager+0x28,after,24)&&! compat_pins::compare(v,after,24);}
static std::string hex(const audio_event_string::Snapshot&s){const char*d="0123456789abcdef";std::string out;if(!media_browser_selected_path::decodedTextAvailable(s))return out;for(size_t k=0;k<s.bytes.size();k+=s.wide?2:1){unsigned c=s.bytes[k]|(s.wide?unsigned(s.bytes[k+1])<<8:0);for(unsigned v:{c&255,c>>8}){out+=d[v>>4];out+=d[v&15];}}return out;}
static bool decode(const char*text,std::wstring&out){out.clear();if(!text)return false;size_t n=strlen(text);if(n>1024||n%4)return false;auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};for(size_t k=0;k<n;k+=4){unsigned v=0;int q[4];for(unsigned j=0;j<4;++j)if((q[j]=digit(text[k+j]))<0)return false;v=(q[0]*16+q[1])|((q[2]*16+q[3])<<8);if(!v||v<32||v==127)return false;out.push_back((wchar_t)v);}for(size_t k=0;k<out.size();++k){unsigned c=out[k];if(c>=0xd800&&c<=0xdbff){if(++k==out.size()||out[k]<0xdc00||out[k]>0xdfff)return false;}else if(c>=0xdc00&&c<=0xdfff)return false;}return true;}
struct Context{bool ok=false,busy=false;uintptr_t owner=0,filter=0,edit=0,extra=0,parameter=0;audio_event_string::Snapshot query;uint64_t state=0;const char*error="not_attempted";};
static bool sameOwner(const Context&a,const Context&z){return a.owner==z.owner&&a.filter==z.filter&&a.edit==z.edit&&a.extra==z.extra&&a.parameter==z.parameter;}
template<class Read>Context capture(uintptr_t b,uintptr_t owner,Read read){Context s;s.owner=owner;auto fail=[&](const char*e){s.error=e;return s;};auto ptr=[&](uintptr_t a,size_t o,uintptr_t&v){return a&&o<=UINTPTR_MAX-a&&read(a+o,&v,8);};uintptr_t vt=0,iface=0,fn=0;if(!ptr(owner,0,vt)||vt!=b+0x604a430||!ptr(owner,0x410,s.filter)||!ptr(s.filter,0,vt)||vt!=b+0x6034e78||!find(owner+0x388,"filter",true,read,iface)||iface!=s.filter+0x10)return fail("exact_existing_Browser_filter_ownership_required");
 uintptr_t editVT=0,editIF=0,editGetter=0;
 if(!ptr(s.filter,0x108,s.edit)||!s.edit||!ptr(s.edit,0,editVT))return fail("existing_filter_edit_context_required_no_factory");
 // Native registered CategoryFilterController is a concrete MainFilterEditController
 // derivation. Its constructor preserves the base+170 component manager and its
 // exact+10 interface inherits the same original child lookup23dff50.
 if(editVT!=b+0x6035ae0&&editVT!=b+0x6036298&&editVT!=b+0x6035e80)return fail("existing_filter_edit_concrete_class_unverified_no_factory");
 if(!ptr(s.edit,0x10,editIF)||!ptr(editIF,0x30,fn)||fn!=b+0x23dff50)return fail("existing_filter_edit_lookup_interface_unverified_no_factory");
 if(editVT==b+0x6035e80&&(editIF!=b+0x6035fc0||!ptr(editVT,0x30,editGetter)||editGetter!=b+0x23e1680))return fail("CategoryFilterController_exact_primary_interface_class_join_unverified");
 if(!find(s.edit+0x170,"extraMultiAttributeFilter",true,read,iface)||iface<0x10)return fail("existing_toolbar_extraMultiAttributeFilter_required");s.extra=iface-0x10;if(!ptr(s.extra,0,vt)||vt!=b+0x6038030||!ptr(iface,0,vt)||vt!=b+0x6038170||!ptr(s.extra,0x1e8,s.parameter)||!find(s.extra+0xb0,"searchString",false,read,iface)||iface!=s.parameter||!ptr(s.parameter,0,vt)||vt!=b+0x5ec9378||!ptr(s.parameter,0x10,vt)||vt!=b+0x5ec95b0||!ptr(vt,0x20,fn)||fn!=b+0x455c2e0)return fail("exact_toolbar_searchString_parameter_role_required");
 // extra+1c0 is a UniControl listener, not a persistent filter model.
 // Original Changed callback forwards the bound StringValue change through
 // ExtraMultiAttributeFilterController::update -> base controller notification.
 if(!ptr(b+0x6038030,17*8,fn)||fn!=b+0x23ea970||!ptr(b+0x6038030,10*8,fn)||fn!=b+0x39c1a70)return fail("native_search_parameter_notification_contract_unverified");
 auto adapter=[](void*c,uintptr_t a,void*d,size_t n){return (*static_cast<Read*>(c))(a,d,n);};s.query=audio_event_string::capture(adapter,&read,s.parameter+0x40,b);if(!s.query.complete||!media_browser_selected_path::decodedTextAvailable(s.query))return fail("toolbar_query_String_unqualified");
 for(auto key:{"isBusy","anyWorkInProgress","setupInProgress"}){uintptr_t p=0;uint32_t flags=0;if(!find(owner+0x2c8,key,false,read,p)||!ptr(p,0,vt)||vt!=b+0x6596630||!read(p+0x20,&flags,4))return fail("native_MediaBay_busy_state_unavailable");s.busy=s.busy||((flags>>8)&1);}
 s.state=14695981039346656037ULL;auto hash=[&](const void*p,size_t n){for(size_t k=0;k<n;++k){s.state^=((const unsigned char*)p)[k];s.state*=1099511628211ULL;}};for(auto x:{s.owner,s.filter,s.edit,s.extra,s.parameter})hash(&x,8);auto q=hex(s.query);hash(q.data(),q.size());s.ok=true;s.error=nullptr;return s;}
template<class Read>Context inspect(uintptr_t b,uintptr_t owner,Read read){if(!profile(b,read)){Context s;s.error="MediaBay_native_toolbar_search_profile_unverified";return s;}auto a=capture(b,owner,read);if(!a.ok)return a;auto z=capture(b,owner,read);if(!z.ok||!sameOwner(a,z)||a.state!=z.state||a.busy!=z.busy){a.ok=false;a.error="MediaBay_toolbar_search_context_changed_during_read";}return a;}
}
