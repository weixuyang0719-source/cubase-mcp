#pragma once
#include "editor-unit-selection-views.hpp"
#include "project-arrange-pins.hpp"
namespace project_arrange_views {
template<class Read>bool profile(uintptr_t b,Read read){unsigned char v[40]{};for(const auto&p:pins)if(!read(b+p.rva,v,p.size)|| compat_pins::compare(v,p.bytes,p.size))return false;return true;}
// Exact PArrangeController owned view list. No context-index or cross-window inference.
template<class Read>bool read(uintptr_t b,uintptr_t unit,uintptr_t owner,Read copy,UnitOwnedList&out,const char*&error){out={};error=nullptr;auto fail=[&](const char*s){error=s;return false;};if(!profile(b,copy))return fail("PArrange_original_inheritance_profile_mismatch");uintptr_t vt=0,p=0,ownerVT=0,secondary=0;
 if(!unit||unit>UINTPTR_MAX-0x68||!owner||!copy(unit,&vt,8)||vt!=b+0x60f4a68||!copy(owner,&ownerVT,8)||ownerVT!=b+0x60f5ec8||!copy(owner+0x10,&secondary,8)||secondary!=b+0x60f6150)return fail("exact_PArrange_Focus_owner_roles_required");
 const uintptr_t off[]={0x30,0x158,0x170,0x178};const uintptr_t fn[]={0x2908b00,0x4729280,0x19fecd0,0x28f0900};for(unsigned i=0;i<4;++i)if(!copy(vt+off[i],&p,8)||p!=b+fn[i])return fail("PArrange_formal_method_profile_mismatch");
 if(!copy(unit+0x28,&p,8)||p!=owner)return fail("PArrange_owner_backreference_mismatch");
 if(!readUnitExactCmList(b,unit+0x38,copy,out))return fail(out.error);
 UnitOwnedList again;if(!readUnitExactCmList(b,unit+0x38,copy,again)||again.count!=out.count)return fail("PArrange_view_source_changed");for(int i=0;i<out.count;++i)if(again.rows[i].object!=out.rows[i].object||again.rows[i].vtable!=out.rows[i].vtable)return fail("PArrange_view_members_changed");
 if(!copy(unit,&p,8)||p!=vt||!copy(unit+0x28,&p,8)||p!=owner||!copy(owner,&p,8)||p!=ownerVT)return fail("PArrange_owner_or_unit_changed");return true;}
}
template<class Read>bool readProjectRoutingUnitViews(uintptr_t b,uintptr_t unit,uintptr_t owner,Read copy,UnitOwnedList&out,const char*&error){uintptr_t vt=0;out={};error=nullptr;if(!copy(unit,&vt,8)){error="routing_unit_unreadable";return false;}if(vt==b+0x60f4a68)return project_arrange_views::read(b,unit,owner,copy,out,error);EditorUnitSelectionViews graph;if(!readEditorUnitSelectionViews(b,unit,owner,copy,graph)){error=graph.error;return false;}out=graph.views;return true;}
