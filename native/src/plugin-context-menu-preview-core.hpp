#pragma once
#include <cstdint>
#include <cstring>
namespace plugin_menu_preview {
using Word=uintptr_t;
using ID=unsigned char[16];
inline constexpr ID handler3ID={0x17,0x16,0xf1,0x69,0x6b,0xd2,0x0d,0x40,0xa4,0xb6,0xb9,0x64,0x7b,0x6e,0xbb,0xab};
inline constexpr ID plugViewID={0x07,0x25,0xc3,0x5b,0x60,0xd0,0xea,0x49,0xa6,0x15,0x1b,0x52,0x2b,0x75,0x5b,0x29};
inline constexpr ID unknownID={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
struct Item {char16_t name[128]{};int32_t tag=0,flags=0;};
static_assert(sizeof(Item)==264,"VST3 Windows item ABI");
struct Row {Item item{};Word target=0,targetCanonical=0,targetVT=0;};
struct Result {bool available=false,complete=false;const char*error="not_run";Word window=0,hostView=0,plugView=0,handler=0,menu=0;int count=0;Row rows[128]{};unsigned menuCalls=0;};
template<class F>F method(void*p,unsigned n){return reinterpret_cast<F>((*reinterpret_cast<void***>(p))[n]);}
inline uint32_t retain(void*p){return method<uint32_t(*)(void*)>(p,1)(p);}
inline void release(void*p){if(p)method<uint32_t(*)(void*)>(p,2)(p);}
inline int32_t query(void*p,const ID&id,void**out){*out=nullptr;return method<int32_t(*)(void*,const unsigned char*,void**)>(p,0)(p,id,out);}
struct Owned {void*p=nullptr;~Owned(){release(p);} Owned()=default;Owned(const Owned&)=delete;Owned&operator=(const Owned&)=delete;};
// Api supplies retained formal handler/view and a fresh instance/project/window CAS.
// No createView/attach, popup, add/removeItem or executeMenuItem exists in this core.
// Optional trace sink: existing pure backends need no extra interface.
template<class Api>auto tracePhase(Api&api,const char*p,int)->decltype(api.phase(p),void()){api.phase(p);}
template<class Api>void tracePhase(Api&,const char*,long){}
template<class Api>bool run(Api&api,uint32_t parameterID,bool publishedParameterVerified,Result&r){
 r=Result{};auto fail=[&](const char*e){r.error=e;return false;};
 if(!publishedParameterVerified||parameterID>0x7fffffffu)return fail("published_SDK_ParamID_required");
 tracePhase(api,"menu.core.initial_fresh.begin",0);bool initialFresh=api.fresh();tracePhase(api,"menu.core.initial_fresh.end",0);if(!initialFresh)return fail("fresh_instance_project_GUI_scope_required");
 Owned handler,view,menu;
 tracePhase(api,"menu.core.acquire.begin",0);bool acquired=api.acquire(handler.p,view.p,r);tracePhase(api,"menu.core.acquire.end",0);if(!acquired)return fail(api.error());
 if(!handler.p||!view.p)return fail("valid_retained_handler_and_existing_view_required");
 if(!api.fresh())return fail("instance_or_window_changed_before_menu");
 // ParamID 0 is valid: address is ALWAYS nonnull.
 tracePhase(api,"menu.core.create.begin",0);++r.menuCalls;menu.p=api.create(handler.p,view.p,&parameterID);tracePhase(api,"menu.core.create.end",0);
 if(!menu.p)return fail("host_menu_unavailable_for_exact_existing_view");
 r.menu=(Word)menu.p;
 if(!api.menuRole(menu.p))return fail("unexpected_host_menu_ABI");
 tracePhase(api,"menu.core.descriptors.begin",0);int32_t n=method<int32_t(*)(void*)>(menu.p,3)(menu.p);
 if(n<0||n>128)return fail("host_menu_count_out_of_bound");r.count=n;
 for(int i=0;i<n;++i){
  void*borrowed=nullptr;auto&row=r.rows[i];
  int32_t q=method<int32_t(*)(void*,int32_t,Item&,void**)>(menu.p,4)(menu.p,i,row.item,&borrowed);
  if(q!=0)return fail("host_menu_descriptor_read_failed");
  // Actual pinned getItem returns a BORROWED target without AddRef. Never release it.
  row.target=(Word)borrowed;
  if(borrowed){Owned canonical;if(query(borrowed,unknownID,&canonical.p)!=0||!canonical.p)return fail("menu_target_canonical_QI_failed");row.targetCanonical=(Word)canonical.p;row.targetVT=*(Word*)borrowed;}
 }
 tracePhase(api,"menu.core.descriptors.end",0);tracePhase(api,"menu.core.reread.begin",0);for(int i=0;i<n;++i){Item again{};void*target=nullptr;if(method<int32_t(*)(void*,int32_t,Item&,void**)>(menu.p,4)(menu.p,i,again,&target)!=0|| compat_pins::compare(&again,&r.rows[i].item,sizeof(Item))||(Word)target!=r.rows[i].target)return fail("menu_descriptor_changed_during_preview");}
 tracePhase(api,"menu.core.reread.end",0);tracePhase(api,"menu.core.final_fresh.begin",0);if(method<int32_t(*)(void*)>(menu.p,3)(menu.p)!=n||!api.fresh())return fail("menu_or_owner_changed_during_preview");
 tracePhase(api,"menu.core.final_fresh.end",0);r.available=true;r.complete=true;r.error=nullptr;tracePhase(api,"menu.core.complete_before_release",0);return true;
}
}
