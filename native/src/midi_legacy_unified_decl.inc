#pragma once
// Declare before legacy wrappers; implement only after the unified snapshot header.
struct MidiNoteRead;
enum MidiLegacyPayloadMask{MidiLegacyWord=1,MidiLegacyNorm=2,MidiLegacyChannel=4,MidiLegacyRelease=8};
static bool midiLegacyCapture(int domain,int phase,BridgeUnknown*project,uintptr_t partId,const unsigned char*host,const MidiNoteRead&read);
static bool midiLegacyQueuedEqual(int domain);
static bool midiLegacyPayloadExpected(int domain,uintptr_t eventId,int mask=0,int word=0,double normalized=0,int channel=0,double release=0);
static void midiLegacyStore(int domain);
static void midiLegacyClear(int domain);
static bool midiLegacyReceiptEqual(int domain,bool restored);
