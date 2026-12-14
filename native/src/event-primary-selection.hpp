#pragma once
#include "formal-event-selection.hpp"
struct EventPrimarySelectionRead{
 uintptr_t primary=0,generic=0;
 bool selected=false,known=false,qualificationRequired=false;
 int formalFamily=0;
 const char*error=nullptr;
};
template<class Read,class Getter>static bool readTypedEventPrimarySelection(uintptr_t image,uintptr_t primary,uintptr_t generic,int family,Read read,Getter getter,EventPrimarySelectionRead&out){
 out={};out.primary=primary;out.generic=generic;
 // Existing Note/CC rows must continue to agree with their independently qualified payload.
 const bool typed=family==2||family==3;
 FormalEventSelectionRead formal;
 auto allowed=[&](){return typed?formal.family==family:family==0&&formal.family>=4&&formal.family<=6;};
 auto scopedGetter=[&](uintptr_t object,uintptr_t method,bool&value){
  return allowed()&&getter(object,method,value);
 };
 bool known=readFormalEventSelection(image,primary,generic,read,scopedGetter,formal);
 out.formalFamily=formal.family;out.qualificationRequired=typed||allowed();
 if(!known){
  out.error=out.qualificationRequired?formal.error:"unknown_event_family_selection_unknown";
  return false;
 }
 out.known=true;out.selected=formal.selected;return true;
}
