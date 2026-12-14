#pragma once
#include <stdint.h>
#include "native-project-activation-core.hpp"
#include <cstring>
#include <cwchar>
enum class ReceiptOwnerKind{RetainedRoot,RetainedCanonical,HistoryWitness,WeakCanonical,Unknown};
struct ReceiptOwnerSpec{const char*kind=nullptr;uint64_t receiptId=0,revision=0;uintptr_t instance=0;ReceiptOwnerKind ownership=ReceiptOwnerKind::Unknown;uintptr_t owner=0,reference=0,history=0,entry=0;int state=0;wchar_t label[256]{};};
struct ReceiptOwnerBinding{ReceiptOwnerSpec spec;uintptr_t resolvedRoot=0;const char*error=nullptr;};
struct ReceiptOwnerReport{ReceiptOwnerBinding rows[64]{};unsigned count=0;uintptr_t uniqueOwner=0;bool captureStable=false,complete=false,multipleOwners=false,overflow=false;const char*error=nullptr;};
static bool sameReceiptOwnerSpec(const ReceiptOwnerSpec&a,const ReceiptOwnerSpec&b){return a.kind&&b.kind&&!strcmp(a.kind,b.kind)&&a.receiptId==b.receiptId&&a.instance==b.instance&&a.revision==b.revision&&a.ownership==b.ownership&&a.owner==b.owner&&a.reference==b.reference&&a.history==b.history&&a.entry==b.entry&&a.state==b.state&&!wmemcmp(a.label,b.label,256);}
static bool sameReceiptOwnerCapture(const ReceiptOwnerReport&a,const ReceiptOwnerReport&b){if(a.captureStable!=b.captureStable||a.count!=b.count||a.overflow!=b.overflow||a.complete!=b.complete||a.uniqueOwner!=b.uniqueOwner||a.multipleOwners!=b.multipleOwners)return false;for(unsigned i=0;i<a.count;++i)if(!sameReceiptOwnerSpec(a.rows[i].spec,b.rows[i].spec)||a.rows[i].resolvedRoot!=b.rows[i].resolvedRoot)return false;return true;}
template<class Resolve>static bool bindReceiptOwners(const ReceiptOwnerSpec*specs,unsigned count,bool overflow,Resolve resolve,ReceiptOwnerReport&out){out={};out.count=count;out.overflow=overflow;out.captureStable=true;if(count>64||(!specs&&count)){out.count=0;out.error="receipt_owner_capacity";return false;}if(overflow){out.error="pending_receipt_inventory_overflow";return false;}bool all=true;for(unsigned i=0;i<count;++i){auto&r=out.rows[i];r.spec=specs[i];r.resolvedRoot=resolve(specs[i],r.error);if(!r.resolvedRoot){all=false;if(!r.error)r.error="receipt_owner_unproven";}else if(!out.uniqueOwner)out.uniqueOwner=r.resolvedRoot;else if(out.uniqueOwner!=r.resolvedRoot)out.multipleOwners=true;}out.complete=all;if(!count)out.error="no_pending_receipt_owner_recovery_needed";else if(!all)out.error="some_pending_receipt_owners_unproven";else if(out.multipleOwners)out.error="pending_receipts_have_multiple_project_owners";return count&&all&&!out.multipleOwners;}
static bool receiptOwnerRecoveryTarget(const ReceiptOwnerReport&r,uintptr_t target){return r.count&&r.complete&&!r.multipleOwners&&!r.overflow&&r.uniqueOwner&&r.uniqueOwner==target;}
enum class ReceiptDispatchDecision{RunLegacySync,SkipLegacySync,Refuse};
// Apply only while a known other-project receipt would be lost or overwritten.
// This is not a GUI focus restriction and it does not apply without such receipt.
static ReceiptDispatchDecision inactiveReceiptDispatchDecision(bool foreign,const char*op,bool currentOwnerResolution=false){if(!foreign)return ReceiptDispatchDecision::RunLegacySync;if(currentOwnerResolution)return ReceiptDispatchDecision::SkipLegacySync;if(op&&(!strncmp(op,"inspect_",8)||!strncmp(op,"list_",5)||!strncmp(op,"query_",6)||!strncmp(op,"convert_",8)||!strcmp(op,"status")||!strcmp(op,"transport_status")||!strcmp(op,"release_editor_event_selection")))return ReceiptDispatchDecision::SkipLegacySync;return ReceiptDispatchDecision::Refuse;}

template<class Base,class Capture>struct ReceiptOwnerRecoveryRuntime:Base{
 Capture capture;ReceiptOwnerReport initial,last;project_activation_candidate::Snapshot ownerRegistry;uintptr_t expectedOwner=0;
 bool readOwners(){if(!capture.profile(*this)){last={};last.error="unsupported_receipt_owner_binding_profile";return false;}return capture(*this,last,ownerRegistry);}
 bool prepare(uintptr_t target){expectedOwner=target;readOwners();initial=last;return last.captureStable&&receiptOwnerRecoveryTarget(initial,target);}
 NativeActivationPending pending(){readOwners();if(last.captureStable&&receiptOwnerRecoveryTarget(last,expectedOwner)&&sameReceiptOwnerCapture(initial,last))return {};NativeActivationPending p;p.add(true,"pending_receipt_owner_capture_changed_or_target_not_unique_owner");return p;}
};

template<class Ops>static uintptr_t resolveReceiptOwnerSpec(const ReceiptOwnerSpec&s,const project_activation_candidate::Snapshot&registry,Ops&ops,const char*&error){error=nullptr;
 if(!registry.available||registry.count<0||registry.count>64){error="fresh_registry_unavailable";return 0;}
 if(s.ownership==ReceiptOwnerKind::Unknown){error="receipt_did_not_capture_a_project_owner";return 0;}
 if(s.ownership==ReceiptOwnerKind::WeakCanonical){error="canonical_owner_token_not_retained_at_receipt_creation";return 0;}
 if(!s.owner){error="receipt_owner_identity_missing";return 0;}
 if(s.ownership==ReceiptOwnerKind::RetainedRoot){if(!s.reference||s.reference!=s.owner){error="retained_project_reference_does_not_match_owner_token";return 0;}unsigned hits=0;for(int i=0;i<registry.count;++i)hits+=registry.rows[i].root==s.owner;if(hits==1)return s.owner;error="retained_receipt_owner_not_in_fresh_open_registry";return 0;}
 if(s.ownership==ReceiptOwnerKind::RetainedCanonical){if(!s.reference||s.reference!=s.owner){error="canonical_project_reference_missing";return 0;}uintptr_t root=0;unsigned hits=0;for(int i=0;i<registry.count;++i){bool match=false;if(!ops.canonicalMatches(registry.rows[i].root,s.owner,match)){error="fresh_registry_root_standard_identity_qi_failed";return 0;}if(match){root=registry.rows[i].root;++hits;}}if(hits==1)return root;error=hits?"canonical_owner_matches_multiple_roots":"canonical_receipt_owner_not_in_fresh_open_registry";return 0;}
 if((s.reference&&s.reference!=s.entry)||!s.history||!s.entry||(s.state!=1&&s.state!=2)||!s.label[0]||!wmemchr(s.label,0,256)){error="receipt_has_no_valid_history_owner_witness";return 0;}
 unsigned hits=0;for(int i=0;i<registry.count;++i)hits+=registry.rows[i].root==s.owner;if(hits!=1){error="raw_receipt_owner_not_in_fresh_open_registry";return 0;}
 if(ops.historyMatches(s.owner,s.history,s.entry,s.label,s.state))return s.owner;error="fresh_project_history_top_label_state_does_not_witness_receipt_owner";return 0;
}
