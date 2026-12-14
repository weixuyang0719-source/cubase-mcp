#pragma once
#include <cstdint>
struct AssociationContextRolesV3 {
 uintptr_t context=0,anchor20=0,held28=0,owner30=0;
};
static const char* validateFreshChildRolesV3(const AssociationContextRolesV3& child,
 const AssociationContextRolesV3& parent,uintptr_t part){
 if(!child.context||!parent.context||!part)return "missing_role_identity";
 if(!child.anchor20||child.anchor20!=parent.anchor20)return "child_anchor_not_inherited_from_parent";
 if(child.held28!=part)return "child_held_part_not_fresh_primary";
 if(!child.owner30)return "child_owner_missing";
 return nullptr;
}
static const char* validateViewPartRolesV3(const AssociationContextRolesV3& view,
 const AssociationContextRolesV3& child,uintptr_t part){
 if(!view.context||!part)return "missing_view_identity";
 if(!view.anchor20||view.anchor20!=child.anchor20)return "view_inherited_anchor_mismatch";
 if(view.held28!=part||child.held28!=part)return "view_d8_held_part_not_fresh_primary";
 if(!view.owner30||view.owner30!=child.owner30)return "view_parent_owner_mismatch";
 return nullptr;
}
