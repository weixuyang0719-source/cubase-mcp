#pragma once
#include <cstdint>
namespace supported_dialog_cancel {
enum class Family {Unknown,Repeat,AudioImportOptions};
struct Request{uint32_t pid=0;uintptr_t root=0,hwnd=0;Family family=Family::Unknown;};
struct Fresh{uint32_t pid=0;uintptr_t root=0,scope=0,hwnd=0,owner=0,primary=0;Family family=Family::Unknown;bool ownerVerified=false,routingVerified=false,activeRootVerified=false;};
struct Result{bool ownerPinned=false,messageConstructed=false,ownerMessageSent=false,ownerVeto=false,scopeHandled=false,closeAttempted=false,closeReturned=false,accepted=false;int ownerResult=0;const char*error=nullptr;};
inline bool matches(const Request&r,const Fresh&f){return (r.family==Family::Repeat||r.family==Family::AudioImportOptions)&&r.pid&&r.root&&r.hwnd&&f.pid==r.pid&&f.root==r.root&&f.hwnd==r.hwnd&&f.family==r.family&&f.scope&&f.owner&&f.primary&&f.ownerVerified&&f.routingVerified&&f.activeRootVerified;}
inline bool same(const Fresh&a,const Fresh&b){return a.pid==b.pid&&a.root==b.root&&a.scope==b.scope&&a.hwnd==b.hwnd&&a.owner==b.owner&&a.primary==b.primary&&a.family==b.family&&a.ownerVerified==b.ownerVerified&&a.routingVerified==b.routingVerified&&a.activeRootVerified==b.activeRootVerified;}
template<class Ops>Result cancel(const Request&r,Ops&ops){Result out;Fresh before,again;if(r.family==Family::Unknown){out.error="unsupported_dialog_family";return out;}if(!ops.profile()){out.error="unsupported_dialog_cancel_profile";return out;}if(!ops.fresh(before)||!matches(r,before)){out.error="fresh_supported_dialog_binding_required";return out;}if(!ops.pinOwner(before)){out.error="formal_dialog_owner_pin_failed";return out;}out.ownerPinned=true;
 auto run=[&]{if(!ops.fresh(again)||!same(before,again)){out.error="dialog_changed_after_owner_pin";return;}if(!ops.constructMessage()){out.error="native_cancel_message_constructor_failed";return;}out.messageConstructed=true;out.ownerMessageSent=true;out.ownerResult=ops.notify(before);if(out.ownerResult==-1){out.ownerVeto=true;out.error="native_owner_cancel_veto";return;}if(!ops.fresh(again)||!same(before,again)){out.error="dialog_changed_after_owner_notification";return;}out.scopeHandled=ops.scopeCancel(before)==1;if(!out.scopeHandled){out.error="native_scope_cancel_unhandled";return;}out.closeAttempted=true;out.closeReturned=ops.close(before);out.accepted=out.closeReturned;if(!out.closeReturned)out.error="native_close_veto_or_unverified";};run();if(out.messageConstructed)ops.destroyMessage();ops.releaseOwner();return out;
}
}
