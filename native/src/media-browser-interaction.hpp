#pragma once
#include "media-browser-search.hpp"
namespace media_browser_interaction {
static const media_browser_selected_path::Pin pins[]={
{0x2435310,663,0x5242519105236885ULL},
{0x2438520,117,0x223b5866c8bc70f2ULL},
{0x2444660,33,0x2bd55a276e29cf55ULL},
{0x760f0e8,16,0x295ff30fe2cf1c27ULL},
{0x75f94b0,16,0xe8876cfe745ef851ULL},
{0x1f7a200,8,0x1c0861f73f2ee9e0ULL},
{0x23d2380,8,0xc3c94deb192afa0eULL},
{0x24420f0,46,0x138eda88b743c8cbULL},
{0x2443d00,4,0x1d394ef6ff61ced8ULL},
{0x243ac35,48,0x2028ea1feaa3cf40ULL},
{0x2437bd0,386,0x91f8a540c5916b03ULL},
{0x2438340,464,0x3ac4573b3dc02f93ULL},
{0x2472d10,176,0xd3054967a95ae7dfULL},
{0x2442a60,55,0x6b9545ef14fbfbacULL},
{0x24768b1,54,0x453f3858bd939ceeULL},
{0x23cd438,251,0x4eb426f28b496c54ULL},
{0x23d0019,77,0x45b443c76585827cULL},
{0x46ce090,52,0x18dbd1ef35312b3bULL},
{0x23cf5bd,24,0xd76ec2dd68ccfc9eULL},
{0x1f76590,121,0x602e3928d515f0b7ULL},
{0x1f76bc0,68,0xc7b113fac327e1e0ULL},
{0x1f76c10,71,0x72152f63958b9423ULL},
{0x23d5950,194,0xfd22b22a93d759f8ULL},
{0x23d02ff,68,0x35941cd3e0901efaULL},
{0x23d0b20,64,0x951cae86b7e371a9ULL},
};
template<class Read>bool profile(uintptr_t b,Read read){if(!media_browser_search::profile(b,read))return false;for(auto&p:pins){std::vector<unsigned char>v(p.n);if(!read(b+p.rva,v.data(),v.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:v){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;}
// Exact existing mediaclient proxy -> AudioFile IMedium delegate join. No lazy
// create path, QI/getAttributes call, filename equality or resource-name fallback.
template<class Read>bool cachedAudioFileDelegate(uintptr_t b,uintptr_t m,uintptr_t selected,uintptr_t medium,Read read){
 if(!m||!selected||medium<0x20)return false;
 struct Pin{uintptr_t rva;size_t size;uint64_t hash;};
 const Pin modulePins[]={{0x173400,121,0x25ca515736257ca1ULL},{0x173480,236,0xa11805f194cc412eULL},{0x17356c,9,0x330f953b345d154ULL},{0x24100,5,0x7156601ff83cc292ULL}};const Pin hostPins[]={{0x21ee000,321,0x67b3b9ae4960b92aULL},{0x21ee150,9,0x4037e0396a68944bULL},{0x21ed7e0,8,0xae5a4fcaee0b8f12ULL},{0x21e8370,167,0xa18881a9729894a8ULL}};
 auto binary=[&](uintptr_t base,const Pin*items,size_t count){for(size_t k=0;k<count;++k){auto&p=items[k];std::vector<unsigned char>bytes(p.size);if(!read(base+p.rva,bytes.data(),bytes.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:bytes){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;};
 if(!binary(m,modulePins,sizeof(modulePins)/sizeof(*modulePins))||!binary(b,hostPins,sizeof(hostPins)/sizeof(*hostPins)))return false;
 auto eq=[&](uintptr_t at,uintptr_t expected){uintptr_t v=0;return read(at,&v,8)&&v==expected;};
 if(!eq(selected,m+0x1dda98)||!eq(selected+0x10,m+0x1ddad8)||!eq(m+0x1dda98,m+0x173480)||!eq(m+0x1ddad8,m+0x17356c)||!eq(m+0x1ddad8+0x20,m+0x173400))return false;
 if(!eq(medium,b+0x5ff9ca8)||!eq(medium-0x20,b+0x5ff9af8)||!eq(b+0x5ff9ca8,b+0x21ee150)||!eq(b+0x5ff9af8+0x30,b+0x21ed7e0))return false;
 // Formal module getter173400 with create=false returns extension+8, i.e.
 // selected+18. Its same path propagates core.getAttributes() to selected+8.
 // Core AudioFile's IMedium attrs is embedded at medium+38 (21e8370).
 return eq(selected+0x18,medium)&&eq(selected+8,medium+0x38)&&eq(selected+0x18,medium)&&eq(selected+8,medium+0x38)&&eq(selected,m+0x1dda98)&&eq(medium,b+0x5ff9ca8);
}
struct Context{bool ok=false,audio=false,playing=false,paused=false,previewSelectionMatches=false;uintptr_t owner=0,controller=0,view=0,viewVT=0,selectFn=0,clearFn=0,preview=0,active=0,previewList=0,previewMedium=0;const char*previewJoin="unmatched";int previewCount=-1;uint64_t state=0;int autoplay=-1,start=-1,stop=-1,transportSync=-1,cycle=-1;std::vector<uintptr_t>selected;media_browser_results::Snapshot results;media_browser_search::Context search;const char*error="not_attempted";};
template<class Read>bool selected(uintptr_t b,uintptr_t controller,Read read,std::vector<uintptr_t>&out){out.clear();uintptr_t list=0,vt=0,iv=0;if(!read(controller+0xd0,&list,8))return false;if(!list)return true;if(!read(list,&vt,8)||vt!=b+0x6041d88||!read(list+0x10,&iv,8)||iv!=b+0x6041e68)return false;media_browser_selected_path::MediumArray items;const char*error=nullptr;if(!media_browser_selected_path::array(b,list,read,512,items,error)||items.count>512)return false;out=items.media;return true;}
// This is the native controller's typed UListView registry. Lookup reads its existing
// linked-map record directly: native2472eb0 can insert missing keys and is not used.
template<class Read>bool view(uintptr_t b,uintptr_t controller,Read read,uintptr_t&out){uintptr_t map=controller+0x1c8,vt=0,node=0;int count=-1;if(!read(map,&vt,8)||vt!=b+0x6042d60||!read(map+0x18,&count,4)||count<1||count>512||!read(map+0x20,&node,8))return false;unsigned hits=0;out=0;std::set<uintptr_t>seen;for(int k=0;k<count;++k){uintptr_t next=0,value=0;int key=-1;if(!node||!seen.insert(node).second||!read(node,&next,8)||!read(node+8,&key,4)||!read(node+0x10,&value,8))return false;if(!key&&value){out=value;++hits;}node=next;}return !node&&hits==1;}
template<class Read,class Preview>Context capture(uintptr_t b,uintptr_t owner,Read read,Preview preview){Context c;c.owner=owner;auto fail=[&](const char*e){c.error=e;return c;};c.search=media_browser_search::inspect(b,owner,read);if(!c.search.ok||c.search.busy)return fail("MediaBay_search_not_idle_and_parameter_readable");c.results=media_browser_results::inspect(b,owner,read,128);if(!c.results.ok)return fail(c.results.error);c.controller=c.results.controller;if(!selected(b,c.controller,read,c.selected))return fail("MediaBay_current_selection_graph_unqualified");if(!view(b,c.controller,read,c.view)||!read(c.view,&c.viewVT,8)||!read(c.viewVT+0x3d8,&c.selectFn,8)||!c.selectFn||!read(c.viewVT+0x3f8,&c.clearFn,8)||!c.clearFn)return fail("existing_native_results_UListView_required");
 uintptr_t vt=0,iface=0;if(!read(owner+0x420,&c.preview,8)||!c.preview||!read(c.preview,&vt,8)||vt!=b+0x6033348||!media_browser_search::find(owner+0x388,"mediaPreview",true,read,iface)||iface!=c.preview+0x10||!read(c.preview+0x118,&c.active,8)||!read(c.preview+0x158,&c.previewList,8))return fail("exact_existing_MediaBay_PreviewerContainer_required");
 for(auto key:{"start","stop","autoplay","transportSync","cycle"}){uintptr_t binding=0,pvt=0;int id=0,value=-1;if(!media_browser_search::find(c.preview+0x58,key,false,read,binding)||!read(binding,&pvt,8)||pvt!=b+0x6596630||!read(binding+0x24,&id,4)||!read(binding+0x38,&value,4))return fail("preview_transport_parameter_role_unverified");if(!strcmp(key,"start")){if(id!=0x42cc)return fail("preview_start_parameter_ID_mismatch");c.start=value;}else if(!strcmp(key,"stop")){if(id!=0x42cd)return fail("preview_stop_parameter_ID_mismatch");c.stop=value;}else if(!strcmp(key,"autoplay")){if(id!=0x42d2)return fail("preview_autoplay_parameter_ID_mismatch");c.autoplay=value;}else if(!strcmp(key,"transportSync")){if(id!=0x42d3)return fail("preview_transport_sync_parameter_ID_mismatch");c.transportSync=value;}else{if(id!=0x42cf)return fail("preview_cycle_parameter_ID_mismatch");c.cycle=value;}if(value!=0&&value!=1)return fail("preview_transport_boolean_value_unqualified");}
 if(c.active){if(!read(c.active,&vt,8))return fail("active_previewer_interface_unreadable");c.audio=vt==b+0x5fbd278;if(c.audio){uintptr_t cm=0;if(c.active<0x28||!read(c.active-0x28,&cm,8)||cm!=b+0x5fbd130)return fail("exact_audio_previewer_primary_interface_join_failed");if(!preview(c))return fail("formal_audio_preview_state_or_selected_Medium_join_failed");}}
 c.state=14695981039346656037ULL;auto hash=[&](const void*p,size_t n){for(size_t k=0;k<n;++k){c.state^=((const unsigned char*)p)[k];c.state*=1099511628211ULL;}};for(auto v:{c.owner,c.controller,c.view,c.viewVT,c.selectFn,c.clearFn,c.preview,c.active,c.previewList})hash(&v,8);hash(&c.search.state,8);for(auto v:{c.results.results,c.results.container,c.results.head,c.results.tail})hash(&v,8);hash(&c.results.totalCount,4);auto q=media_browser_search::hex(c.results.query);hash(q.data(),q.size());for(auto&r:c.results.rows){hash(&r.medium,8);hash(&r.mediumVT,8);}for(auto v:c.selected)hash(&v,8);hash(&c.autoplay,4);hash(&c.transportSync,4);hash(&c.cycle,4);hash(&c.playing,1);hash(&c.paused,1);hash(&c.previewSelectionMatches,1);hash(&c.previewMedium,8);hash(&c.previewCount,4);c.ok=true;c.error=nullptr;return c;}
template<class Read,class Preview>Context inspect(uintptr_t b,uintptr_t owner,Read read,Preview preview){if(!profile(b,read)){Context c;c.error="MediaBay_interaction_profile_unverified";return c;}auto a=capture(b,owner,read,preview);if(!a.ok)return a;auto z=capture(b,owner,read,preview);if(!z.ok||a.state!=z.state){a.ok=false;a.error="MediaBay_interaction_context_changed_during_read";}return a;}
}
