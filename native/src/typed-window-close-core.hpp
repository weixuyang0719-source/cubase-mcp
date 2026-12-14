#pragma once
#include <cstdint>
namespace semantic_typed_close {
struct Fresh{uint32_t pid=0;uintptr_t root=0,window=0,hwnd=0,primary=0,controller=0;unsigned family=0;bool formalWindow=false,projectVerified=false,exportIdle=false,exportStateKnown=false;};
struct Request{uint32_t pid=0;uintptr_t root=0,hwnd=0;unsigned family=0;};
struct Result{bool pinned=false,closeCalled=false,closeReturned=false,requestAccepted=false;const char*error=nullptr;};
inline bool same(const Fresh&a,const Fresh&z){return a.pid==z.pid&&a.root==z.root&&a.window==z.window&&a.hwnd==z.hwnd&&a.primary==z.primary&&a.controller==z.controller&&a.family==z.family&&a.formalWindow==z.formalWindow&&a.projectVerified==z.projectVerified&&a.exportIdle==z.exportIdle&&a.exportStateKnown==z.exportStateKnown;}
template<class Ops>Result run(const Request&r,Ops&ops){Result o;Fresh a,z;if(!r.pid||!r.root||!r.hwnd||(r.family!=1&&r.family!=2&&r.family!=3)){o.error="explicit_typed_close_request_required";return o;}if(!ops.profile()){o.error="unsupported_typed_close_profile";return o;}if(!ops.fresh(a)||a.pid!=r.pid||a.root!=r.root||a.hwnd!=r.hwnd||a.family!=r.family||!a.primary||!a.controller||!a.window||!a.formalWindow||!a.projectVerified){o.error="fresh_typed_window_owner_or_project_not_verified";return o;}if(r.family==2&&!a.exportStateKnown){o.error="audio_export_state_unknown_no_close_attempted";return o;}if(r.family==2&&!a.exportIdle){o.error="audio_export_active_no_close_or_cancel_attempted";return o;}if(r.family==3&&(!a.exportStateKnown||!a.exportIdle)){o.error="plugin_manager_scan_active_or_unknown_no_close_attempted";return o;}if(!ops.pin(a)){o.error="typed_owner_pin_failed";return o;}o.pinned=true;
 if(!ops.fresh(z)||!same(a,z)){o.error="typed_window_or_export_state_changed_after_pin";ops.release();return o;}
 o.closeCalled=true;o.closeReturned=ops.close(a);o.requestAccepted=o.closeReturned;if(!o.closeReturned)o.error="native_close_request_veto_or_not_ready";ops.release();return o;}
}
