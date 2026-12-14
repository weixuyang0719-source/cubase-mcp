#pragma once
#include "semantic-window-interface.hpp"
namespace semantic_formal_owner {
// Updates no raw state/platform fields. decoded means interface observation, NOT field layout.
template<class Row,class Diagnostic,class Read,class Type,class Owner,class Handle,class Validate,class Supported>
Diagnostic discover(Row&row,bool freshMember,Diagnostic d,Read read,Type type,Owner owner,Handle handle,Validate valid,Supported supported){
 auto s=semantic_window_interface::inspect(row.window,row.windowVt,freshMember,read,type,owner,handle,valid);
 d.decoded=false;d.ownerPresenceKnown=s.ownerKnown;d.formalTypeKnown=s.typeKnown;d.formalIsUWindow=s.isUWindow;d.formalStable=s.stable;d.formalHwndVerified=s.hwndVerified;d.formalHwnd=s.hwnd;d.hwndBound=s.hwndVerified;d.ownerSupported=false;
 // Stale raw fields must never authorize QI after a failed formal observation.
 row.owner=0;row.ownerVt=0;
 if(!s.typeKnown||!s.isUWindow||!s.stable||!s.ownerKnown||!s.hwndVerified){d.reason=s.error?s.error:"formal_owner_snapshot_unavailable";return d;}
 row.owner=s.owner;row.ownerVt=s.ownerVT;d.decoded=true;d.ownerSupported=s.owner&&supported(s.ownerVT);
 d.reason=!s.owner?"formal_UWindow_owner_null":d.ownerSupported?"formal_UWindow_owner_HWND_typed_role_observed":"formal_UWindow_owner_role_not_in_typed_catalog";return d;
}
}
