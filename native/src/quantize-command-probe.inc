#include "bridge-edit-ambient.hpp"
// After quantize-content-operation.inc. Diagnostic ONLY: there is no Interpret branch.
namespace quantize_command_probe {
static bool parse(const char*s,piano_tool_native::Request&r){unsigned long long root=0,hwnd=0;int n=0;
 if(!s||strlen(s)>2048||sscanf(s,"expected_pid=%u:expected_active_root=%llx:hwnd=%llx:expected_current_tool=%15[a-z]:%n",&r.pid,&root,&hwnd,r.expected,&n)!=4||!n||!r.pid||!root||!hwnd||piano_tool::stateIndex(r.expected)<0)return false;
 r.root=root;r.hwnd=hwnd;return parseFormalEditorSelectionRequest(s+n,false,r.selection)&&r.selection.scope==FormalSelectionScope::ExplicitPart;
}
struct Pin {uintptr_t rva;const unsigned char (&bytes)[16];};
// Actual PE source and complete callsite evidence are retained with the candidate.
static const Pin pins[]={
 {0x3783890,::compat_pins::tokens.k967},
 {0x1af0db0,::compat_pins::tokens.k1124},
 {0x4762560,::compat_pins::tokens.k1125},
};
struct MessageRole {uintptr_t vtable,message;};
static constexpr MessageRole mtimeRole{0x62c53c8,0x3783890};
static constexpr MessageRole mkeyRole{0x5f17160,0x1af0db0};
static constexpr MessageRole windowRole{0x5fb6f60,0x4762560};
static bool profile(uintptr_t b){unsigned char bytes[16];for(auto&p:pins)if(!nativeWindowContextRead(b+p.rva,bytes,16)|| compat_pins::compare(bytes,p.bytes,16))return false;
 uintptr_t v=0;return nativeWindowContextRead(b+mtimeRole.vtable+0xb0,&v,8)&&v==b+mtimeRole.message&&nativeWindowContextRead(b+mkeyRole.vtable+0xb0,&v,8)&&v==b+mkeyRole.message&&nativeWindowContextRead(b+windowRole.vtable+0xb0,&v,8)&&v==b+windowRole.message;
}
static bool role(uintptr_t b,uintptr_t recipient,uintptr_t vtRva,uintptr_t methodRva){uintptr_t vt=0,fn=0;return recipient&&nativeWindowContextRead(recipient,&vt,8)&&vt==b+vtRva&&nativeWindowContextRead(vt+0xb0,&fn,8)&&fn==b+methodRva;}
struct Lease {BridgeUnknown*p=nullptr;~Lease(){if(p)p->release();}};
struct Row {const char*recipientRole=nullptr,*command=nullptr;uintptr_t recipient=0,vt=0,fn=0;int can=0;unsigned released=0;bool called=false;const char*error=nullptr;};
static Row canOnly(direct_piano_action::Native&guard,const char*label,uintptr_t recipient,uintptr_t vt,uintptr_t fn,const char*command){
 Row out;out.recipientRole=label;out.command=command;out.recipient=recipient;out.vt=vt;out.fn=fn;
 if(!guard.fresh()||!role(guard.image,recipient,vt,fn)){out.error="fresh_owned_recipient_role_required";return out;}
 void*storage=guard.allocate();if(!storage){out.error="GAction_allocation_failed";return out;}
 repeat_action_native::State state{guard.image};void*action=repeat_action_native::construct(&state,storage,"Quantize Category",command);
 if(action!=storage||!guard.role(action)){out.error="detached_GAction_role_mismatch_no_unknown_release";return out;}
 alignas(16)unsigned char message[0x40]{};
 using Ctor=void*(*)(void*,const char*);using Put=bool(*)(void*,const char*,void*,bool);using Dtor=void(*)(void*);using Handler=int(*)(void*,void*);
 void*p=((Ctor)(guard.image+0x4555d10))(message,"CanInterpret");
 if(p!=message){out.error="CanInterpret_Message_constructor_failed";out.released=guard.release(action);return out;}
 bool attached=((Put)(guard.image+0x4555e70))(message+0x18,"Action",action,false);
 if(attached&&guard.fresh()&&role(guard.image,recipient,vt,fn)){out.called=true;out.can=((Handler)(guard.image+fn))((void*)recipient,message);}
 else out.error="borrowed_Action_or_fresh_recipient_failed";
 ((Dtor)(guard.image+0x4555db0))(message);out.released=guard.release(action);
 if(out.released&&!out.error)out.error="CanInterpret_retained_detached_Action";
 if(!guard.fresh()&&!out.error)out.error="owned_context_changed_after_CanInterpret";
 return out;
}
}
static void inspectQuantizeCommandRecipients(FILE*f,const char*argument){using namespace quantize_command_probe;
 piano_tool_native::Request req;if(!quantize_command_probe::parse(argument,req)){controlError(f,"explicit_current_Piano_context_required_for_CanInterpret_probe");return;}
 piano_tool_native::Capture context(req);direct_piano_action::Native guard(context);
 if(!guard.acquire()||!profile(guard.image)){controlError(f,guard.error?guard.error:"quantize_recipient_probe_binary_profile_mismatch");return;}
 unsigned char iid[16];memcpy(iid,(void*)(guard.image+0x7794438),16);auto source=context.original;
 Lease unit,window;
 if(((BridgeUnknown*)(source.unit+0x10))->query(iid,(void**)&unit.p)!=OK||!unit.p||(uintptr_t)unit.p!=source.unit||
    ((BridgeUnknown*)source.window)->query(iid,(void**)&window.p)!=OK||!window.p||(uintptr_t)window.p!=source.window){controlError(f,"formal_owned_MKey_and_UWindow_primary_leases_required");return;}
 auto before=std::make_unique<part_geometry::Frame>();auto after=std::make_unique<part_geometry::Frame>();auto image=(const unsigned char*)guard.image;
 const char*error=nullptr;void*history=checkedProjectHistory(context.projectPin,&error);void*entry=history?bridge_edit::top<void*(*)(void*)>(history):nullptr;
 auto selection=std::make_unique<FormalEditorSelectionSession>();
 if(!history||!selection->initialize(req.selection,false)||!selection->allKnown||!selection->fullPayload||!selection->captureAfter()||
    !part_geometry::capture(context.projectPin,guard.baseline.graph[5],image,*before)){controlError(f,error?error:"complete_known_music_and_selection_probe_baseline_required");return;}
 // The verified current Part ID is part of Capture's independent eleven-tool state graph.
 Row rows[6]{};unsigned count=0;bool stopped=false;
 const char*commands[]={"Quantize","Undo Quantize"};
 for(unsigned c=0;c<2&&!stopped;++c){
  rows[count++]=canOnly(guard,"retained_MTime_primary_Message",(uintptr_t)guard.ownerPin,quantize_command_probe::mtimeRole.vtable,quantize_command_probe::mtimeRole.message,commands[c]);stopped=rows[count-1].error!=nullptr;
  if(!stopped){rows[count++]=canOnly(guard,"retained_current_MKey_primary_Message",(uintptr_t)unit.p,quantize_command_probe::mkeyRole.vtable,quantize_command_probe::mkeyRole.message,commands[c]);stopped=rows[count-1].error!=nullptr;}
  if(!stopped){rows[count++]=canOnly(guard,"retained_exact_UWindow_Message",(uintptr_t)window.p,quantize_command_probe::windowRole.vtable,quantize_command_probe::windowRole.message,commands[c]);stopped=rows[count-1].error!=nullptr;}
 }
 bool music=part_geometry::capture(context.projectPin,guard.baseline.graph[5],image,*after)&&part_geometry::same(*before,*after);
 bool selected=selection->captureAfter()&&formalKnownSelectionEqual(selection->all,selection->afterAll,selection->rowCount);
 bool historySame=checkedProjectHistory(context.projectPin,&error)==history&&bridge_edit::top<void*(*)(void*)>(history)==entry;
 bool fresh=guard.fresh();fprintf(f,"\"ok\":%s,\"read_only\":true,\"Interpret_called\":false,\"submitted\":false,\"history_command_called\":false,\"action_category\":\"Quantize Category\",\"native_reset_command\":\"Undo Quantize\",\"obsolete_Reset_Quantize_command_used\":false,\"same_music_frame\":%s,\"same_known_selection\":%s,\"same_history_entry\":%s,\"same_owned_Piano_context\":%s,\"configuration_binding_verified\":false,\"configuration_lifetime\":\"current_panel_values_are_not_assumed_to_be_active_quantizer_configuration\",\"downstream_receiver_target_fixed_verified\":false,\"recipients\":[",!stopped&&music&&selected&&historySame&&fresh?"true":"false",music?"true":"false",selected?"true":"false",historySame?"true":"false",fresh?"true":"false");
 for(unsigned i=0;i<count;++i){auto&r=rows[i];if(i)fputc(',',f);fputs("{\"role\":",f);jsonString(f,r.recipientRole);fputs(",\"command\":",f);jsonString(f,r.command);fprintf(f,",\"recipient_token\":\"%llx\",\"vtable_rva\":\"%llx\",\"Message_method_rva\":\"%llx\",\"CanInterpret_called\":%s,\"CanInterpret_raw\":%d,\"Action_release_raw\":%u,\"error\":",(unsigned long long)r.recipient,(unsigned long long)r.vt,(unsigned long long)r.fn,r.called?"true":"false",r.can,r.released);jsonString(f,r.error);fputc('}',f);}fputs("]}",f);
}
