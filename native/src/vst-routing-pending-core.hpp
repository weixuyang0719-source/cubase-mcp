#pragma once
#include "receipt-owner-recovery-core.hpp"
namespace vst_instrument_routing {
// Raw pending inventory remains visible; only exact retained same-project load receipts compose.
static bool pendingLoadsQualified(const ReceiptOwnerReport&p,uintptr_t root){
 if(!p.captureStable||p.overflow||!p.complete||p.multipleOwners||p.count>64)return false;
 if(!p.count)return true;
 if(p.uniqueOwner!=root)return false;
 for(unsigned i=0;i<p.count;++i){auto&r=p.rows[i];auto&s=r.spec;
  if(!s.kind||strcmp(s.kind,"instrument_load_retained_receipt")||!s.receiptId||s.ownership!=ReceiptOwnerKind::RetainedCanonical||!s.owner||s.reference!=s.owner||r.resolvedRoot!=root||r.error)return false;
 }return true;
}
struct PendingLoadIdentity{uint64_t number=0,epoch=0;uintptr_t project=0,channel=0,cidVtable=0;unsigned char cid[16]{};bool emptyDisplayExact=false;char emptyDisplay[128]{};
 bool operator==(const PendingLoadIdentity&z)const{return number==z.number&&epoch==z.epoch&&project==z.project&&channel==z.channel&&cidVtable==z.cidVtable&&! compat_pins::compare(cid,z.cid,16)&&emptyDisplayExact==z.emptyDisplayExact&&! compat_pins::compare(emptyDisplay,z.emptyDisplay,128);}};
}
