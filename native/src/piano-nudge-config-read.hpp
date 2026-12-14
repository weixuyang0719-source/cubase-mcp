#pragma once
#include <string>
#include "piano-nudge-core.hpp"
#include "piano-nudge-pins.hpp"
// Original retained MTime getter/settingsMenu interface. No cache prepare,
// observer, preference writer, command or musical transaction is called here.
namespace piano_nudge_config_read {
// MTime::getNudgeController reads this field; its instruction is checked by profile().
static constexpr uintptr_t controllerOffset = 0x338;
struct State {
 uintptr_t mtime=0,controller=0,value=0,menu=0;
 piano_nudge_core::Model model;
 int count=0,cachedValue=0;
 unsigned flags=0;
 bool available=false;
 const char*error="Nudge_model_not_captured";
};
inline bool same(const State&a,const State&b){return a.available&&b.available&&a.mtime==b.mtime&&a.controller==b.controller&&a.value==b.value&&a.menu==b.menu&&a.count==b.count&&a.cachedValue==b.cachedValue&&a.flags==b.flags&&piano_nudge_core::same(a.model,b.model);}
template<class Read> State once(uintptr_t b,uintptr_t mtime,Read read){
 State s;s.mtime=mtime;uintptr_t vt=0,fn=0,owner=0;int id=0;
 if(!mtime||!piano_nudge_pins::profile(b,read)||!read(mtime,&vt,8)||vt!=b+0x62c53c8){s.error="Nudge_formal_MTime_profile_mismatch";return s;}
 s.controller=((uintptr_t(*)(void*))(b+0x3792470))((void*)mtime);
 if(!s.controller||!read(s.controller,&vt,8)||vt!=b+0x62c8f50||!read(s.controller+0x10,&vt,8)||vt!=b+0x62c9018||!read(vt+0x20,&fn,8)||fn!=b+0x37b4040){s.error="Nudge_original_controller_roles_mismatch";return s;}
 ((BridgeUnknown*)s.controller)->addRef();
 struct Pin{uintptr_t p;~Pin(){((BridgeUnknown*)p)->release();}}pin{s.controller};
 s.value=((uintptr_t(*)(void*,const char*))fn)((void*)(s.controller+0x10),"settingsMenu");
 if(!s.value||!read(s.value,&vt,8)||vt!=b+0x65bf000||!read(s.value+0x24,&id,4)||id!=14||!read(s.value+0x28,&owner,8)||owner!=s.controller||!read(s.value+0x58,&s.menu,8)||!s.menu){s.error="Nudge_settingsMenu_original_owner_binding_mismatch";return s;}
 if(!read(s.controller+0xc0,s.model.cells,sizeof(s.model.cells))||!read(s.controller+0xf8,&s.model.link,1)||!read(s.controller+0xf9,&s.model.follow,1)||s.model.link>1||s.model.follow>1||!read(s.controller+0xfc,&s.count,4)||s.count<0||s.count>999||!read(s.value+0x40,&s.cachedValue,4)||!read(s.value+0x20,&s.flags,4)){s.error="Nudge_complete_model_unreadable";return s;}
 uintptr_t fresh=0;if(!read(mtime+controllerOffset,&fresh,8)||fresh!=s.controller){s.error="Nudge_controller_replaced_during_capture";return s;}
 s.available=true;s.error=nullptr;return s;
}
template<class Read> State capture(uintptr_t b,uintptr_t mtime,Read read){auto a=once(b,mtime,read),z=once(b,mtime,read);if(!same(a,z)){a.available=false;a.error="Nudge_two_complete_model_reads_not_equal";}return a;}
inline std::string bytes(const State&s){std::string out;auto add=[&](const auto&x){out.append((const char*)&x,sizeof(x));};add(s.available);if(s.available){add(s.mtime);add(s.controller);add(s.value);add(s.menu);for(auto c:s.model.cells)add(c);add(s.model.link);add(s.model.follow);add(s.count);add(s.cachedValue);add(s.flags);}return out;}
}
