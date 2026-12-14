#pragma once
#include <cstdint>
#include <cstring>
namespace repeat_recipient {
struct Pin{uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin pins[]={
{0x47407ae,::compat_pins::tokens.k1173}, // manager_interface_ctor   (masked search; lea target == router vtable 0x65ca0c8; delta matches leaves)
{0x4743bd0,::compat_pins::tokens.k1174}, // priority2_getter_leaf   (table; bytes identical)
{0x4743bf0,::compat_pins::tokens.k1175}, // priority1_getter_leaf   (table; bytes identical)
{0x47acb8a,::compat_pins::tokens.k1176}, // handler_priority1_interface   (exact 16-byte search + 0x9d pair distance preserved)
{0x47acc27,::compat_pins::tokens.k1177}, // handler_priority2_interface   (exact 16-byte search + 0x9d pair distance preserved)
};
template<class Read>bool profile(uintptr_t b,Read read){unsigned char bytes[16];for(auto&p:pins)if(!read(b+p.rva,bytes,16)|| compat_pins::compare(bytes,p.bytes,16))return false;return true;}
struct Result{bool ok=false;uintptr_t manager=0,interfaceVT=0,windows[2]{};int rows[2]={-1,-1};bool duplicate=false;const char*error=nullptr;};
// priority0 is formal handler slot10, priority1 slot9. Known rows must come from same fresh acquire.
template<class Read,class Rows>Result inspect(uintptr_t b,Read read,const Rows&known,unsigned count){
 Result r;uintptr_t vt=0,slots[2]={},after=0;
 if(!read(b+0x77c0740,&r.manager,8)||!r.manager||!read(r.manager,&vt,8)||vt!=b+0x65c9b08){r.error="formal_window_manager_role_mismatch";return r;}
 if(!read(r.manager+0x88,&r.interfaceVT,8)||r.interfaceVT!=b+0x65ca0c8){r.error="formal_window_router_interface_mismatch";return r;}
 if(!read(r.interfaceVT+0x48,slots,16)||slots[0]!=b+0x4743bd0||slots[1]!=b+0x4743bf0){r.error="formal_window_router_getter_profile_mismatch";return r;}
 if(!read(r.manager+0x108,&r.windows[0],8)||!read(r.manager+0xf8,&r.windows[1],8)){r.error="formal_window_recipient_unreadable";return r;}
 for(unsigned i=0;i<2;++i){if(!r.windows[i])continue;for(unsigned j=0;j<count;++j)if(known[j].window==r.windows[i]){if(r.rows[i]>=0){r.error="formal_window_recipient_ambiguous_in_fresh_list";return r;}r.rows[i]=(int)j;}if(r.rows[i]<0){r.error="formal_window_recipient_not_in_fresh_list";return r;}}
 if(!read(b+0x77c0740,&after,8)||after!=r.manager){r.error="formal_window_manager_changed";return r;}
 uintptr_t p[2]={};if(!read(r.manager+0x108,&p[0],8)||!read(r.manager+0xf8,&p[1],8)||p[0]!=r.windows[0]||p[1]!=r.windows[1]){r.error="formal_window_recipients_changed";return r;}
 r.duplicate=r.windows[0]&&r.windows[0]==r.windows[1];r.ok=true;return r;
}
}
