#pragma once
#include <cstdint>
namespace standard_dialog_action {
struct Fresh{uint32_t pid=0;uintptr_t root=0,scope=0,hwnd=0,owner=0;bool exactRepeat=false,currentRoutingScopeVerified=false,projectVerified=false;};
struct Request{uint32_t pid=0;uintptr_t root=0,hwnd=0;};
struct Result{bool ownerPinned=false,messageConstructed=false,ownerMessageSent=false,ownerVeto=false,scopeHandled=false,closeAttempted=false,closeReturned=false,requestAccepted=false;int ownerResult=0;const char*error=nullptr;bool windowGoneVerified=false,musicUnchangedVerified=false;};
inline bool same(const Fresh&a,const Fresh&b){return a.pid==b.pid&&a.root==b.root&&a.scope==b.scope&&a.hwnd==b.hwnd&&a.owner==b.owner&&a.exactRepeat==b.exactRepeat&&a.currentRoutingScopeVerified==b.currentRoutingScopeVerified&&a.projectVerified==b.projectVerified;}
inline bool matches(const Fresh&s,const Request&r){return r.pid&&r.root&&r.hwnd&&s.pid==r.pid&&s.root==r.root&&s.hwnd==r.hwnd&&s.scope&&s.owner&&s.exactRepeat&&s.currentRoutingScopeVerified&&s.projectVerified;}
// Derived from the original modal-cancel branch. Formal receiver replaces its raw
// result-flag store; no arbitrary message/action is accepted by this helper.
// No proof of actual cancellation is produced here: observe after UI callback returns.
template<class Ops>Result cancelRepeat(const Request&r,Ops&ops){Result out;Fresh before,again;if(!ops.profile()){out.error="unsupported_cancel_binary_profile";return out;}if(!ops.fresh(before)||!matches(before,r)){out.error="fresh_repeat_modal_owner_not_verified";return out;}if(!ops.pinOwner(before)){out.error="repeat_owner_pin_failed";return out;}out.ownerPinned=true;
 auto run=[&](){if(!ops.fresh(again)||!same(before,again)){out.error="repeat_modal_changed_after_owner_pin";return;}if(!ops.constructCancelMessage()){out.error="native_message_constructor_failed";return;}out.messageConstructed=true;
 out.ownerMessageSent=true;out.ownerResult=ops.dispatchOwner(before);if(out.ownerResult==-1){out.ownerVeto=true;out.error="native_modal_cancel_owner_veto";return;}
 if(!ops.fresh(again)||!same(before,again)){out.error="repeat_modal_changed_after_cancel_notification";return;}
 out.scopeHandled=ops.dispatchScopeCancel(before)==1;if(!out.scopeHandled){out.error="native_modal_cancel_scope_not_handled";return;}
 out.closeAttempted=true;out.closeReturned=ops.closeScope(before);out.requestAccepted=out.closeReturned;if(!out.closeReturned)out.error="native_close_request_veto_or_unverified";
 };
 run();if(out.messageConstructed)ops.destroyMessage();ops.releaseOwner();return out;
}
}
