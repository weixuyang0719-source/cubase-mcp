#pragma once
#include <stdint.h>
#include <cstring>
struct FormalMidiSelectionBinding {
 uintptr_t image=0,view=0,viewVT=0,observerVT=0,contextVT=0,model=0,factory=0,store=0;
 bool ordinaryMidiEvents=false;const char*error=nullptr;
};
template<class Read> static bool bindFormalMidiSelectionStore(uintptr_t image,uintptr_t view,Read read,FormalMidiSelectionBinding&out){
 out={};out.image=image;out.view=view;auto fail=[&](const char*s){out.error=s;return false;};
 if(!image||!view||view>~uintptr_t(0)-0x160)return fail("invalid_view_identity");
 auto word=[&](uintptr_t a,uintptr_t&x){return a&&a<=~uintptr_t(0)-8&&read(a,&x,8);};
 if(!word(view,out.viewVT))return fail("view_unreadable");
 if(out.viewVT==image+0x5f192b0){out.observerVT=image+0x5f19c98;out.contextVT=image+0x5f19d18;}
 else if(out.viewVT==image+0x5eecdb0){out.observerVT=image+0x5eed790;out.contextVT=image+0x5eed810;}
 else return fail("unsupported_exact_midi_view");
 const uintptr_t slots[]={0x3a0,0x3a8,0x3d0,0x3e0,0x3e8};const uintptr_t methods[]={0x1aaff30,0x37d8b20,0x37915e0,0x1ab0e60,0x1ab0f20};
 for(int i=0;i<5;++i){uintptr_t m=0;if(!word(out.viewVT+slots[i],m)||m!=image+methods[i])return fail("view_formal_methods_mismatch");}
 uintptr_t ov=0,cv=0,before=0,after=0;
 if(!word(view+0x68,ov)||ov!=out.observerVT||!word(view+0x158,cv)||cv!=out.contextVT||!word(ov,before)||before!=image+0x478d6d0||!word(ov+8,after)||after!=image+0x478d6f0)return fail("view_observer_or_context_exact_profile_mismatch");
 if(!word(view+0xa0,out.model)||!out.model)return fail("own_model_not_cached_native_acquisition_not_performed");
 uintptr_t mvt=0;unsigned mode=0;if(!word(out.model,mvt)||mvt!=image+0x62d4d78||!read(out.model+0x20,&mode,4)||mode!=8)return fail("mtime_model_exact_profile_mismatch");
 uintptr_t fvt=0,fowner=0,create=0;if(!word(out.model+0x18,out.factory)||!out.factory||!word(out.factory,fvt)||fvt!=image+0x5f0f778||!word(out.factory+8,fowner)||fowner!=view||!word(fvt+8,create)||create!=image+0x1ab94d0)return fail("factory_not_owned_by_exact_view");
 if(!word(out.model+0x10,out.store)||!out.store)return fail("own_store_not_cached_parent_routing_or_uninitialized_unknown");
 uintptr_t svt=0,observer=0,context=0;if(!word(out.store,svt))return fail("store_unreadable");
 if(svt==image+0x62ccb68)return fail("range_selection_not_event_selection");
 if(svt!=image+0x5ee1c68)return fail("unsupported_exact_native_selection_store");
 if(!word(out.store+0x20,observer)||observer!=view+0x68||!word(out.store+0x50,context)||context!=view+0x158)return fail("store_not_bound_to_exact_view_observer_context");
 uintptr_t embeddedVT=0;unsigned short embeddedMode=0;if(!word(out.store+0x28,embeddedVT)||embeddedVT!=image+0x5ede808||!read(out.store+0x3c,&embeddedMode,2)||embeddedMode!=0)return fail("ordinary_selection_embedded_list_lifetime_mode_not_zero");
 const uintptr_t ss[]={0,8,0x10,0x20,0xe0,0xf0,0x118,0x150};const uintptr_t sm[]={0x39c1910,0x39c19a0,0x39c19c0,0x19e75f0,0x374d4f0,0x374d550,0x374d650,0x19e7660};
 for(int i=0;i<8;++i){uintptr_t m=0;if(!word(svt+ss[i],m)||m!=image+sm[i])return fail("ordinary_store_methods_mismatch");}
 // No list traversal: +28 is a lazy derived cache, not the source of selected facts.
 uintptr_t vt2=0,model2=0,factory2=0,store2=0,owner2=0,obs2=0,ctx2=0;
 if(!word(view,vt2)||vt2!=out.viewVT||!word(view+0xa0,model2)||model2!=out.model||!word(model2+0x18,factory2)||factory2!=out.factory||!word(factory2+8,owner2)||owner2!=view||!word(model2+0x10,store2)||store2!=out.store||!word(store2+0x20,obs2)||obs2!=observer||!word(store2+0x50,ctx2)||ctx2!=context)return fail("selection_binding_changed_during_read");
 out.ordinaryMidiEvents=true;return true;
}
static bool sameFormalMidiSelectionBinding(const FormalMidiSelectionBinding&a,const FormalMidiSelectionBinding&b){return a.ordinaryMidiEvents&&b.ordinaryMidiEvents&&a.image==b.image&&a.view==b.view&&a.viewVT==b.viewVT&&a.model==b.model&&a.factory==b.factory&&a.store==b.store;}

template<class Read,class Get>static bool acquireFormalMidiSelectionBinding(uintptr_t image,uintptr_t view,Read read,Get getter,FormalMidiSelectionBinding&out,bool&nativeGetterCalled){
 nativeGetterCalled=false;if(bindFormalMidiSelectionStore(image,view,read,out))return true;
 if(!out.error||(strcmp(out.error,"own_model_not_cached_native_acquisition_not_performed")&&strcmp(out.error,"own_store_not_cached_parent_routing_or_uninitialized_unknown")))return false;
 nativeGetterCalled=true;uintptr_t returned=0;if(!getter(view,image+0x37915e0,returned)){out.ordinaryMidiEvents=false;out.error="formal_source_getter_not_executed";return false;}
 if(!bindFormalMidiSelectionStore(image,view,read,out))return false;
 if(!returned||returned!=out.store){out.ordinaryMidiEvents=false;out.error="formal_getter_return_not_exact_owned_store";return false;}return true;
}
