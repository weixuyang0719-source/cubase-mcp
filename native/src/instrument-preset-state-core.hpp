#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <utility>
// No project lookup, CID endian conversion, file loader, persistent COM pointers or retries here.
// Ops is reacquired per request from the existing formal Instrument receiver, not a raw user pointer.
namespace instrument_preset_state {
using Bytes=std::vector<unsigned char>;
struct Identity {
 uint32_t pid=0;uintptr_t project=0,track=0,channel=0,device=0,component=0,controller=0;
 std::string processorFuid;bool formalFuidMappingVerified=false;
 bool operator==(const Identity&o)const{return pid==o.pid&&project==o.project&&track==o.track&&channel==o.channel&&device==o.device&&component==o.component&&controller==o.controller&&processorFuid==o.processorFuid&&formalFuidMappingVerified&&o.formalFuidMappingVerified;}
};
struct State {Bytes comp,cont;bool complete=false;bool operator==(const State&o)const{return complete&&o.complete&&comp==o.comp&&cont==o.cont;}};
struct Frame{Identity identity;State state;};
inline bool same(const Frame&a,const Frame&b){return a.identity==b.identity&&a.state==b.state;}
// Deploy 28: a change measure between two state reads (plug-ins such as Kontakt / Battery re-serialize with
// counters or time stamps, so two reads of an unchanged instance differ by a few bytes).
struct ReadDiff{bool measured=false;size_t compA=0,compB=0,contA=0,contB=0,differingBytes=0;bool lengthStable()const{return compA==compB&&contA==contB;}};
inline size_t differing(const Bytes&a,const Bytes&b){const size_t n=a.size()<b.size()?a.size():b.size();size_t d=a.size()>b.size()?a.size()-b.size():b.size()-a.size();for(size_t i=0;i<n;++i)d+=a[i]!=b[i];return d;}
inline ReadDiff diff(const State&a,const State&b){ReadDiff d;d.measured=true;d.compA=a.comp.size();d.compB=b.comp.size();d.contA=a.cont.size();d.contB=b.cont.size();d.differingBytes=differing(a.comp,b.comp)+differing(a.cont,b.cont);return d;}
inline bool validFuid(const std::string&s){if(s.size()!=32)return false;bool nonzero=false;for(char c:s){if(!((c>='0'&&c<='9')||(c>='A'&&c<='F')))return false;nonzero|=c!='0';}return nonzero;}
inline bool validHash(const std::string&s){if(s.size()!=64)return false;for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;return true;}
inline bool bounded(const State&s){return s.complete&&s.comp.size()<=16*1024*1024&&s.cont.size()<=16*1024*1024;}
struct Preset{std::string processorFuid,fileSha256;Bytes comp,cont;bool hasComp=false,hasCont=false;};
struct Receipt {
 // Deploy 26: DropQueued/DropReturned/DropNotDelivered are the external (plug-in editor file drop) mutation,
 // appended so earlier phase numbers in archives and replies keep their meaning.
 enum Phase{Captured,Applying,Applied,ApplyPartialKnown,Unknown,Restoring,Restored,RestorePartialKnown,Settled,DropQueued,DropReturned,DropNotDelivered};
 Phase phase=Captured;uint64_t number=0;Frame original,expected;bool expectedKnown=false,everSetter=false;
 unsigned applyAttempts=0,restoreAttempts=0;std::string presetSha256;
 // Deploy 28 (not in the IPSTv1 archive layout, which is unchanged):
 //  unstable      two reads of the untouched instance differed at capture; frames are then matched by identity
 //                (same instance, interfaces, FUID) and completeness, never by bytes; restore is verified by SDK
 //                results + identity, not byte equality (Outcome::byteVerified=false).
 //  componentOnly IEditController::getState is cleanly kNotImplemented: the component chunk alone is the state;
 //                setComponentState is still called (as the host does), setState never.
 bool unstable=false,componentOnly=false;ReadDiff captureNoise;
};
struct Outcome {bool ok=false,submitted=false,resultUnknown=false,originalRestored=false;unsigned componentCalls=0,controllerComponentCalls=0,controllerCalls=0;int componentOutcome=-1,controllerComponentOutcome=-1,controllerOutcome=-1;bool byteVerified=true,controllerChunkIgnored=false,controllerComponentNotSupported=false,releasedUntouched=false,rebaselined=false;
 // Deploy 30: a stable receipt whose restore setters all succeeded but whose read-back differs from the original bytes
 // at the SAME lengths: the plug-in re-encoded the state it accepted (Vital: base64 sample buffer, 174,949 bytes both
 // ways). Not a failure; byte equality is not claimed (byteVerified=false) and the difference is reported as evidence.
 bool reencoded=false;ReadDiff restoreDiff;std::string error;};
// writeJournal must durably persist the entire original state before the first setter,
// and the actual attempt phase before each setter. Failure forbids the next call.
// Callback failures after submission are not rollback proof.
enum class Pair{Fail,Stable,Unstable};
// Two complete reads of the same instance (identity incl. interfaces + formal FUID). Bytes may differ.
template<class Ops>Pair readPair(Ops&o,Frame&out,ReadDiff*d=nullptr){if(!o.current())return Pair::Fail;Frame a,b;
 if(!o.capture(a)||!o.current()||!o.capture(b)||!o.current()||!bounded(a.state)||!bounded(b.state)||!(a.identity==b.identity)||!validFuid(a.identity.processorFuid)||!a.identity.formalFuidMappingVerified)return Pair::Fail;
 if(d)*d=diff(a.state,b.state);const bool stable=a.state==b.state;out=std::move(b);return stable?Pair::Stable:Pair::Unstable;}
// Receipt-aware read: a stable receipt keeps the strict two-equal-reads rule; an unstable one accepts any pair.
template<class Ops>bool observeFrame(Ops&o,const Receipt&r,Frame&out,ReadDiff*d=nullptr){const Pair p=readPair(o,out,d);return p==Pair::Stable||(p==Pair::Unstable&&r.unstable);}
inline bool matches(const Receipt&r,const Frame&a,const Frame&b){return r.unstable?(a.identity==b.identity&&a.state.complete&&b.state.complete):same(a,b);}
template<class Ops>bool doubleCapture(Ops&o,Frame&out){if(!o.current())return false;Frame a,b;if(!o.capture(a)||!o.current()||!o.capture(b)||!o.current()||!bounded(a.state)||!same(a,b)||!validFuid(a.identity.processorFuid)||!a.identity.formalFuidMappingVerified)return false;out=std::move(b);return true;}
template<class Ops,class Journal>Outcome capture(Ops&o,Receipt&r,uint64_t number,Journal&journal,bool allowUnstable=false,bool componentOnly=false){Outcome z;if(!number||r.number){z.error="fresh_receipt_required";return z;}Frame before;ReadDiff noise;const Pair p=readPair(o,before,&noise);if(p==Pair::Fail||(p==Pair::Unstable&&!allowUnstable)){z.error="stable_full_restorable_state_and_formal_processor_FUID_required";return z;}Receipt staged;staged.number=number;staged.original=before;staged.expected=before;staged.expectedKnown=true;staged.unstable=p==Pair::Unstable;staged.componentOnly=componentOnly;staged.captureNoise=noise;if(!journal(staged)){z.error="durable_original_state_archive_required";return z;}r=std::move(staged);z.ok=true;return z;}
// VST3 on Windows (COM_COMPATIBLE): kNotImplemented = E_NOTIMPL, kNotInitialized = E_UNEXPECTED.
inline bool controllerNotSupported(int result){return result==int(0x80004001u)||result==int(0x8000FFFFu);}
template<class Ops,class Journal>Outcome submit(Ops&o,Receipt&r,const Bytes&comp,const Bytes*cont,bool restoring,Journal&journal,bool requireNotImplemented=false){Outcome z;Frame before;
 if(!r.number||!r.expectedKnown||!observeFrame(o,r,before)||!matches(r,before,r.expected)){z.error="owned_expected_full_state_or_instance_changed_no_submit";return z;}
 r.phase=restoring?Receipt::Restoring:Receipt::Applying;r.expectedKnown=false;
 if(restoring)++r.restoreAttempts;else ++r.applyAttempts;
 // Marking an attempt is conservative: an exception may occur inside the setter after effect.
 auto persist=[&](){if(!o.current()||!journal(r)){z.error="current_guard_or_durable_attempt_journal_failed";return false;}return true;};
 bool success=false;
 try {
  if(!persist()){r.phase=Receipt::Captured;r.expected=before;r.expectedKnown=true;journal(r);return z;}
  ++z.componentCalls;r.everSetter=true;z.submitted=true;z.componentOutcome=o.setComponent(comp);
  if(z.componentOutcome!=0){z.error="IComponent_setState_failed_no_replay";}
  else if(persist()){
   ++z.controllerComponentCalls;z.controllerComponentOutcome=o.setControllerComponent(comp);
   // Deploy 29: a controller WITHOUT state (componentOnly) may not implement setComponentState either (Vital:
   // kNotImplemented). That is 'not supported', not a failed write: accepted and reported, componentOnly only.
   // Inserts explicitly opt in to E_NOTIMPL only. E_UNEXPECTED may mean a failed initialization.
   if(r.componentOnly&&controllerNotSupported(z.controllerComponentOutcome)&&
      (!requireNotImplemented||z.controllerComponentOutcome==int(0x80004001u)))z.controllerComponentNotSupported=true;
   if(z.controllerComponentOutcome!=0&&!z.controllerComponentNotSupported)z.error="IEditController_setComponentState_failed_no_replay";
   else if(!cont)success=true;
   else if(persist()) {++z.controllerCalls;z.controllerOutcome=o.setController(*cont);success=z.controllerOutcome==0;if(!success)z.error="IEditController_setState_failed_no_replay";}
  }
 }catch(...){z.error="state_setter_exception_no_replay_inspect_recorded_state";}
 Frame after;bool observed=observeFrame(o,r,after)&&after.identity==r.original.identity;
 if(observed){r.expected=std::move(after);r.expectedKnown=true;}
 if(!z.submitted){r.phase=Receipt::Captured;r.expected=before;r.expectedKnown=true;}
 else if(!observed){r.phase=Receipt::Unknown;z.resultUnknown=true;}
 else if(restoring&&r.unstable){z.byteVerified=false;z.originalRestored=success;r.phase=success?Receipt::Restored:Receipt::RestorePartialKnown;}
 else if(restoring){z.originalRestored=r.expected.state==r.original.state;z.restoreDiff=diff(r.original.state,r.expected.state);
  z.reencoded=success&&!z.originalRestored&&z.restoreDiff.compA==z.restoreDiff.compB&&z.restoreDiff.contA==z.restoreDiff.contB;
  if(z.reencoded)z.byteVerified=false;
  r.phase=success&&(z.originalRestored||z.reencoded)?Receipt::Restored:Receipt::RestorePartialKnown;}
 else r.phase=success?Receipt::Applied:Receipt::ApplyPartialKnown;
 z.ok=success&&observed&&(!restoring||z.originalRestored||z.reencoded);
 if(success&&observed&&restoring&&!z.originalRestored&&!z.reencoded)z.error="restore_returned_success_but_original_bytes_not_restored";
 if(!observed&&z.submitted)z.error="post_set_state_not_stably_observed_no_automatic_restore_or_retry";
 if(!journal(r)){z.ok=false;if(z.submitted){z.resultUnknown=true;r.phase=Receipt::Unknown;r.expectedKnown=false;}z.error="post_submission_journal_failed_keep_original_archive_no_replay";}
 return z;
}
template<class Ops,class Journal>Outcome apply(Ops&o,Receipt&r,const Preset&p,Journal&journal,bool requireNotImplemented=false){Outcome z;
 if(r.phase!=Receipt::Captured||r.applyAttempts||r.everSetter){z.error="apply_is_single_attempt_only";return z;}
 if(!p.hasComp||p.comp.size()>16*1024*1024||p.cont.size()>16*1024*1024||!validFuid(p.processorFuid)||!r.original.identity.formalFuidMappingVerified||p.processorFuid!=r.original.identity.processorFuid||!validHash(p.fileSha256)){z.error="same_formal_processor_FUID_and_bounded_verified_container_required";return z;}
 r.presetSha256=p.fileSha256;
 // componentOnly: the plug-in has no controller state to restore, so a Cont chunk is not applied (reported).
 const bool ignoreCont=r.componentOnly&&p.hasCont;auto z2=submit(o,r,p.comp,p.hasCont&&!r.componentOnly?&p.cont:nullptr,false,journal,requireNotImplemented);z2.controllerChunkIgnored=ignoreCont;return z2;
}
template<class Ops,class Journal>Outcome restore(Ops&o,Receipt&r,Journal&journal){Outcome z;
 if(!r.everSetter||r.restoreAttempts||!r.expectedKnown||(r.phase!=Receipt::Applied&&r.phase!=Receipt::ApplyPartialKnown)){z.error="exact_known_owned_effect_single_restore_required_no_replay";return z;}
 return submit(o,r,r.original.state.comp,r.componentOnly?nullptr:&r.original.state.cont,true,journal);
}
// ---- Deploy 26: external mutation (a file dropped on the plug-in's own editor) ---------------------------
// The setter is not ours: the plug-in changes its own state when it accepts the drop, possibly asynchronously
// (Kontakt loads samples in the background). So: queue only from an untouched Captured receipt whose current
// state equals the archived original; mark everSetter BEFORE delivery (a drop may take effect even if the
// call faults); observe later until two captures agree; then restore() / settle() apply exactly as for apply().
template<class Ops,class Journal>Outcome queueExternal(Ops&o,Receipt&r,Journal&journal){Outcome z;Frame before;
 if(!r.number||r.phase!=Receipt::Captured||r.everSetter||r.applyAttempts||!r.expectedKnown){z.error="untouched_captured_Instrument_state_receipt_required";return z;}
 if(!observeFrame(o,r,before)||!matches(r,before,r.expected)||(!r.unstable&&!(before.state==r.original.state))){z.error="current_state_must_equal_archived_original_before_drop";return z;}
 auto staged=r;staged.phase=Receipt::DropQueued;staged.everSetter=true;++staged.applyAttempts;staged.expectedKnown=false;
 if(!o.current()||!journal(staged)){z.error="durable_drop_intent_journal_required_nothing_queued";return z;}
 r=std::move(staged);z.ok=true;return z;
}
// Only when NOTHING was delivered (no DragEnter/Over/Drop call reached the target): back to Captured.
template<class Journal>bool revertQueued(Receipt&r,Journal&journal){
 if(r.phase!=Receipt::DropQueued)return false;auto back=r;back.phase=Receipt::Captured;back.everSetter=false;back.applyAttempts=0;back.expected=r.original;back.expectedKnown=true;
 if(!journal(back))return false;r=std::move(back);return true;
}
template<class Journal>bool markReturned(Receipt&r,bool dropCalled,Journal&journal){
 if(r.phase!=Receipt::DropQueued)return false;auto next=r;next.phase=dropCalled?Receipt::DropReturned:Receipt::DropNotDelivered;
 const bool persisted=journal(next);r=std::move(next);return persisted;
}
// A plug-in that loads in the background may still read UNCHANGED right after Drop returned: then the receipt
// stays DropReturned unless the caller explicitly accepts "nothing changed". Once observed (Applied /
// ApplyPartialKnown, before any restore) it may be observed again, so a state that keeps moving after the
// first stable pair does not lock out restore (restore/settle compare against the LAST observed state).
// The caller (observe_plugin_file_drop) only reaches this for a receipt that a drop queued.
// Unstable receipts: no byte verdict; fromOriginal / readNoise are reported and the caller decides (changeDecided=false).
struct ExternalObservation{Outcome outcome;bool stable=false,changed=false,settledToCaptured=false,changeDecided=true;ReadDiff fromOriginal,readNoise;};
template<class Ops,class Journal>ExternalObservation observeExternal(Ops&o,Receipt&r,Journal&journal,bool acceptUnchanged=false){ExternalObservation x;Frame now;
 const bool again=(r.phase==Receipt::Applied||r.phase==Receipt::ApplyPartialKnown)&&r.everSetter&&!r.restoreAttempts;
 if(r.phase!=Receipt::DropReturned&&r.phase!=Receipt::DropNotDelivered&&!again){x.outcome.error="returned_plugin_file_drop_receipt_required";return x;}
 if(!observeFrame(o,r,now,&x.readNoise)||!(now.identity==r.original.identity)){x.outcome.error="state_not_yet_stable_or_instance_changed_observe_again";return x;}
 x.stable=!r.unstable;x.fromOriginal=diff(r.original.state,now.state);x.changed=!(now.state==r.original.state);
 if(r.unstable){x.changeDecided=false;if(r.phase==Receipt::DropNotDelivered)x.changed=false;}
 if(r.phase==Receipt::DropReturned&&!x.changed&&!acceptUnchanged&&!r.unstable){x.outcome.error="state_unchanged_so_far_observe_again_or_accept_unchanged";return x;}
 auto next=r;next.expected=std::move(now);next.expectedKnown=true;
 if(r.phase==Receipt::DropNotDelivered&&!x.changed){next.phase=Receipt::Captured;next.everSetter=false;next.applyAttempts=0;x.settledToCaptured=true;}
 else if(!again)next.phase=r.phase==Receipt::DropReturned?Receipt::Applied:Receipt::ApplyPartialKnown;
 if(!journal(next)){x.outcome.error="observation_journal_failed_phase_unchanged";return x;}
 r=std::move(next);x.outcome.ok=true;return x;
}
// Deploy 29: a capture never followed by any setter (nothing written by the bridge) is always releasable with
// keep=1, whatever the plug-in did to itself since (Nexus changes its own state when its editor opens).
template<class Journal>Outcome releaseUntouched(Receipt&r,Journal&journal){Outcome z;
 if(!r.number||r.phase!=Receipt::Captured||r.everSetter||r.applyAttempts||r.restoreAttempts){z.error="untouched_captured_receipt_required";return z;}
 auto next=r;next.phase=Receipt::Settled;if(!journal(next)){z.error="settlement_journal_failed_receipt_not_consumed";return z;}
 r=std::move(next);r.original.state={};r.expected.state={};r.expectedKnown=false;z.ok=true;z.releasedUntouched=true;return z;}
// Deploy 29: re-take the baseline of an untouched receipt (e.g. the capture predates opening the editor, which changed
// the plug-in's state). Same instance required; the new original is archived as a new transition.
template<class Ops,class Journal>Outcome rebaseline(Ops&o,Receipt&r,Journal&journal,bool allowUnstable){Outcome z;Frame now;ReadDiff noise;
 if(!r.number||r.phase!=Receipt::Captured||r.everSetter||r.applyAttempts||r.restoreAttempts){z.error="untouched_captured_receipt_required";return z;}
 const Pair p=readPair(o,now,&noise);if(p==Pair::Fail||(p==Pair::Unstable&&!allowUnstable)||!(now.identity==r.original.identity)){z.error="same_instance_complete_state_required_for_rebaseline";return z;}
 auto next=r;next.original=now;next.expected=now;next.expectedKnown=true;next.unstable=p==Pair::Unstable;next.captureNoise=noise;
 if(!journal(next)){z.error="durable_rebaseline_archive_required_receipt_unchanged";return z;}
 r=std::move(next);z.ok=true;z.rebaselined=true;return z;}
template<class Ops,class Journal>Outcome settle(Ops&o,Receipt&r,bool keepApplied,Journal&journal){Outcome z;Frame now;
 if(keepApplied&&r.number&&r.phase==Receipt::Captured&&!r.everSetter&&!r.applyAttempts&&!r.restoreAttempts)return releaseUntouched(r,journal);
 if(!r.number||!r.expectedKnown||r.phase==Receipt::Settled||(!keepApplied&&r.phase!=Receipt::Restored)||!observeFrame(o,r,now)||!matches(r,now,r.expected)){z.error="exact_current_owned_frame_and_explicit_keep_or_restored_required";return z;}
 auto next=r;next.phase=Receipt::Settled;if(!journal(next)){z.error="settlement_journal_failed_receipt_not_consumed";return z;}r=std::move(next);r.original.state={};r.expected.state={};r.expectedKnown=false;z.ok=true;return z;
}
}
