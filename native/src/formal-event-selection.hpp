#pragma once
#include <stdint.h>
struct FormalEventSelectionRead{uintptr_t primary=0,eventId=0;int family=0;bool selectedKnown=false,selected=false;const char*error=nullptr;};
template<class Read,class Getter>static bool readFormalEventSelection(uintptr_t image,uintptr_t primary,uintptr_t eventId,Read read,Getter getter,FormalEventSelectionRead&out){
 out={};out.primary=primary;out.eventId=eventId;auto fail=[&](const char*s){out.error=s;return false;};
 if(!primary||primary>~uintptr_t(0)-0x40||eventId!=primary+0x20)return fail("fresh_primary_generic_identity_mismatch");
 uintptr_t main=0,generic=0,typed=0;if(!read(primary,&main,8)||!read(eventId,&generic,8)||!read(primary+0x40,&typed,8))return fail("event_interface_triple_unreadable");
 // Formal selection IDs retain 2..6 (Note, CC, Program, Channel Pressure, Pitch Bend); 7/8 add Poly Pressure/SysEx reads.
 const uintptr_t triples[][3]={{0x5f3b8f8,0x5f3bcc8,0x5f3bdd0},{0x5f3d078,0x5f3d448,0x5f3d550},{0x5f3cab8,0x5f3ce88,0x5f3cf90},{0x5f3c4f8,0x5f3c8c8,0x5f3c9d0},{0x5f3d638,0x5f3da08,0x5f3db10},{0x5f3bf38,0x5f3c308,0x5f3c410},{0x5f3dbf8,0x5f3dfc8,0x5f3e0d0}};
 for(unsigned i=0;i<sizeof(triples)/sizeof(triples[0]);++i)if(main==image+triples[i][0]&&generic==image+triples[i][1]&&typed==image+triples[i][2])out.family=i+2;
 if(!out.family)return fail("unknown_exact_event_family_selection_unknown");
 uintptr_t set=0,get=0;if(!read(main+0x138,&set,8)||set!=image+0x31a5b90||!read(main+0x140,&get,8)||get!=image+0x31a5bb0)return fail("formal_event_selection_methods_mismatch");
 if(!getter(primary,get,out.selected))return fail("formal_selected_getter_not_executed");
 uintptr_t m=0,g=0,t=0;if(!read(primary,&m,8)||m!=main||!read(eventId,&g,8)||g!=generic||!read(primary+0x40,&t,8)||t!=typed)return fail("event_interfaces_changed_during_read");
 out.selectedKnown=true;return true;
}
