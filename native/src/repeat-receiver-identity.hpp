#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
namespace repeat_receiver {
struct Pin{uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin pins[]={
{0x46aa630,::compat_pins::tokens.k1167}, // formal_receiver_install_leaf   (masked store into 0x77bf3d0 + next byte c3)
{0x47a65c2,::compat_pins::tokens.k1168}, // manager_install_receiver_subobject   (masked call-site whose target is the leaf + trailing [instruction signature])
{0x47a6431,::compat_pins::tokens.k1169}, // receiver_subobject_vtable   (masked lea pair targeting receiver vtable then service vtable)
{0x46ab460,::compat_pins::tokens.k1170}, // formal_GAction_sender   (table function-pair EXACT + sender_load sits at old 0x6a offset)
{0x46ab4ca,::compat_pins::tokens.k1171}, // sender_holder_and_slot0   (masked load from 0x77bf3d0 + trailing [instruction signature])
{0x47acb60,::compat_pins::tokens.k1172}, // interpret_dispatcher   (table function-pair EXACT + is slot0 of the receiver vtable)
};
struct Identity {bool ok=false;uintptr_t receiver=0,receiverVT=0,receiverMethod=0,service=0,serviceVT=0,receiverAfter=0;const char*error=nullptr;};
template<class Read> bool profile(uintptr_t b,Read read){unsigned char got[16];for(auto&p:pins)if(!read(b+p.rva,got,16)|| compat_pins::compare(got,p.bytes,16))return false;return true;}
template<class Read> Identity inspect(uintptr_t b,uintptr_t service,Read read){
 Identity r;r.service=service;
 if(!service){r.error="command_service_required";return r;}
 if(!read(b+0x77bf3d0,&r.receiver,8)||!r.receiver){r.error="formal_action_receiver_absent";return r;}
 if(!read(r.receiver,&r.receiverVT,8)||r.receiverVT!=b+0x65d4020){r.error="formal_action_receiver_role_mismatch";return r;}
 if(!read(r.receiverVT,&r.receiverMethod,8)||r.receiverMethod!=b+0x47acb60){r.error="formal_action_receiver_method_mismatch";return r;}
 if(r.receiver>UINTPTR_MAX-8||r.receiver+8!=service){r.error="formal_receiver_command_service_identity_mismatch";return r;}
 if(!read(service,&r.serviceVT,8)||r.serviceVT!=b+0x65d4028){r.error="command_service_role_mismatch";return r;}
 uintptr_t slots[9]={};const uintptr_t expected[]={0x47b3404,0x47b3098,0x47b3438,0x47ac000,0x47ac050,0x47ac2d0,0x47ac370,0x47ac070,0x47ac220}; // 15.0.30 service vtable slots 0..8, recaptured from .rdata 0x65d4028
 if(!read(r.serviceVT,slots,sizeof(slots))){r.error="command_service_vtable_unreadable";return r;}
 for(unsigned i=0;i<9;++i)if(slots[i]!=b+expected[i]){r.error="command_service_vtable_profile_mismatch";return r;}
 if(!read(b+0x77bf3d0,&r.receiverAfter,8)||r.receiverAfter!=r.receiver){r.error="formal_action_receiver_changed_during_snapshot";return r;}
 r.ok=true;return r;
}
}
