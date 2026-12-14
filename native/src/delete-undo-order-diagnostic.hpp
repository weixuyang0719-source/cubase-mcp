#pragma once
#include <vector>
#include <new>
#include <stdexcept>
// Diagnostic/reconcile classification only. Does not change existingDeleteFrameEqual.
struct DeleteUndoOrderAssessment{bool strictBeforeExact=false,payloadByIdentityExact=false,iteratorOrderChanged=false,equalNativeStartPermutationOnly=false;int displacedRows=0;const char*reason="incomplete_or_payload_mismatch";};
template<class Frame>static DeleteUndoOrderAssessment assessDeleteUndoOrderFrames(const Frame&a,const Frame&b,bool strictBeforeExact)try{
 DeleteUndoOrderAssessment d;d.strictBeforeExact=strictBeforeExact;
 if(!a.native.all.complete||!b.native.all.complete||!a.envelope.complete||!b.envelope.complete||a.native.all.read.count<0||a.native.all.read.count!=b.native.all.read.count||a.native.nativeStart!=b.native.nativeStart||a.native.nativeLength!=b.native.nativeLength||!midiUnifiedEqual(a.native.all,b.native.all)||!ccEnvelopeEqual(a.envelope,b.envelope)||!midiUnifiedEqual(a.native.all,a.envelope)||!midiUnifiedEqual(b.native.all,b.envelope))return d;
 std::vector<int>positions(size_t(a.native.all.read.count),0);for(int i=0;i<a.native.all.read.count;++i){uintptr_t id=a.native.all.read.rows[i].eventId;if(!id)return d;for(int k=0;k<i;++k)if(a.native.all.read.rows[k].eventId==id)return d;int found=-1;for(int j=0;j<b.native.all.read.count;++j)if(b.native.all.read.rows[j].eventId==id){if(found!=-1)return d;found=j;}if(found<0)return d;positions[i]=found;
  if(!std::isfinite(a.native.childNativeStart[i])||!std::isfinite(b.native.childNativeStart[found])||!std::isfinite(a.native.childNativeLength[i])||!std::isfinite(b.native.childNativeLength[found])||a.native.childNativeStart[i]!=b.native.childNativeStart[found]||a.native.childNativeLength[i]!=b.native.childNativeLength[found])return d;if(found!=i)++d.displacedRows;
 }
 d.payloadByIdentityExact=true;d.iteratorOrderChanged=d.displacedRows>0;bool tiesOnly=true;
 for(int i=0;i<a.native.all.read.count;++i)for(int j=i+1;j<a.native.all.read.count;++j)if(positions[i]>positions[j]&&a.native.childNativeStart[i]!=a.native.childNativeStart[j])tiesOnly=false;
 d.equalNativeStartPermutationOnly=d.iteratorOrderChanged&&tiesOnly;
 d.reason=d.strictBeforeExact?"strict_before_restored":d.equalNativeStartPermutationOnly?"payload_restored_but_equal_native_start_iterator_order_changed":"payload_restored_but_distinct_native_time_order_changed";return d;
}catch(const std::bad_alloc&){return {};}catch(const std::length_error&){return {};}
static DeleteUndoOrderAssessment assessDeleteUndoOrder(const ExistingDeleteFrame&a,const ExistingDeleteFrame&b){
 // The original bounded frame still requires its actual array capacity.
 if(a.native.all.read.count>midiNoteReadCap||b.native.all.read.count>midiNoteReadCap)return {};
 return assessDeleteUndoOrderFrames(a,b,existingDeleteFrameEqual(a,b));
}
struct DeletePartialReconcileProof{bool pendingUndonePartial=false,entryPinned=false,projectAndPartPinned=false,sameFreshProjectHistory=false,nativeUndoReturnedTrue=false,freshOwnRedoTopState2Label=false,stableBoundaryAfterRead=false,explicitAcceptOrdinalMismatch=false;};
// A positive result only authorizes releasing the tool receipt. It does NOT assert
// strict recovery, musical equivalence, native Redo availability, or persistence.
static bool mayReleaseDeletePartialReceipt(const DeletePartialReconcileProof&p,const DeleteUndoOrderAssessment&d){return p.pendingUndonePartial&&p.entryPinned&&p.projectAndPartPinned&&p.sameFreshProjectHistory&&p.nativeUndoReturnedTrue&&p.freshOwnRedoTopState2Label&&p.stableBoundaryAfterRead&&d.payloadByIdentityExact&&(d.strictBeforeExact||(d.equalNativeStartPermutationOnly&&p.explicitAcceptOrdinalMismatch));}
