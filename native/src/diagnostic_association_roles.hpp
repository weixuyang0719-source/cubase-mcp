#pragma once
#include <cstdint>
struct DiagnosticAssociationContextRoles {
    uintptr_t context=0, anchor20=0, held28=0, owner30=0;
};
// Child construction copies anchor20 from parent and replaces held28 with child.
// An editor root context instead starts anchor20=held28=the opened Part.
static const char* diagnosticValidateFreshChildRoles(const DiagnosticAssociationContextRoles& child,
        const DiagnosticAssociationContextRoles& parent, uintptr_t partPrimary) {
    if(!child.context||!parent.context||!partPrimary) return "missing_role_identity";
    if(!child.anchor20||child.anchor20!=parent.anchor20) return "child_anchor_not_inherited_from_parent";
    if(child.held28!=partPrimary) return "child_held_part_not_fresh_primary";
    if(!child.owner30) return "child_owner_missing";
    return nullptr;
}
static const char* diagnosticValidateViewPartRoles(const DiagnosticAssociationContextRoles& view,
        const DiagnosticAssociationContextRoles& child, uintptr_t partPrimary) {
    if(!view.context||!partPrimary) return "missing_view_identity";
    if(view.anchor20!=partPrimary) return "view_anchor_not_fresh_part";
    if(view.held28!=partPrimary) return "view_held_part_not_fresh_part";
    if(!view.owner30||view.owner30!=child.owner30) return "view_parent_owner_mismatch";
    return nullptr;
}
