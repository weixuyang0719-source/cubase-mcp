#include "bridge-edit-ambient.hpp"
#include "cc_curve_retain_gate.hpp"
// Include after current cc_envelope_transaction.inc. No Save, Submit, Undo,
// native object writer or native history mutation occurs in this operation.
static void retainCcEnvelopeResult(FILE*f){
 auto&r=ccEnvelopeReceipt;if(!r.valid){controlError(f,"no_pending_cc_curve_receipt");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto project=currentProjectOwned();auto host=(const unsigned char*)GetModuleHandleW(nullptr);const char*error=nullptr;
 void* history=project?checkedProjectHistory(project,&error):nullptr;void*top=history?bridge_edit::top<Entry>(history):nullptr;
 auto isOwned=[&](){return midiEventValueReceiptMatchesCurrent(r,project,history,top,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel);};
 auto recheck=[&](){auto fresh=currentProjectOwned();const char*e=nullptr;void*h=fresh?checkedProjectHistory(fresh,&e):nullptr;void*t=h?bridge_edit::top<Entry>(h):nullptr;
  bool same=fresh&&fresh==project&&h==history&&t==top&&midiEventValueReceiptMatchesCurrent(r,fresh,h,t,h?bridge_edit::historyBusy(slot<Flag>(h,14)(h)):true,midiValueCurrentHistoryLabel);if(fresh)fresh->release();return same;};
 uintptr_t part=r.partId;const char*why=ccRetainVerifiedReceipt([&](){return ccEnvelopeReceiptAfter.complete;},isOwned,[&](){return ccEnvelopePartSnapshot(project,r.partId,host,ccEnvelopeQueued,&error);},[&](){return ccEnvelopeStrictEqual(ccEnvelopeReceiptAfter,ccEnvelopeQueued);},recheck,[](){clearCcEnvelopeReceipt();});
 if(project)project->release();if(why){controlError(f,why);return;}
 fprintf(f,"\"ok\":true,\"result_retained\":true,\"tool_owned_receipt_released\":true,\"full_mixed_and_all_cc_shape_verified\":true,\"native_history_mutated\":false,\"undo_called\":false,\"save_called\":false,\"part_id\":\"%llx\",\"pending_cc_curve_receipt\":false}",(unsigned long long)part);
}
