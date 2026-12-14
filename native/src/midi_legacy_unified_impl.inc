#pragma once
// Five concrete existing wrappers: time/value/CC/channel/release. No interfaces retained.
struct MidiLegacyUnifiedState{MidiUnifiedSnapshot before,queued,after,receiptBefore,receiptAfter;bool valid=false;};
static MidiLegacyUnifiedState midiLegacyUnified[5];
static MidiUnifiedSnapshot midiLegacyUnifiedExpected;
static bool midiLegacyDomain(int d){return d>=0&&d<5;}
static bool midiLegacyCapture(int d,int phase,BridgeUnknown*project,uintptr_t partId,const unsigned char*host,const MidiNoteRead&read){
 if(!midiLegacyDomain(d)||phase<0||phase>2)return false;auto&s=midiLegacyUnified[d];auto&out=phase==0?s.before:phase==1?s.queued:s.after;const char*error=nullptr;
 // build 49 (item c): adopt the caller's read (taken immediately before, same call) instead of a second full Part read
 // made only to compare against it. The adopted rows still pass the value check against the caller's copy.
 return midiUnifiedPartSnapshot(project,partId,host,out,&error,&read)&&midiEventValueEqual(read,out.read);
}
static bool midiLegacyQueuedEqual(int d){return midiLegacyDomain(d)&&midiUnifiedEqual(midiLegacyUnified[d].before,midiLegacyUnified[d].queued);}
static bool midiLegacyPayloadExpected(int d,uintptr_t id,int mask,int word,double normalized,int channel,double release){
 if(!midiLegacyDomain(d)||mask<0||(mask&~15))return false;auto&s=midiLegacyUnified[d];if(!s.before.complete||!s.after.complete)return false;
 midiLegacyUnifiedExpected=s.before;auto*x=midiUnifiedExtra(midiLegacyUnifiedExpected,id);if(!x||(x->kind!=MidiUnifiedNote&&x->kind!=MidiUnifiedCC))return false;
 if(mask&MidiLegacyWord){if(word<0||word>127)return false;x->typedWord=(unsigned short)word;}
 if(mask&MidiLegacyNorm){if(!std::isfinite(normalized)||normalized<0||normalized>1)return false;x->typedNorm=normalized;}
 if(mask&MidiLegacyChannel){if(channel<0||channel>15)return false;x->channel=channel;}
 if(mask&MidiLegacyRelease){if(x->kind!=MidiUnifiedNote||!std::isfinite(release)||release<0||release>1)return false;x->releaseNorm=release;x->releaseVelocity=release<=.5?(int)(release*128):(int)((release-.5)*126+.5)+64;x->releaseByte=x->releaseVelocity;}
 // The legacy target policy independently checks every read row/time/payload.
 // Here compare Part metadata and all extra payloads; permit no other extra changes.
 midiLegacyUnifiedExpected.read=s.after.read;return midiUnifiedEqual(midiLegacyUnifiedExpected,s.after);
}
static void midiLegacyStore(int d){if(!midiLegacyDomain(d))return;auto&s=midiLegacyUnified[d];s.receiptBefore=s.before;s.receiptAfter=s.after;s.valid=s.before.complete&&s.after.complete;}
static void midiLegacyClear(int d){if(midiLegacyDomain(d))midiLegacyUnified[d].valid=false;}
static bool midiLegacyReceiptEqual(int d,bool restored){if(!midiLegacyDomain(d))return false;auto&s=midiLegacyUnified[d];return s.valid&&midiUnifiedEqual(restored?s.receiptBefore:s.receiptAfter,s.queued);}

static bool midiLegacyFamilyChannelCapture(void*child,const unsigned char*host,MidiEventChannelFields&out){out=MidiEventChannelFields{};MidiFamilyReadFields fields;if(!midiFamilyReadCandidate(child,host,fields))return false;out.eventId=(uintptr_t)child;out.channel=fields.channel;out.note=false;out.releaseVelocity=-1;out.releaseNormalized=0;return true;}
