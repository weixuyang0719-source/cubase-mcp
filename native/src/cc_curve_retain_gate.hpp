#pragma once
template<class KnownAfter,class OwnedTop,class FreshRead,class Matches,class Recheck,class Clear>
static const char*ccRetainVerifiedReceipt(KnownAfter known,OwnedTop owned,FreshRead read,Matches matches,Recheck recheck,Clear clear){
 if(!known())return "cc_curve_after_snapshot_not_known";
 if(!owned())return "cc_curve_receipt_not_current_owned_top";
 if(!read())return "cc_curve_retain_fresh_snapshot_unavailable";
 if(!matches())return "cc_curve_retain_after_snapshot_mismatch";
 if(!recheck())return "cc_curve_retain_context_or_history_changed";
 clear();return nullptr;
}
