#pragma once
#include <cstdint>
#include <cstring>
#include "editor-unit-selection-views.hpp"
namespace project_part_selection {
struct Pin{uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin pins[]={
{0x3790bf8,::compat_pins::tokens.k1099}, // modern owner primary QI thunk
{0x28fcef6,::compat_pins::tokens.k1100}, // focus_primary_ctor
{0x28fcf00,::compat_pins::tokens.k1101}, // focus_owner_interface_ctor
{0x290a4b4,::compat_pins::tokens.k1102}, // owner_primary_QI_thunk
{0x47250a9,::compat_pins::tokens.k1103}, // base_owned_units_list_ctor
{0x388be29,::compat_pins::tokens.k1104}, // trackview_primary_ctor
{0x388be3e,::compat_pins::tokens.k1105}, // trackview_observer_ctor
{0x388be54,::compat_pins::tokens.k1106}, // trackview_context_ctor
{0x388c3d4,::compat_pins::tokens.k1107}, // trackview_factory_owner_ctor
{0x31a5bb0,::compat_pins::tokens.k1108}, // formal_event_selected_getter
};
template<class Read>bool profile(uintptr_t b,Read read){unsigned char bytes[16];for(auto&p:pins)if(!read(b+p.rva,bytes,16)|| compat_pins::compare(bytes,p.bytes,16))return false;return true;}
struct PartFlag{bool known=false,selected=false;const char*error=nullptr;};
template<class Read,class Get>PartFlag partFlag(uintptr_t b,uintptr_t primary,uintptr_t generic,Read read,Get getter){
 PartFlag r;uintptr_t vt=0,gvt=0,fn=0,after=0;
 if(!primary||primary>UINTPTR_MAX-0x20||generic!=primary+0x20||!read(primary,&vt,8)||vt!=b+0x5f3f960||!read(generic,&gvt,8)||gvt!=b+0x5f3fd10){r.error="fresh_concrete_part_primary_generic_role_mismatch";return r;}
 if(!read(vt+0x140,&fn,8)||fn!=b+0x31a5bb0){r.error="part_formal_selected_getter_mismatch";return r;}
 if(!getter(primary,fn,r.selected)){r.error="part_formal_selected_getter_failed";return r;}
 if(!read(primary,&after,8)||after!=vt||!read(generic,&after,8)||after!=gvt){r.error="part_role_changed_after_selected_query";return r;}
 r.known=true;return r;
}
struct OwnedUnits{uintptr_t primary=0,current=0;UnitOwnedList units;bool complete=false;const char*error=nullptr;};
template<class Read>OwnedUnits readFocusOwnedUnits(uintptr_t b,uintptr_t primary,Read read){
 OwnedUnits r;r.primary=primary;uintptr_t vt=0,ownerVT=0,after=0;
 if(!primary||!read(primary,&vt,8)||vt!=b+0x60f5ec8||!read(primary+0x10,&ownerVT,8)||ownerVT!=b+0x60f6150){r.error="not_exact_focus_controller_aware_time_editor";return r;}
 if(!read(primary+0x2a8,&r.current,8)||!readUnitExactCmList(b,primary+0x280,read,r.units)){r.error="focus_owned_edit_unit_list_unreadable";return r;}
 unsigned hits=0;for(int i=0;i<r.units.count;++i)hits+=r.units.rows[i].object==r.current;
 if(r.current&&hits!=1){r.error="focus_current_unit_not_unique_member";return r;}
 if(!read(primary,&after,8)||after!=vt||!read(primary+0x2a8,&after,8)||after!=r.current){r.error="focus_owned_unit_source_changed";return r;}
 r.complete=true;return r;
}
struct TrackMetadata{uintptr_t view=0,model=0,factory=0,store=0,storeVT=0;unsigned flags=0,mode=0;int cachedCount=-1;bool role=false,ownerBinding=false;const char*error=nullptr;};
template<class Read>TrackMetadata trackMetadata(uintptr_t b,uintptr_t view,Read read){
 TrackMetadata r;r.view=view;uintptr_t vt=0,v=0;
 auto fail=[&](const char*s){r.error=s;return r;};
 if(!view||!read(view,&vt,8)||vt!=b+0x62e7038)return fail("not_exact_PTrackViewList");
 const uintptr_t off[]={0x30,0xb0,0x3a0,0x3a8,0x3d0};const uintptr_t fn[]={0x38bec30,0x3891a30,0x388c3b0,0x37d8b20,0x37915e0};
 for(unsigned i=0;i<5;++i)if(!read(vt+off[i],&v,8)||v!=b+fn[i])return fail("PTrackViewList_formal_method_profile_mismatch");
 if(!read(view+0x68,&v,8)||v!=b+0x62e78d8||!read(view+0x158,&v,8)||v!=b+0x62e7958)return fail("PTrackViewList_observer_context_role_mismatch");r.role=true;
 if(!read(view+0xa0,&r.model,8)||!r.model)return fail("track_model_not_cached_no_factory_called");
 if(!read(r.model,&v,8)||v!=b+0x62d4d78||!read(r.model+8,&r.flags,4)||!read(r.model+0x20,&r.mode,4))return fail("track_model_role_mismatch");
 if(!read(r.model+0x18,&r.factory,8)||!r.factory||!read(r.factory,&v,8)||v!=b+0x62e8ce0||!read(r.factory+8,&v,8)||v!=view)return fail("track_factory_owner_mismatch");
 if(!read(r.model+0x10,&r.store,8)||!r.store)return fail("track_store_not_cached_no_factory_called");
 if(!read(r.store,&r.storeVT,8)||r.storeVT!=b+0x62e7ab8)return fail("track_store_is_range_or_unsupported_not_ordinary_Part_selection");
 if(!read(r.store+0x20,&v,8)||v!=view+0x68||!read(r.store+0x10,&r.cachedCount,4))return fail("track_store_observer_binding_mismatch");
 // +10 is a cached native count, not authoritative unless native invalidation flags/cache pipeline are resolved.
 uintptr_t model2=0,store2=0;if(!read(view+0xa0,&model2,8)||model2!=r.model||!read(r.model+0x10,&store2,8)||store2!=r.store)return fail("track_selection_binding_changed");r.ownerBinding=true;return r;
}
}
