// The tempo MAP, read-only and GRID-FIRST. Two operations, no playhead move, no dispatch, no history.
//
// WHY THIS FILE EXISTS. `inspect_tempo`'s project reader identifies the tempo object by ONE pinned IID
// (`transport_object_probe.inc:63`, RVA 0x74edd68) inside the project's EVENT-ELEMENT lists, and only then
// tests the vtable (`:302` before `:324`). Measured on this project: 8 roots, 12 elements visited,
// `elements_answering_tempo_iid:0`, `vtable_rejected:0` -- the vtable test never ran, because nothing answered
// that IID. The tempo nodes of a RAMP track hang off `tempoOwner+0x58` -> a collection with vtable 0x61dd658
// whose first node has vtable 0x61dc6a0 (`native-time-roundtrip-candidate.hpp:19,24`), which is a different
// object graph from the project's event list. So the zero was a statement about the SEARCH, not about the project.
//
// WHAT THIS FILE READS, AND WHY EACH OFFSET IS NOT A GUESS.
//   node +0x48  float  seconds-per-beat   | constructor `movss [rbx+0x48]` and copy-ctor `8b 43 48` -- the
//   node +0x50  double (opaque, echoed)   |   byte pins in `tempo-node-snapshot-v2-pins.inc` -- agree with the
//   node +0x58  double PPQ (MUSICAL)      |   independent static table at `time-unit-resolved.md:51`:
//   node +0x60  int32  curve enum (raw)   |   `{+0x48 float SPB, +0x50 double, +0x58 double PPQ, +0x60 int32 func}`
//   map  +0x10  float  fast-path BPM      | `native-time-roundtrip-candidate.hpp:20` reads exactly these two.
//   map  +0x14  byte   fast-path mode     |
//
// PIN STATUS ON THIS IMAGE, MEASURED. Cubase 15.0.30.287, Cubase15.exe 135,501,848 B, sha256[:16]
// 8da1ef82ab0d005c. All six sites in `tempo-node-snapshot-v2-pins.inc` MATCH byte for byte at their RVAs --
// p0 constructor 0x31db940 (173 B), p1 copy constructor 0x31dba00 (92 B), p2 BPM getter 0x31e3d00 (25 B),
// p3 0x31de557 (5 B), p4 0x31dc52e (8 B), p5 the 60.0 constant 0x5f238b8 (8 B). So the four offsets ARE this
// image's layout; they are not carried over from another build.
//
// WHAT WAS ACTUALLY WRONG, because it was misdiagnosed once and the misdiagnosis cost a session. The gate
// used to return a bare bool and the refusal said "the four code-byte pins that establish the node layout do
// not match this image". That sentence was FALSE. Five of six pins matched and only p5 failed -- and p5 is not
// a layout pin: it asserted a 60.0 double at 0x6000318, where this image holds a vtable slot pointer
// (0x1439C1A10 -> RVA 0x39C1A10). The 60.0 the getter divides by is at 0x5f238b8, an address COMPUTED from
// p2's own `movsd xmm1,[rip+0x2d3fbb0]` (0x31e3d08 + 0x2d3fbb0), not copied from a listing. p5 now reads
// there and is labelled `derived` in the emitted table so no reply can present it as pinned.
//
// THE NODE FAMILY IS NOT IN `vtable_distribution`, and this is why the walk cannot find it. The constructor
// at 0x31db940 stores its three vtables with its own `lea` immediates: node+0x00 = 0x61dc6a0, node+0x20 =
// 0x61dca40, node+0x40 = 0x61dcb48. The live walk's five element classes (5f419b0, 61e3fd8, 5f96c88, 5f3fd10,
// 61e5e68) contain NONE of those three, so no element of that walk is a tempo node, and their +0x48 float is
// 0.0 -- which `decodeTempoNativeNodePayload` rejects by design (`spbRaw<=0`). vtable 0x5f96c88 is therefore
// NOT the tempo-node class, and re-pinning from that table would have pinned a different class on purpose.
//
// THE IDENTITY IS CHECKED BY SLOT CONTENT, not by "a vtable exists at that RVA". `identity_slots` below
// compares each family vtable's named slot against the code-byte-pinned function it must contain, which is
// what makes a successful reply evidence about the RIGHT image rather than merely an absence of errors.
//
// THE OWNER IS NOT FOUND BY SEARCHING THE EVENT TREE, and the live run that proved it cost one build.
// The previous version located the owner by vtable identity across the project's generic EVENT tree
// (project -> query(genericEventID) -> children -> recurse). Live on 2026-10-23 it walked 169 objects,
// matched none, and was NOT truncated -- so the walk COMPLETED and its zero was a complete statement:
// the owner is not a child node of that tree. It is a MEMBER of the object that implements the project
// interface, and the constructor says so byte for byte (project-class ctor at RVA 0x31bec00):
//
//     lea; mov [rdi+0x00],rax  -> 0x61d8c80                project class primary vtable
//     lea; mov [rdi+0x20],rax  -> 0x61d9058                its generic-event interface
//     lea; mov [rdi+0x98],rax  -> 0x61d9160                the PROJECT INTERFACE, EMBEDDED at +0x98
//     new(0x1c0); call 0x31dc200; mov [rdi+0xf8],rax      <-- THE TEMPO OWNER
//     new(0x1b8);  call 0x31cf5d0; mov [rdi+0x100],rax     <-- its companion object
//
// `currentProjectOwned()` returns an object whose [0x00] is 0x61d9160 -- the EMBEDDED interface, which
// the deployed `inspect_project_history` has always relied on (project_history.inc:31). Therefore
// project_class = project - 0x98, and
//
//     TEMPO OWNER = project_class + 0xf8 = PROJECT + 0x60
//
// Every hop is then VERIFIED by its own vtable before one byte of tempo data is decoded: project+0x00
// = 61d9160, (project-0x98)+0x00 = 61d8c80, (project-0x98)+0x20 = 61d9058, the owner at +0xf8 must hold
// 61dcb80 / 61dd068 / 61dd170 / 61dd1d0 at +0x00 / +0x20 / +0x40 / +0x1a8, and its collection at +0x58
// must be 0x61dd658 with the first-node getter 0x3168af0 in slot 0xe0. A path that fails ANY of those is
// a refusal that NAMES THE STEP; nothing is decoded from a graph that did not verify.
//
// THE OWNER<->MAP RELATION IS PINNED BY CODE, NOT BY ARITHMETIC. `[0x61dd1d0+0x10]` is the multiple-
// inheritance adjustor thunk `sub rcx,0x1a8` (RVA 0x31e4cc8): the map's own code recovers the owner by
// subtracting exactly the 0x1a8 this file adds. The node interfaces have the same shape --
// `[0x61dcb48+0x10]` = `sub rcx,0x40`, `[0x61dca40+0x10]` = `sub rcx,0x20`.
//
// THE CHILD ITERATOR CALL IS THE ONE THE MEASURED WALK ALREADY MAKES. `captureTempoNativeFrame` calls
// slot 28 of the owner's generic interface (0x61dd068). On this image [0x61dd068+28*8] ==
// [0x61d9058+28*8] == 0x31a9890, and slots 3 and 4 match too (0x1b72f30, 0x31a7e10): the project's
// generic event interface and the owner's are the same implementation, so that call is not a new ABI
// guess on a live host -- it is the call the 169-object walk already made, 169 times, without incident.
// `identity_slots` therefore carries those three rows, so the reply proves they hold on the image that
// answered instead of asserting it in a comment.
//
// WHAT IS **NOT** CLAIMED. The `+0x60` enum's VALUE->MEANING mapping is unknown; it is echoed raw and the
// segment kind is reported as `unassessed`. `tempoTrackActive` has no proven read in this bridge
// (`tempo_param_sweep.inc:1-2`), so it is reported `unassessed`. Bar:beat needs the time signature, which
// the bridge does not read (`tempo_native.inc:666-669`), so it is reported `unassessed`.
//
// Wire format (no spaces; the mailbox reads ONE whitespace-delimited token):
//
//   inspect_tempo_walk                          READ ONLY  per element: vtable RVA, IID answer, raw payload
//   inspect_tempo_owner_walk                    READ ONLY  census of every slot reachable from the project
//                                                          object and its class/data members, with the
//                                                          vtable family + node payload signature per
//                                                          candidate. No slot is CALLED. This is the
//                                                          diagnostic that established +0x60 on live.
//   inspect_tempo_map                           READ ONLY  the map, musical-first
//   inspect_tempo_map:at=<quarters>             READ ONLY  the node in force there, both candidate BPMs
//   inspect_tempo_map:at=<quarters>:interp=host|constant|ramp
//   inspect_tempo_map:to_seconds=<quarters>     READ ONLY  musical -> project seconds (two derivations)
//
// `quarters` is a real number of quarter notes (PPQ 4-quarter bars are NOT assumed; see the reply's
// `beats_per_bar`: "unassessed").

#ifndef CODEX_BRIDGE_WHOLE
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "tempo-owner-context-binding-candidate.hpp"
#include "tempo-node-snapshot-v2-core.inc"
#include "native-time-roundtrip-candidate.hpp"
#endif

// ── THE PINS. Every one of these is compared before it is trusted; a mismatch REFUSES. ──────────────
static const size_t tempoMapOwnerGenericVtableRva =0x61dd068; // owner+0x20
static const size_t tempoMapOwnerVtableRva        =0x61dcb80; // owner primary
static const size_t tempoOwnerThirdVtableRva      =0x61dd170; // owner+0x40
static const size_t tempoOwnerMapVtableRva        =0x61dd1d0; // owner+0x1a8, the map interface
static const size_t tempoOwnerMapSecondaryVtableRva=0x61dd230;// owner+0x1b0
static const size_t tempoMapNodePrimaryVtableRva  =0x61dc6a0; // node+0x00
static const size_t tempoMapNodeGenericVtableRva  =0x61dca40; // node+0x20
static const size_t tempoMapNodeIfaceVtableRva    =0x61dcb48; // node+0x40
static const size_t tempoMapCollectionVtableRva   =0x61dd658; // owner+0x58
// ── THE PROJECT -> OWNER PATH, from the ctor at RVA 0x31bec00 (see the file header). ──────────────
static const size_t tempoProjectInterfaceVtableRva       =0x61d9160; // what currentProjectOwned() returns
static const size_t tempoProjectClassVtableRva           =0x61d8c80; // the object it is EMBEDDED in
static const size_t tempoProjectClassGenericVtableRva    =0x61d9058; // that object's generic event iface
static const size_t tempoProjectDataVtableRva            =0x61d93e8; // [class+0xe0], project_history.inc:33
static const size_t tempoProjectInterfaceOffset          =0x98;      // interface embedded at class+0x98
static const size_t tempoProjectTempoOwnerOffset         =0xf8;      // owner stored at  class+0xf8
static const size_t tempoProjectDataOffset               =0xe0;      // project data at  class+0xe0
static const size_t tempoOwnerCollectionOffset           =0x58;      // collection stored at owner+0x58
static const size_t tempoOwnerMapOffset                  =0x1a8;     // map embedded at   owner+0x1a8
static const size_t tempoOwnerGenericOffset              =0x20;      // generic iface at  owner+0x20
static const size_t tempoCollectionFirstNodeGetterRva    =0x3168af0; // [0x61dd658+0xe0]
static const size_t tempoMapFastBpmOffset         =0x10;      // float  on map
static const size_t tempoMapFastModeOffset        =0x14;      // byte   on map
static const size_t tempoMapNodePpqOffset         =0x58;      // double, MUSICAL
static const size_t tempoMapNodeSpbOffset         =0x48;      // float
static const size_t tempoMapNodeCurveOffset       =0x60;      // int32, raw enum
// The pins are asserted against their literals the way `transport_object_probe.inc:74` does, so a pin whose
// VALUE and whose name disagree is a build error rather than a silently different identity test. The node
// vtables are NOT tested here -- `captureTempoNativeFrame` already verifies all three per node before it
// decodes anything -- but they are named so the reply's identity story is readable in one place.
static_assert(tempoMapOwnerGenericVtableRva==0x61dd068,"tempo owner generic interface vtable RVA");
static_assert(tempoMapOwnerVtableRva==0x61dcb80,"tempo owner primary vtable RVA");
static_assert(tempoOwnerThirdVtableRva==0x61dd170,"tempo owner third interface vtable RVA");
static_assert(tempoOwnerMapVtableRva==0x61dd1d0,"tempo owner map interface vtable RVA");
static_assert(tempoOwnerMapSecondaryVtableRva==0x61dd230,"tempo owner map secondary interface vtable RVA");
static_assert(tempoMapNodePrimaryVtableRva==0x61dc6a0,"tempo node primary vtable RVA");
static_assert(tempoMapNodeGenericVtableRva==0x61dca40,"tempo node generic vtable RVA");
static_assert(tempoMapNodeIfaceVtableRva==0x61dcb48,"tempo node interface vtable RVA");
static_assert(tempoMapCollectionVtableRva==0x61dd658,"tempo node collection vtable RVA");
static_assert(tempoProjectInterfaceVtableRva==0x61d9160,"project interface vtable RVA");
static_assert(tempoProjectClassVtableRva==0x61d8c80,"project class primary vtable RVA");
static_assert(tempoProjectClassGenericVtableRva==0x61d9058,"project class generic event vtable RVA");
static_assert(tempoProjectInterfaceOffset==0x98&&tempoProjectTempoOwnerOffset==0xf8,
              "the project interface is EMBEDDED at class+0x98 and the tempo owner sits at class+0xf8, so "
              "the owner is at project+0x60; changing either constant alone invalidates the other");
static_assert(tempoOwnerMapOffset==0x1a8&&tempoOwnerCollectionOffset==0x58&&tempoOwnerGenericOffset==0x20,
              "the owner's map/collection/generic offsets are pinned by its own ctor's stores AND by the "
              "MI adjustor thunks ([0x61dd1d0+0x10]=sub rcx,0x1a8, [0x61dca40+0x10]=sub rcx,0x20)");
static_assert(tempoMapNodePpqOffset==0x58&&tempoMapNodeSpbOffset==0x48&&tempoMapNodeCurveOffset==0x60,
              "tempo node field offsets: +0x48 float SPB, +0x58 double PPQ, +0x60 int32 curve enum");

// ── THE TIME SIGNATURE. Pinned on THIS image from the same project-class constructor that pinned the
// tempo owner: 0x31bebf0 stores the tempo owner at class+0xf8 and, sixteen bytes later, a 0x1b8-byte
// member at class+0x100 built by ctor 0x31cf5d0 AS `(this, numerator=4, denominator=4)`:
//
//   0x31bedcd  mov ecx,0x1b8 ; call operator new     (0x4ccb324)
//   0x31bede1  mov edx,4     ; 0x31bede6 mov r8d,edx   <- the DEFAULT signature (4,4)
//   0x31bedec  call 0x31cf5d0 ; 0x31bedf6 mov [rdi+0x100],rax
//
// and that object carries the tempo owner's interface layout EXACTLY (+0x00/+0x20/+0x40/+0x1a8/+0x1b0).
// Its own isKindOf predicate at 0x31daf00 answers to the class name "MSignatureTrackNode".
//
// The EVENTS it owns are 0x60-byte objects whose fields are proven four independent ways on this image:
//   * ctor 0x31ceda0  `mov qword [rbx+0x50],0x40004`  == 4/4 as two u16
//   * setter 0x31d1d50 `mov word [rdx+0x50],si` (numerator) / `mov word [rdx+0x52],di` (denominator)
//   * writer 0x31cf0c0 pairs [+0x50] with the persisted attribute string "Numerator" and [+0x52] with
//     "Denominator"; reader 0x31cf200 stores each named value back into exactly those offsets
//   * the host's own bar arithmetic 0x31cf795: units_per_bar = [event+0x50] * (0x780 / [event+0x52]),
//     where 0x780 = 1920 = 4*480 == 4*PPQ
static const size_t timeSigProjectOwnerOffset        =0x100;    // project_class+0x100 == project+0x68
static const size_t timeSigOwnerVtableRva            =0x61dac78;// the +0x100 object's primary vtable
static const size_t timeSigOwnerGenericVtableRva     =0x61db138;// owner+0x20
static const size_t timeSigOwnerThirdVtableRva       =0x61db240;// owner+0x40
static const size_t timeSigOwnerMapVtableRva         =0x61db2a0;// owner+0x1a8
static const size_t timeSigOwnerMapSecondaryVtableRva=0x61db308;// owner+0x1b0
static const size_t timeSigCollectionVtableRva       =0x61db378;// [owner+0x58]
static const size_t timeSigEventPrimaryVtableRva     =0x61da7a0;// event+0x00
static const size_t timeSigEventGenericVtableRva     =0x61dab40;// event+0x20
static const size_t timeSigEventThirdVtableRva       =0x61dac48;// event+0x40
static const size_t timeSigOwnerCtorRva              =0x31cf5d0;// (this, numerator, denominator)
static const size_t timeSigEventCtorRva              =0x31ceda0;// writes 0x40004 at event+0x50
static const size_t timeSigSetterRva                 =0x31d1d50;// setTimeSignature(this,num,den)
static const size_t timeSigPersistWriterRva          =0x31cf0c0;// "+0x50 <-> 'Numerator'"
static const size_t timeSigCollectionOffset          =0x58;     // the event list, same slot as the tempo owner
static const size_t timeSigOwnerThirdOffset          =0x40;
static const size_t timeSigOwnerMapOffset            =0x1a8;
static const size_t timeSigOwnerGenericOffset        =0x20;
static const size_t timeSigEventPositionOffset       =0x48;     // int64 ("Bar"/"Position" in persistence)
static const size_t timeSigEventNumeratorOffset      =0x50;     // uint16
static const size_t timeSigEventDenominatorOffset    =0x52;     // uint16
static const size_t timeSigEventSubNumerator1Offset  =0x54;     // uint16, 0 when absent
static const size_t timeSigEventPayloadBytes         =0x14;     // +0x48..+0x5b read as one window
// The child iterator. This is the SAME SLOT of the SAME SHARED IMPLEMENTATION the tempo read already
// calls live: [0x61db138+0xe0] == [0x61dd068+0xe0] == 0x31a9890, and [0x61db138+0x18] == [0x61dd068+0x18]
// (slot 3) and [0x61db138+0x20] == [0x61dd068+0x20] (slot 4) as well. So the signature walk is not a new
// ABI: it is `captureTempoNativeFrame`'s iterator applied to a second owner.
static const int    timeSigChildIteratorSlot         =28;
static const size_t timeSigChildIteratorRva          =0x31a9890;
// ── THE EVENT LIST, WHICH IS NOT THE CHILD ITERATOR. ─────────────────────────────────────────────
// The slot above is the TEMPO owner's child iterator; on the signature owner it does NOT hold (measured
// live 2026-10-24: `signature_child_iterator_pin_mismatch`, event_count 0). The signature owner's events
// are a plain MListNode chain, and the host enumerates them at 0x31cfd14..0x31cfd4f with the collection's
// OWN helpers:
//
//   0x31cfd27  mov rdx,[rbx+0x58]     collection             (rbx = signature owner)
//   0x31cfd30  call 0x31b9970         iterator init(&it, collection, mode)
//   0x31cfd42  call 0x31b9a80         (a) -> first node, advances the iterator
//   0x31cfd4f  call 0x31b9b60         (b) -> current node, `mov rax,[rcx+0x30]; ret`
//
// and inside them the two facts this read depends on are single instructions:
//   0x31b99cd  mov rax,[rdi+0xb0]     the collection's HEAD node
//   0x31b9a9b  mov rax,[rdi+0x10]     the forward link at node+0x10
//
// So the walk needs NO call at all: read the head at collection+0xb0 and follow node+0x10. The three
// instruction windows below are pinned BYTE FOR BYTE before a single node is touched, which is the same
// basis the tempo lane uses for its derived addresses, and a mismatch refuses by name.
static const size_t timeSigCollectionHeadOffset      =0xb0;
static const size_t timeSigEventForwardLinkOffset    =0x10;
struct TimeSignatureListPin { const char* name;size_t rva;const char* expectedHex;size_t length; };
static const TimeSignatureListPin timeSignatureListPins[]={
    {"head_pointer_at_collection_plus_0xb0",0x31b99cd,::compat_pins::tokens.k1785,7},
    {"iterator_current_at_iterator_plus_0x30",0x31b9a8a,::compat_pins::tokens.k1786,4},
    {"forward_link_at_node_plus_0x10",0x31b9a9b,::compat_pins::tokens.k1787,4},
};
static const int timeSignatureListPinCount=
    (int)(sizeof(timeSignatureListPins)/sizeof(timeSignatureListPins[0]));
static char timeSignatureListPinHexBuffer[40];
// The host's own constant, from 0x31cf7a3/0x31cfdad/0x31cfdef (`mov eax,0x780`) in the signature mapper.
static const int    timeSigNativeUnitsPerFourQuarters=0x780;    // 1920 == 4*PPQ, PPQ 480 measured
// Build 46 (caps): was 256 events in fixed arrays (Cubase has no such limit). Storage is heap-backed now
// (TimeGridSignatureEvents, TimeSigStarts in time_grid.inc); the walk stops only at the named node ceiling,
// which is a cycle guard. The macro stays for the test fixtures that build small stack lists.
#define TIME_SIG_MAX_EVENTS 256
#define TIME_SIG_WALK_CEILING ((int)bridge_ceiling::kProjectNodes)
static_assert(timeSigProjectOwnerOffset==0x100&&tempoProjectTempoOwnerOffset==0xf8,
              "the project class holds the tempo owner at +0xf8 and the signature owner at +0x100; the "
              "signature owner is therefore at project+0x68 and the tempo owner at project+0x60");
static_assert(timeSigOwnerVtableRva==0x61dac78&&timeSigOwnerGenericVtableRva==0x61db138&&
              timeSigOwnerThirdVtableRva==0x61db240&&timeSigOwnerMapVtableRva==0x61db2a0,
              "signature owner interface vtables, all five stored by ITS OWN ctor 0x31cf5d0");
static_assert(timeSigEventPrimaryVtableRva==0x61da7a0&&timeSigEventGenericVtableRva==0x61dab40&&
              timeSigEventThirdVtableRva==0x61dac48,
              "signature EVENT interface vtables, all three stored by the event ctor 0x31ceda0");
static_assert(timeSigEventNumeratorOffset==0x50&&timeSigEventDenominatorOffset==0x52&&
              timeSigEventPositionOffset==0x48,
              "event field offsets: +0x50 u16 numerator, +0x52 u16 denominator, +0x48 i64 position; the "
              "ctor's `mov qword [rbx+0x50],0x40004` is these two words and nothing else");
static_assert(timeSigNativeUnitsPerFourQuarters==0x780,
              "the host's own bar arithmetic divides 0x780 by the denominator: 1920 == 4*480 == 4*PPQ");

// ── THE PIN TABLE, EMITTED SO THE PC CAN BE CHECKED AGAINST THE IMAGE IT RUNS ON. ──────────────────
// A gate that says only "did not match" is indistinguishable from a gate that says "I looked at nothing",
// and the one time this gate refused on this host it named the wrong cause. Every reply therefore carries
// each site's RVA, length, EXPECTED bytes, the OBSERVED bytes at that RVA, whether they matched, and the
// BASIS of the address -- so a pin that was DERIVED (p5's 60.0, computed from p2's disp32) can never be
// read as a pinned literal. The caller can diff this table against a static analysis instead of trusting a
// boolean.
static const TempoNodePinSite* tempoNodePinSiteByName(const char* name){
    if(!name)return nullptr;
    for(int index=0;index<tempoNodePinSiteCount;++index)
        if(!strcmp(tempoNodePinSites[index].name,name))return &tempoNodePinSites[index];
    return nullptr;
}
static void emitTempoPinSite(FILE* f,const unsigned char* h,const TempoNodePinSite& site){
    fprintf(f,"{\"name\":\"%s\",\"rva\":\"%zx\",\"length\":%llu,\"expected_hex\":\"",
            site.name,site.rva,(unsigned long long)site.size);
    for(size_t byte=0;byte<site.size;++byte)fprintf(f,"%02x",site.bytes[byte]);
    const bool readable=readableNative(h+site.rva,site.size);
    fputs("\",\"observed_hex\":",f);
    if(readable){fputc('"',f);for(size_t byte=0;byte<site.size;++byte)fprintf(f,"%02x",h[site.rva+byte]);fputc('"',f);}
    else fputs("null",f);
    fprintf(f,",\"matched\":%s,\"basis\":\"%s\",\"derivation\":",
            (readable&&! compat_pins::compare(h+site.rva,site.bytes,site.size))?"true":"false",site.basis);
    jsonString(f,site.derivation?site.derivation:"");
    fputc('}',f);
}
static void emitTempoPinTable(FILE* f,const unsigned char* h){
    const char* failed=tempoNodeSnapshotWhichPin(h);
    fprintf(f,"{\"gate\":\"tempoNodeSnapshotBinary\",\"sites_evaluated_in_order\":true,"
              "\"site_count\":%d,\"all_matched\":%s,\"failed_pin\":",
            tempoNodePinSiteCount,failed?"false":"true");
    if(failed)jsonString(f,failed);else fputs("null",f);
    fputs(",\"sites\":[",f);
    for(int index=0;index<tempoNodePinSiteCount;++index){
        if(index)fputc(',',f);
        emitTempoPinSite(f,h,tempoNodePinSites[index]);
    }
    fputs("],\"derived_addresses\":[{\"field\":\"bpm_constant_60_double\",\"rva\":\"5f238b8\","
          "\"basis\":\"derived\",\"derivation\":\"p2 is byte-pinned at RVA 0x31e3d00 and begins "
          "[instruction signature] = movsd xmm1,[rip+0x2d3fbb0]; the operand address is the "
          "next-instruction address 0x31e3d08 plus 0x2d3fbb0 = 0x5f238b8, and the double stored there is "
          "0x404E000000000000 = 60.0. This RVA is DERIVED from a verified instruction, NOT a pinned "
          "literal; the previous value 0x6000318 holds a vtable slot pointer on this image.\"}],"
          "\"why_a_table\":\"a refusal that cannot name the site it refused on reads like a statement "
          "about the image, and it is not one -- five of these six sites matched on the run where this "
          "gate refused and the refusal still said the layout did not match\"}",f);
}
// The failing site as its own object, so a caller does not have to scan the table to find it. Absent a
// failing name this is null, never an empty object that could be mistaken for a pass.
static void emitTempoFailedPin(FILE* f,const unsigned char* h,const char* failed){
    const TempoNodePinSite* site=tempoNodePinSiteByName(failed);
    if(!site){fputs("null",f);return;}
    emitTempoPinSite(f,h,*site);
}

// ── THE IDENTITY, BY SLOT CONTENT RATHER THAN BY "A VTABLE IS THERE". ──────────────────────────────
// Every row compares a named slot of a family vtable against the code-byte-pinned function that slot must
// contain. A wrong image can easily put SOME vtable at 0x61dcb48; it cannot put the 60.0-divider at its
// slot 3 as well. These are memory reads only -- no slot is called, and nothing is written.
struct TempoIdentitySlot {const char* name;size_t vtableRva;size_t slotIndex;size_t expectedTargetRva;const char* citation;};
static const TempoIdentitySlot tempoIdentitySlots[]={
    {"node_interface_slot3_bpm_getter",0x61dcb48,3,0x31e3d00,
     "the exact per-node check captureTempoNativeFrame already makes before it decodes any node"},
    {"node_interface_slot5_curve_type_getter",0x61dcb48,5,0x31e3ce0,
     "tempo-type-formal-stage-provider-candidate.inc:9 = [instruction signature] (mov eax,[rcx+0x20]; ret)"},
    {"owner_slot_0x230_collection_getter",0x61dcb80,0x230/8,0x31eb980,
     "tempo-context-provider-pins.inc p3 = [instruction signature] (mov rax,[rcx+0x58]; ret)"},
    {"collection_slot_0xe0_first_node_getter",0x61dd658,0xe0/8,0x3168af0,
     "native-time-roundtrip-candidate.hpp:19 first-node getter"},
    {"map_slot_0x28_forward_scalar_to_native",0x61dd1d0,0x28/8,0x31dc430,
     "native-time-roundtrip-candidate.hpp:17,35"},
    {"map_slot_0x30_inverse_native_to_scalar",0x61dd1d0,0x30/8,0x31dc850,
     "native-time-roundtrip-candidate.hpp:17,35"},
    // ── THE OWNER PATH ITSELF, MEASURED RATHER THAN ASSERTED. These four rows are what make an ok:true
    // reply evidence that the object found at project+0x60 IS the tempo owner on the image that answered.
    {"owner_generic_slot3_generic_downcast",0x61dd068,3,0x1b72f30,
     "the owner generic interface shares its implementation with the project's generic event interface: "
     "measured 2026-10-23, [0x61dd068+0x18] == [0x61d9058+0x18]"},
    {"owner_generic_slot4_child_iterator_at_end",0x61dd068,4,0x31a7e10,
     "measured 2026-10-23, [0x61dd068+0x20] == [0x61d9058+0x20]: the same end-test the measured "
     "project-tree walk calls on every object it visits"},
    {"owner_generic_slot28_child_iterator",0x61dd068,28,0x31a9890,
     "measured 2026-10-23, [0x61dd068+0xe0] == [0x61d9058+0xe0]: captureTempoNativeFrame's child "
     "iterator is the SAME function the 169-object live walk already called, not a new ABI guess"},
    {"map_slot2_adjustor_thunk_sub_0x1a8",0x61dd1d0,2,0x31e4cc8,
     "sub rcx,0x1a8: the map interface's own MI adjustor recovers the owner by subtracting exactly the "
     "0x1a8 this file adds, which pins owner<->map by CODE and not by arithmetic"},
    {"node_generic_slot2_adjustor_thunk_sub_0x20",0x61dca40,2,0x31e4ca8,
     "sub rcx,0x20: pins the node's generic interface base offset the same way"},
    {"node_interface_slot2_adjustor_thunk_sub_0x40",0x61dcb48,2,0x31e4cb4,
     "sub rcx,0x40: pins the node's interface base offset the same way"},
    {"owner_third_slot2_adjustor_thunk_sub_0x40",0x61dd170,2,0x31e4cec,
     "sub rcx,0x40: the owner's THIRD interface (the word the owner ctor stores at owner+0x40) carries its "
     "own adjustor thunk, so owner+0x40 is pinned by code on the answering image, not only by the pin"},
    {"owner_map_secondary_slot2_adjustor_thunk_sub_0x1b0",0x61dd230,2,0x31e4cd4,
     "sub rcx,0x1b0: the map's secondary interface pins owner+0x1b0, the second word the owner ctor "
     "stores after the map's 0x61dd1d0 at owner+0x1a8"},
};
static const int tempoIdentitySlotCount=(int)(sizeof(tempoIdentitySlots)/sizeof(tempoIdentitySlots[0]));
static void emitTempoIdentitySlots(FILE* f,const unsigned char* h){
    int matched=0;
    for(int index=0;index<tempoIdentitySlotCount;++index){
        void* target=nullptr;
        if(nativePointerAt(const_cast<unsigned char*>(h)+tempoIdentitySlots[index].vtableRva,
                           tempoIdentitySlots[index].slotIndex*sizeof(void*),&target)&&
           target==h+tempoIdentitySlots[index].expectedTargetRva)++matched;
    }
    fprintf(f,"{\"method\":\"each family vtable's named slot must contain the code-byte-pinned function, so "
              "a MATCH is evidence about THIS image and not merely an absence of errors\",\"checks\":%d,"
              "\"matched\":%d,\"all_matched\":%s,\"slots\":[",
            tempoIdentitySlotCount,matched,matched==tempoIdentitySlotCount?"true":"false");
    for(int index=0;index<tempoIdentitySlotCount;++index){
        const TempoIdentitySlot& identity=tempoIdentitySlots[index];
        void* target=nullptr;
        const bool readable=nativePointerAt(const_cast<unsigned char*>(h)+identity.vtableRva,
                                           identity.slotIndex*sizeof(void*),&target)&&target;
        if(index)fputc(',',f);
        fprintf(f,"{\"name\":\"%s\",\"vtable_rva\":\"%zx\",\"slot\":%llu,\"expected_target_rva\":\"%zx\","
                  "\"observed_target_rva\":",
                identity.name,identity.vtableRva,(unsigned long long)identity.slotIndex,
                identity.expectedTargetRva);
        if(readable)fprintf(f,"\"%zx\"",(size_t)(reinterpret_cast<const unsigned char*>(target)-h));
        else fputs("null",f);
        fprintf(f,",\"matched\":%s,\"citation\":\"%s\"}",
                (readable&&target==h+identity.expectedTargetRva)?"true":"false",identity.citation);
    }
    fputs("]}",f);
}

#define TEMPO_MAP_ROOT_CAP     128
#define TEMPO_MAP_ELEMENT_CAP   32
#define TEMPO_MAP_TREE_DEPTH     8
#define TEMPO_MAP_TREE_CAP    4096
#define TEMPO_MAP_NODE_CAP    1024
#define TEMPO_MAP_RAW_BYTES     28

// ── (C) THE DIAGNOSTIC. Same bounded walk as `objectProbeFindTempoInterface`, but it RECORDS instead of
// rejecting. The ONLY calls made are the ones that walk already makes and that were measured safe on this
// project: `project->query`, per-child `query(genericEventID)`, the two iterators (slots 28/4/3), and the
// per-element `query(tempoIID)`. No slot is called on any ELEMENT.
struct TempoWalkElement {
    int rootIndex;int elementIndex;
    size_t vtableRva;bool vtableReadable;
    bool answeredTempoIid;
    bool payloadReadable;
    unsigned char payload[TEMPO_MAP_RAW_BYTES];
};
static int tempoWalkCapture(const unsigned char* moduleBase,TempoWalkElement* out,int capacity,
                            int* roots,int* rootsAnswering,int* elementIterators,int* elements){
    *roots=*rootsAnswering=*elementIterators=*elements=0;
    BridgeUnknown* project=currentProjectOwned();
    if(!project)return -1;
    unsigned char iid[16]={0};
    if(!readableNative(moduleBase+objectProbeTempoIidRva,sizeof(iid))){project->release();return -2;}
    memcpy(iid,moduleBase+objectProbeTempoIidRva,sizeof(iid));
    BridgeUnknown* root=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){
        if(root)root->release();project->release();return -3;
    }
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
    if(!iterator){root->release();project->release();return -4;}
    int collected=0;
    while(*roots<TEMPO_MAP_ROOT_CAP&&!slot<End>(iterator,4)(iterator)){
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child)break;
        const int rootIndex=*roots;++*roots;
        BridgeUnknown* elementRoot=nullptr;
        if(child->query(genericEventID,reinterpret_cast<void**>(&elementRoot))==OK&&elementRoot){
            ++*rootsAnswering;
            BridgeUnknown* elementIterator=slot<Iterator>(elementRoot,28)(elementRoot);
            if(elementIterator){
                ++*elementIterators;
                int elementIndex=0;
                while(elementIndex<TEMPO_MAP_ELEMENT_CAP&&!slot<End>(elementIterator,4)(elementIterator)){
                    BridgeUnknown* element=slot<Next>(elementIterator,3)(elementIterator);
                    if(!element)break;
                    ++elementIndex;++*elements;
                    if(collected>=capacity)continue;
                    TempoWalkElement& record=out[collected++];
                    memset(bridgeTrivialBytes(&record),0,sizeof(record));
                    record.rootIndex=rootIndex;record.elementIndex=elementIndex;
                    void* vtable=nullptr;
                    if(nativePointerAt(element,0,&vtable)&&vtable){
                        auto bytes=reinterpret_cast<unsigned char*>(vtable);
                        if(bytes>=moduleBase&&(size_t)(bytes-moduleBase)<0x8000000){
                            record.vtableRva=(size_t)(bytes-moduleBase);record.vtableReadable=true;
                        }
                    }
                    // The SAME QI the measured walk makes, and the only call this loop makes on an element.
                    BridgeUnknown* hit=nullptr;
                    if(element->query(iid,reinterpret_cast<void**>(&hit))==OK&&hit){
                        record.answeredTempoIid=true;
                        hit->release();
                    }else if(hit)hit->release();
                    // Read-only payload snapshot, so the class can be identified from data as well as from
                    // the vtable. Guarded read; a failure leaves `payloadReadable:false` (unknown, not zero).
                    record.payloadReadable=readableNative(reinterpret_cast<void*>(
                        reinterpret_cast<uintptr_t>(element)+tempoMapNodeSpbOffset),TEMPO_MAP_RAW_BYTES);
                    if(record.payloadReadable)
                        memcpy(record.payload,reinterpret_cast<void*>(
                            reinterpret_cast<uintptr_t>(element)+tempoMapNodeSpbOffset),TEMPO_MAP_RAW_BYTES);
                }
                elementIterator->release();
            }
            elementRoot->release();
        }
    }
    iterator->release();root->release();project->release();
    return collected;
}
static void inspectTempoWalk(FILE* f,const char* argument){
    (void)argument;
    auto host=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    TempoWalkElement seen[TEMPO_MAP_ROOT_CAP*2]={};
    int roots=0,rootsAnswering=0,elementIterators=0,elements=0;
    const int collected=tempoWalkCapture(host,seen,TEMPO_MAP_ROOT_CAP*2,
                                         &roots,&rootsAnswering,&elementIterators,&elements);
    // A ZERO FROM AN INCOMPLETE WALK IS UNKNOWN, NOT NEGATIVE, so the failure has to NAME ITSELF. The
    // recorded hazard is a reply that says `matches:0` when the walk never started; four distinct causes
    // shared one word once already (`transport_object_probe.inc:364-372` replaced them with three names).
    // A non-negative return means the walk COMPLETED, and only then is a zero a statement about the project.
    const char* walkError=collected<0?(collected==-1?"no_current_project"
                             :collected==-2?"pinned_tempo_iid_unreadable"
                             :collected==-3?"project_generic_qi_failed"
                             :"project_root_iterator_unavailable"):nullptr;
    fputs("\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,"
          "\"searched_collection\":\"project -> query(genericEventID) -> slot 28 -> 128 children -> "
          "child query(genericEventID) -> slot 28 -> 32 elements (transport_object_probe.inc:268-302)\","
          "\"pinned_iid_rva\":\"74edd68\",\"pinned_interface_vtable_rva\":\"60fa348\","
          "\"pinned_object_vtable_rva\":\"60f9ea0\","
          "\"identity_note\":\"this walk can only see project-level EVENT ELEMENTS. Tempo-track NODES are "
          "reachable through tempoOwner+0x58 (collection vtable 61dd658, first node vtable 61dc6a0) and are "
          "NOT in this collection. A zero here is a statement about the search, not about the project. "
          "MEASURED 2026-10-23: 169 elements, 0 tempo-family vtables, walk complete -- and the owner turned "
          "out NOT to be a child node at all. It is a MEMBER of the project-class object: project interface "
          "embedded at class+0x98, tempo owner stored at class+0xf8, i.e. OWNER = project+0x60. See "
          "inspect_tempo_owner_walk, which censuses those slots without calling anything.\","
          "\"node_family_vtables\":{\"node_plus_0x00\":\"61dc6a0\",\"node_plus_0x20\":\"61dca40\","
          "\"node_plus_0x40\":\"61dcb48\",\"collection_owner_plus_0x58\":\"61dd658\","
          "\"owner\":\"61dcb80\",\"owner_generic_plus_0x20\":\"61dd068\","
          "\"source\":\"the lea immediates inside the node constructor at RVA 0x31db940, whose 173 bytes "
          "pin p0 byte for byte -- NOT a guess taken from vtable_distribution\"},"
          "\"how_to_read_vtable_distribution\":\"compare every key against node_family_vtables before "
          "pinning anything. Measured 2026-10-23 on Cubase 15.0.30.287: the distribution was "
          "{5f419b0:2, 61e3fd8:3, 5f96c88:3, 5f3fd10:3, 61e5e68:1} and NONE of those five is a node-family "
          "vtable -- so no element of this walk is a tempo node, and vtable 0x5f96c88 is NOT the "
          "tempo-node class. Every one of those elements has 0.0 as the float at +0x48, which "
          "decodeTempoNativeNodePayload rejects by design (spbRaw<=0), so their +0x48/+0x50/+0x58/+0x60 "
          "bytes cannot be decoded into a PPQ position and a BPM at all.\",",f);
    fprintf(f,"\"walk_completed\":%s,\"walk_error\":",walkError?"false":"true");
    if(walkError)jsonString(f,walkError);else fputs("null",f);
    fputs(",\"vtable_distribution\":{",f);
    // Distinct vtable RVAs seen, with counts: the whole point is to PIN the real class from evidence.
    size_t distinct[TEMPO_MAP_ROOT_CAP*2]={};int counts[TEMPO_MAP_ROOT_CAP*2]={};int distinctCount=0;
    for(int i=0;i<collected;++i){
        if(!seen[i].vtableReadable)continue;
        int at=-1;
        for(int d=0;d<distinctCount;++d)if(distinct[d]==seen[i].vtableRva){at=d;break;}
        if(at<0){at=distinctCount++;distinct[at]=seen[i].vtableRva;counts[at]=0;}
        ++counts[at];
    }
    for(int d=0;d<distinctCount;++d){
        if(d)fputc(',',f);
        fprintf(f,"\"%zx\":%d",distinct[d],counts[d]);
    }
    fprintf(f,"},\"elements\":{");
    for(int i=0;i<collected;++i){
        TempoWalkElement& record=seen[i];
        if(i)fputc(',',f);
        fprintf(f,"\"%d_%d\":{\"vtable_rva\":",record.rootIndex,record.elementIndex);
        if(record.vtableReadable)fprintf(f,"\"%zx\"",record.vtableRva);else fputs("null",f);
        fprintf(f,",\"answered_pinned_tempo_iid\":%s,\"payload_48_to_63_readable\":%s",
                record.answeredTempoIid?"true":"false",record.payloadReadable?"true":"false");
        if(record.payloadReadable){
            fputs(",\"payload_48_to_63_hex\":\"",f);
            for(int b=0;b<TEMPO_MAP_RAW_BYTES;++b)fprintf(f,"%02x",record.payload[b]);
            float spb=0;memcpy(&spb,record.payload,sizeof(spb));
            fputs("\",\"float_at_plus48\":",f);
            if(std::isfinite(spb))fprintf(f,"%.9g",(double)spb);else fputs("null",f);
        }
        fputc('}',f);
    }
    fprintf(f,"},\"counts\":{\"roots_visited\":%d,\"roots_answering_event_id\":%d,"
              "\"element_iterators_ok\":%d,\"elements_visited\":%d,\"elements_recorded\":%d},"
              "\"how_to_use_it\":\"if every element here has the SAME vtable and none answered the pinned "
              "IID, the tempo map lives in a different object graph -- read it with inspect_tempo_map, which "
              "does not use this collection at all. Do not widen the IID list from this table alone.\","
              "\"unknown_is_not_negative\":\"a truncated or unreadable run is reported as such; never read "
              "it as 'there is no tempo'\"}",roots,rootsAnswering,elementIterators,elements,collected);
}

// ── THE OWNER CENSUS: EVERY SLOT THE BRIDGE CAN ACTUALLY REACH, ASKED WITHOUT CALLING ANYTHING. ────
// `inspect_tempo_walk` above answers "is the owner a child node of the project's event tree": measured
// no (169 elements, 0 matches, walk complete). This answers the other direction -- "is the owner a
// MEMBER of the objects the bridge already holds" -- and it answers it by reading qwords, never by
// calling a slot, so it cannot crash the host on an unproven ABI and it can be run repeatedly.
//
// Three bases, because those are the three the bridge can name without a Part selector:
//   project        the retained project interface object (vtable 61d9160)
//   project_class  project - 0x98, the object that interface is EMBEDDED in (two vtables verify it)
//   project_data   [project_class+0xe0], the project-data object (61d93e8, project_history.inc:33)
// Every 8-byte slot in the first TEMPO_OWNER_SCAN_BYTES of each base is probed. A slot is a CANDIDATE
// when it is a readable pointer whose first qword lies inside the host image, i.e. when it looks like an
// object with a vtable. Each candidate is reported with its vtable RVA, which pinned tempo-family class
// that RVA belongs to, whether the FULL owner chain holds at that address, and whether the 28 bytes at
// +0x48 match the tempo-node payload signature (float SPB in [0.25,1.0] and a finite +0x58 position).
// That last test is what would name a NODE, which is stronger evidence than a vtable RVA alone.
#define TEMPO_OWNER_SCAN_BYTES    0x400
#define TEMPO_OWNER_SCAN_BASES       3
#define TEMPO_OWNER_SCAN_RECORDS    24
struct TempoOwnerCensusRecord {
    const char* base;size_t offset;uintptr_t target;size_t vtableRva;const char* family;
    bool ownerPrimary,ownerGeneric,ownerThird,ownerMap,ownerCollection,chainComplete;
    bool payloadReadable,curveReadable,nodeSignature;
    float spb;double position;int curve;
    bool fastReadable;float fastBpm;unsigned char fastMode;
    // The signature chain, probed with the same pointer-window checks. `sigChainComplete` carries the
    // same meaning as `chainComplete` does for tempo: five vtable words at five offsets in ONE object is
    // an identity no other object type on this image has been shown to hold.
    bool sigPrimary,sigGeneric,sigThird,sigMap,sigCollection,sigChainComplete;
    bool sigPayloadReadable;int sigNumerator,sigDenominator;long long sigPosition;
};
static const char* tempoFamilyName(size_t rva){
    if(rva==tempoMapOwnerVtableRva)return "owner_primary";
    if(rva==tempoMapOwnerGenericVtableRva)return "owner_generic";
    if(rva==tempoOwnerThirdVtableRva)return "owner_third";
    if(rva==tempoOwnerMapVtableRva)return "owner_map";
    if(rva==tempoOwnerMapSecondaryVtableRva)return "owner_map_secondary";
    if(rva==tempoMapCollectionVtableRva)return "node_collection";
    if(rva==tempoMapNodePrimaryVtableRva)return "node_primary";
    if(rva==tempoMapNodeGenericVtableRva)return "node_generic";
    if(rva==tempoMapNodeIfaceVtableRva)return "node_interface";
    if(rva==tempoProjectClassVtableRva)return "project_class";
    if(rva==tempoProjectClassGenericVtableRva)return "project_class_generic";
    if(rva==tempoProjectInterfaceVtableRva)return "project_interface";
    if(rva==tempoProjectDataVtableRva)return "project_data";
    // ── THE SIGNATURE FAMILY. Named here so the SAME census that confirmed the tempo owner by printing a
    // row can confirm the signature owner. Without these six names a slot holding a signature interface
    // is FILTERED OUT of the rows (`if(!(probe.family||...))continue`) and its absence would read as
    // "nothing is there" -- which is the one thing a census must never do.
    if(rva==timeSigOwnerVtableRva)return "signature_owner_primary";
    if(rva==timeSigOwnerGenericVtableRva)return "signature_owner_generic";
    if(rva==timeSigOwnerThirdVtableRva)return "signature_owner_third";
    if(rva==timeSigOwnerMapVtableRva)return "signature_owner_map";
    if(rva==timeSigOwnerMapSecondaryVtableRva)return "signature_owner_map_secondary";
    if(rva==timeSigCollectionVtableRva)return "signature_event_collection";
    if(rva==timeSigEventPrimaryVtableRva)return "signature_event_primary";
    if(rva==timeSigEventGenericVtableRva)return "signature_event_generic";
    if(rva==timeSigEventThirdVtableRva)return "signature_event_third";
    return nullptr;
}
// Reads one candidate the way the map read will have to: pointer-window checks only, no slot call.
static void tempoOwnerCensusProbe(const unsigned char* h,uintptr_t target,TempoOwnerCensusRecord& r){
    r.ownerPrimary=r.ownerGeneric=r.ownerThird=r.ownerMap=r.ownerCollection=false;
    r.chainComplete=r.payloadReadable=r.curveReadable=r.nodeSignature=r.fastReadable=false;
    void* raw=nullptr;
    r.ownerPrimary=nativePointerAt((void*)target,0x00,&raw)&&raw==h+tempoMapOwnerVtableRva;
    r.ownerGeneric=nativePointerAt((void*)target,tempoOwnerGenericOffset,&raw)&&raw==h+tempoMapOwnerGenericVtableRva;
    r.ownerThird=nativePointerAt((void*)target,0x40,&raw)&&raw==h+tempoOwnerThirdVtableRva;
    r.ownerMap=nativePointerAt((void*)target,tempoOwnerMapOffset,&raw)&&raw==h+tempoOwnerMapVtableRva;
    if(nativePointerAt((void*)target,tempoOwnerCollectionOffset,&raw)&&raw){
        const uintptr_t collection=(uintptr_t)raw;void* cv=nullptr;
        r.ownerCollection=nativePointerAt((void*)collection,0,&cv)&&cv==h+tempoMapCollectionVtableRva;
    }
    r.chainComplete=r.ownerPrimary&&r.ownerGeneric&&r.ownerThird&&r.ownerMap&&r.ownerCollection;
    if(r.ownerMap){
        const uintptr_t map=target+tempoOwnerMapOffset;
        if(readableNative((void*)(map+tempoMapFastModeOffset),1)){
            memcpy(&r.fastMode,(void*)(map+tempoMapFastModeOffset),1);
            if(readableNative((void*)(map+tempoMapFastBpmOffset),4)){
                memcpy(&r.fastBpm,(void*)(map+tempoMapFastBpmOffset),4);
                r.fastReadable=std::isfinite(r.fastBpm);
            }
        }
    }
    // The node payload signature. A node's SPB is 60/BPM, so 0.25..1.0 covers 60..240 BPM -- deliberately
    // wide -- and the flag is named `node_signature`, never "this is a node".
    if(readableNative((void*)(target+tempoMapNodeSpbOffset),TEMPO_MAP_RAW_BYTES)){
        memcpy(&r.spb,(void*)(target+tempoMapNodeSpbOffset),4);
        memcpy(&r.position,(void*)(target+tempoMapNodePpqOffset),8);
        r.payloadReadable=true;
        r.nodeSignature=std::isfinite(r.spb)&&r.spb>=0.25f&&r.spb<=1.0f&&std::isfinite(r.position);
    }
    if(readableNative((void*)(target+tempoMapNodeCurveOffset),4)){
        memcpy(&r.curve,(void*)(target+tempoMapNodeCurveOffset),4);r.curveReadable=true;
    }
    // ── THE SIGNATURE CHAIN, by the same rule: every hop verified by its own vtable word, nothing called.
    r.sigPrimary=r.sigGeneric=r.sigThird=r.sigMap=r.sigCollection=r.sigChainComplete=false;
    r.sigPayloadReadable=false;r.sigNumerator=r.sigDenominator=0;r.sigPosition=0;
    r.sigPrimary=nativePointerAt((void*)target,0x00,&raw)&&raw==h+timeSigOwnerVtableRva;
    r.sigGeneric=nativePointerAt((void*)target,timeSigOwnerGenericOffset,&raw)&&raw==h+timeSigOwnerGenericVtableRva;
    r.sigThird=nativePointerAt((void*)target,timeSigOwnerThirdOffset,&raw)&&raw==h+timeSigOwnerThirdVtableRva;
    r.sigMap=nativePointerAt((void*)target,timeSigOwnerMapOffset,&raw)&&raw==h+timeSigOwnerMapVtableRva;
    if(nativePointerAt((void*)target,timeSigCollectionOffset,&raw)&&raw){
        const uintptr_t collection=(uintptr_t)raw;void* cv=nullptr;
        r.sigCollection=nativePointerAt((void*)collection,0,&cv)&&cv==h+timeSigCollectionVtableRva;
    }
    r.sigChainComplete=r.sigPrimary&&r.sigGeneric&&r.sigThird&&r.sigMap&&r.sigCollection;
    // A SIGNATURE EVENT is candidate-shaped too, and its payload is read only after its three vtables
    // hold. The two words are reported as signed 16-bit; sanity is judged by the CALLER, so a census row
    // can never look like a validated signature.
    if(nativePointerAt((void*)target,0x00,&raw)&&raw==h+timeSigEventPrimaryVtableRva){
        void* gv=nullptr,*th=nullptr;
        if(nativePointerAt((void*)target,0x20,&gv)&&gv==h+timeSigEventGenericVtableRva&&
           nativePointerAt((void*)target,0x40,&th)&&th==h+timeSigEventThirdVtableRva&&
           readableNative((void*)(target+timeSigEventPositionOffset),timeSigEventPayloadBytes)){
            long long position=0;short num=0,den=0;
            memcpy(&position,(void*)(target+timeSigEventPositionOffset),8);
            memcpy(&num,(void*)(target+timeSigEventNumeratorOffset),2);
            memcpy(&den,(void*)(target+timeSigEventDenominatorOffset),2);
            r.sigPosition=position;r.sigNumerator=(int)num;r.sigDenominator=(int)den;
            r.sigPayloadReadable=true;
        }
    }
}
// ── THE SIGNATURE OWNER, FOUND BY THE SAME KIND OF POINTER PATH, AND NEVER BY A GUESS. ────────────
// `project_class+0x100` is DERIVED from the project-class ctor (0x31bebf0), not searched for. It is
// accepted only when SIX independent words hold: the five interface vtables the signature owner's own
// ctor stores, and the collection vtable behind [owner+0x58]. Every check is a pointer-window read; this
// function calls NOTHING, so it is safe to run on any host, including one where the layout differs.
// The unique-or-refuse rule is kept the way the tempo owner keeps it: the derived slot is either right
// (six words) or the read refuses by name. The census is the DIAGNOSTIC for a refusal, never a picker.
struct TimeSignatureOwnerFind {
    bool ok;
    uintptr_t projectClass,sigOwner,sigGeneric,sigMap,sigCollection;
    size_t ownerVtableRva,genericVtableRva,thirdVtableRva,mapVtableRva,mapSecondaryVtableRva;
    size_t collectionVtableRva,childIteratorRva;
    bool primaryOk,genericOk,thirdOk,mapOk,mapSecondaryOk,collectionOk,childIteratorOk;
    bool listPinsOk;
    const char* listPinFailed;
    const char* listPinFailedHex;
    const char* error;
};
static TimeSignatureOwnerFind findTimeSignatureOwner(const unsigned char* h,uintptr_t projectClass){
    TimeSignatureOwnerFind r{};
    r.projectClass=projectClass;
    if(!projectClass){r.error="signature_project_class_unavailable";return r;}
    void* raw=nullptr;
    if(!nativePointerAt((void*)projectClass,0x00,&raw)||raw!=h+tempoProjectClassVtableRva){
        r.error="signature_project_class_vtable_mismatch";return r;}
    if(!nativePointerAt((void*)projectClass,0x20,&raw)||raw!=h+tempoProjectClassGenericVtableRva){
        r.error="signature_project_class_generic_vtable_mismatch";return r;}
    if(!nativePointerAt((void*)projectClass,timeSigProjectOwnerOffset,&raw)||!raw){
        r.error="signature_owner_slot_unreadable_or_null";return r;}
    const uintptr_t owner=(uintptr_t)raw;r.sigOwner=owner;
    // The five interface words, each named so the reply says WHICH hop failed.
    r.primaryOk=nativePointerAt((void*)owner,0x00,&raw)&&raw==h+timeSigOwnerVtableRva;
    if(nativePointerAt((void*)owner,0x00,&raw)&&raw)
        r.ownerVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.primaryOk){r.error="signature_owner_vtable_mismatch";return r;}
    r.genericOk=nativePointerAt((void*)owner,timeSigOwnerGenericOffset,&raw)&&raw==h+timeSigOwnerGenericVtableRva;
    if(nativePointerAt((void*)owner,timeSigOwnerGenericOffset,&raw)&&raw)
        r.genericVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.genericOk){r.error="signature_owner_generic_vtable_mismatch";return r;}
    r.thirdOk=nativePointerAt((void*)owner,timeSigOwnerThirdOffset,&raw)&&raw==h+timeSigOwnerThirdVtableRva;
    if(nativePointerAt((void*)owner,timeSigOwnerThirdOffset,&raw)&&raw)
        r.thirdVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.thirdOk){r.error="signature_owner_third_vtable_mismatch";return r;}
    r.mapOk=nativePointerAt((void*)owner,timeSigOwnerMapOffset,&raw)&&raw==h+timeSigOwnerMapVtableRva;
    if(nativePointerAt((void*)owner,timeSigOwnerMapOffset,&raw)&&raw)
        r.mapVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.mapOk){r.error="signature_owner_map_vtable_mismatch";return r;}
    r.mapSecondaryOk=nativePointerAt((void*)owner,0x1b0,&raw)&&raw==h+timeSigOwnerMapSecondaryVtableRva;
    if(nativePointerAt((void*)owner,0x1b0,&raw)&&raw)
        r.mapSecondaryVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.mapSecondaryOk){r.error="signature_owner_map_secondary_vtable_mismatch";return r;}
    r.sigGeneric=(uintptr_t)owner+timeSigOwnerGenericOffset;
    r.sigMap=(uintptr_t)owner+timeSigOwnerMapOffset;
    if(!nativePointerAt((void*)owner,timeSigCollectionOffset,&raw)||!raw){
        r.error="signature_event_collection_unreadable_or_null";return r;}
    const uintptr_t collection=(uintptr_t)raw;r.sigCollection=collection;
    r.collectionOk=nativePointerAt((void*)collection,0x00,&raw)&&raw==h+timeSigCollectionVtableRva;
    if(nativePointerAt((void*)collection,0x00,&raw)&&raw)
        r.collectionVtableRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
    if(!r.collectionOk){r.error="signature_event_collection_vtable_mismatch";return r;}
    // ── INFORMATIONAL ONLY: the tempo owner's child-iterator slot, reported so the difference stays
    // visible in the reply instead of being quietly dropped. It is NOT a gate; on the live host it does
    // not hold on this class (2026-10-24) and the list pins below are what actually authorise the walk.
    r.childIteratorOk=false;r.childIteratorRva=0;
    if(nativePointerAt((void*)r.sigGeneric,timeSigChildIteratorSlot*8,&raw)&&raw){
        r.childIteratorRva=(size_t)(reinterpret_cast<const unsigned char*>(raw)-h);
        r.childIteratorOk=r.childIteratorRva==timeSigChildIteratorRva;
    }
    // ── THE LIST LAYOUT, PINNED BY INSTRUCTION BYTES BEFORE ANY NODE IS READ. ────────────────────
    // The walk reads `[collection+0xb0]` and then `[node+0x10]`; both are single instructions in the
    // host's own iterator, and both are compared here byte for byte. A build that moved either refuses
    // by name instead of following a wrong field.
    r.listPinsOk=true;r.listPinFailed=nullptr;r.listPinFailedHex=nullptr;
    for(int index=0;index<timeSignatureListPinCount&&r.listPinsOk;++index){
        const TimeSignatureListPin& pin=timeSignatureListPins[index];
        const size_t want=pin.length;
        if(want>16||want*2+1>sizeof(timeSignatureListPinHexBuffer)){r.listPinsOk=false;r.listPinFailed=pin.name;break;}
        if(!readableNative((void*)(h+pin.rva),want)){r.listPinsOk=false;r.listPinFailed=pin.name;break;}
        char observed[40]={0};
        const unsigned char* bytes=reinterpret_cast<const unsigned char*>(h+pin.rva);
        for(size_t i=0;i<want;++i)sprintf_s(observed+i*2,3,"%02x",bytes[i]);
        if(compat_pins::compare(bytes,pin.expectedHex,want)!=0){
            r.listPinsOk=false;r.listPinFailed=pin.name;r.listPinFailedHex=observed;break;
        }
    }
    if(!r.listPinsOk){r.error="signature_node_list_pin_mismatch";return r;}
    r.ok=true;r.error=nullptr;
    return r;
}
static bool emitTimeSignatureListPins(FILE* f,const unsigned char* h);
static void emitTimeSignatureOwnerFind(FILE* f,const TimeSignatureOwnerFind& r,const unsigned char* h){
    fputs("{\"field\":\"project_class+0x100 == project+0x68\",\"error\":",f);
    if(r.error)jsonString(f,r.error);else fputs("null",f);
    fprintf(f,",\"project_class\":\"%llx\",\"signature_owner\":\"%llx\",\"signature_owner_generic\":\"%llx\","
               "\"signature_owner_map\":\"%llx\",\"signature_event_collection\":\"%llx\",",
            (unsigned long long)r.projectClass,(unsigned long long)r.sigOwner,
            (unsigned long long)r.sigGeneric,(unsigned long long)r.sigMap,
            (unsigned long long)r.sigCollection);
    fprintf(f,"\"owner_vtable_rva\":\"%zx\",\"expected_owner_vtable_rva\":\"%zx\","
              "\"generic_vtable_rva\":\"%zx\",\"expected_generic_vtable_rva\":\"%zx\","
              "\"third_vtable_rva\":\"%zx\",\"expected_third_vtable_rva\":\"%zx\","
              "\"map_vtable_rva\":\"%zx\",\"expected_map_vtable_rva\":\"%zx\","
              "\"map_secondary_vtable_rva\":\"%zx\",\"expected_map_secondary_vtable_rva\":\"%zx\","
              "\"collection_vtable_rva\":\"%zx\",\"expected_collection_vtable_rva\":\"%zx\","
              "\"child_iterator_rva\":\"%zx\",\"expected_child_iterator_rva\":\"%zx\",",
            r.ownerVtableRva,timeSigOwnerVtableRva,r.genericVtableRva,timeSigOwnerGenericVtableRva,
            r.thirdVtableRva,timeSigOwnerThirdVtableRva,r.mapVtableRva,timeSigOwnerMapVtableRva,
            r.mapSecondaryVtableRva,timeSigOwnerMapSecondaryVtableRva,
            r.collectionVtableRva,timeSigCollectionVtableRva,
            r.childIteratorRva,timeSigChildIteratorRva);
    fprintf(f,"\"primary_matched\":%s,\"generic_matched\":%s,\"third_matched\":%s,\"map_matched\":%s,"
              "\"map_secondary_matched\":%s,\"collection_matched\":%s,\"child_iterator_matched\":%s,",
            r.primaryOk?"true":"false",r.genericOk?"true":"false",r.thirdOk?"true":"false",
            r.mapOk?"true":"false",r.mapSecondaryOk?"true":"false",r.collectionOk?"true":"false",
            r.childIteratorOk?"true":"false");
    fputs("\"child_iterator_note\":\"the tempo owner's child-iterator slot, reported for comparison and "
          "NOT used to gate: the signature owner does not expose its event list through that slot\","
          "\"list_pins\":",f);
    const bool listOk=emitTimeSignatureListPins(f,h);
    fprintf(f,",\"list_pins_matched\":%s,\"list_pin_failed\":",listOk?"true":"false");
    if(r.listPinFailed&&!r.listPinsOk)jsonString(f,r.listPinFailed);else fputs("null",f);
    fputs(",\"list_pin_observed_hex\":",f);
    if(r.listPinFailedHex&&!r.listPinsOk)jsonString(f,r.listPinFailedHex);else fputs("null",f);
    fprintf(f,",\"ok\":%s}",r.ok?"true":"false");
}
static bool emitTimeSignatureListPins(FILE* f,const unsigned char* h){
    // The walk's authorisation, emitted as its own table so a refusal can name the window that moved and
    // show what was there instead.
    fputs("[",f);
    bool all=true;
    for(int index=0;index<timeSignatureListPinCount;++index){
        const TimeSignatureListPin& pin=timeSignatureListPins[index];
        const size_t want=pin.length;
        char observed[40]={0};
        bool readable=readableNative((void*)(h+pin.rva),want);
        if(readable){
            const unsigned char* bytes=reinterpret_cast<const unsigned char*>(h+pin.rva);
            for(size_t i=0;i<want&&i<16;++i)sprintf_s(observed+i*2,3,"%02x",bytes[i]);
        }
        const bool matched=readable&&compat_pins::compare(reinterpret_cast<const unsigned char*>(h+pin.rva),pin.expectedHex,want)==0;
        if(!matched)all=false;
        if(index)fputc(',',f);
        fputs("{\"name\":",f);
        jsonString(f,pin.name);
        fprintf(f,",\"rva\":\"%zx\",\"length\":%d,\"expected_hex\":null,\"expected_sha256\":\"%s\",\"observed_hex\":",pin.rva,
                (int)want,compat_pins::fingerprint(pin.expectedHex));
        if(readable)jsonString(f,observed);else fputs("null",f);
        fprintf(f,",\"readable\":%s,\"matched\":%s}",readable?"true":"false",matched?"true":"false");
    }
    fputc(']',f);
    return all;
}

static void inspectTempoOwnerWalk(FILE* f,const char* argument){
    (void)argument;
    auto h=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    BridgeUnknown* project=currentProjectOwned();
    if(!project){
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"error\":\"no_current_project\","
              "\"why\":\"currentProjectOwned() returned nothing, so there is no base object to census. That "
              "is a statement about the bridge's project handle, not about the tempo track.\"}",f);
        return;
    }
    const uintptr_t base=(uintptr_t)project;
    fputs("\"ok\":true,\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,"
          "\"method\":\"every 8-byte slot of three bases is READ, never called: the project interface "
          "object, the class object it is embedded in (project-0x98), and [class+0xe0] when that is the "
          "project-data object. A slot is a candidate when it points at a readable object whose first "
          "qword lies inside the host image.\",",f);
    void* vt=nullptr;size_t projectVt=0;bool projectOk=false;
    if(nativePointerAt(project,0,&vt)&&vt){
        projectVt=(size_t)(reinterpret_cast<const unsigned char*>(vt)-h);
        projectOk=projectVt==tempoProjectInterfaceVtableRva;
    }
    fprintf(f,"\"project\":{\"address\":\"%llx\",\"vtable_rva\":\"%zx\",\"expected_vtable_rva\":\"%zx\","
              "\"matched\":%s},",
            (unsigned long long)base,projectVt,tempoProjectInterfaceVtableRva,projectOk?"true":"false");
    uintptr_t classBase=0;size_t classVt=0,classGenericVt=0;bool classOk=false;
    if(base>tempoProjectInterfaceOffset){
        classBase=base-tempoProjectInterfaceOffset;
        if(nativePointerAt((void*)classBase,0,&vt)&&vt)
            classVt=(size_t)(reinterpret_cast<const unsigned char*>(vt)-h);
        if(nativePointerAt((void*)classBase,0x20,&vt)&&vt)
            classGenericVt=(size_t)(reinterpret_cast<const unsigned char*>(vt)-h);
        classOk=classVt==tempoProjectClassVtableRva&&classGenericVt==tempoProjectClassGenericVtableRva;
    }
    fprintf(f,"\"project_class\":{\"derivation\":\"project - 0x98: the ctor at 0x31bec00 stores the "
              "project interface at class+0x98, so an object whose [0x00] is 61d9160 IS the embedded "
              "interface\",\"address\":\"%llx\",\"primary_vtable_rva\":\"%zx\",\"expected_primary\":"
              "\"%zx\",\"generic_vtable_rva\":\"%zx\",\"expected_generic\":\"%zx\",\"matched\":%s},",
            (unsigned long long)classBase,classVt,tempoProjectClassVtableRva,classGenericVt,
            tempoProjectClassGenericVtableRva,classOk?"true":"false");
    uintptr_t dataBase=0;size_t dataVt=0;bool dataOk=false;
    if(classBase){
        void* raw=nullptr;
        if(nativePointerAt((void*)classBase,tempoProjectDataOffset,&raw)&&raw){
            dataBase=(uintptr_t)raw;void* dv=nullptr;
            if(nativePointerAt((void*)dataBase,0,&dv)&&dv){
                dataVt=(size_t)(reinterpret_cast<const unsigned char*>(dv)-h);
                dataOk=dataVt==tempoProjectDataVtableRva;
            }
        }
    }
    fprintf(f,"\"project_data\":{\"derivation\":\"[project_class+0xe0]\",\"address\":\"%llx\","
              "\"vtable_rva\":\"%zx\",\"expected_vtable_rva\":\"%zx\",\"matched\":%s},",
            (unsigned long long)dataBase,dataVt,tempoProjectDataVtableRva,dataOk?"true":"false");
    // The DERIVED owner slot, probed on its own so a reader does not have to find it among the census rows.
    {
        const char* derivedError=nullptr;uintptr_t owner=0;
        if(!classOk)derivedError="project_class_not_recognised";
        else if(!nativePointerAt((void*)classBase,tempoProjectTempoOwnerOffset,&vt)||!vt)
            derivedError="owner_slot_unreadable_or_null";
        else owner=(uintptr_t)vt;
        TempoOwnerCensusRecord probed{};
        probed.target=owner;
        if(owner){
            void* ov=nullptr;
            if(nativePointerAt((void*)owner,0,&ov)&&ov)
                probed.vtableRva=(size_t)(reinterpret_cast<const unsigned char*>(ov)-h);
            probed.family=tempoFamilyName(probed.vtableRva);
            tempoOwnerCensusProbe(h,owner,probed);
        }
        fputs("\"derived_owner_slot\":{\"field\":\"project_class+0xf8 == project+0x60\",\"error\":",f);
        if(derivedError)jsonString(f,derivedError);else fputs("null",f);
        fprintf(f,",\"target\":\"%llx\",\"vtable_rva\":",(unsigned long long)owner);
        if(owner)fprintf(f,"\"%zx\"",probed.vtableRva);else fputs("null",f);
        fputs(",\"family\":",f);
        if(probed.family)jsonString(f,probed.family);else fputs("null",f);
        fprintf(f,",\"owner_primary\":%s,\"owner_generic\":%s,\"owner_third\":%s,\"owner_map\":%s,"
                   "\"owner_collection\":%s,\"chain_complete\":%s}",
                probed.ownerPrimary?"true":"false",probed.ownerGeneric?"true":"false",
                probed.ownerThird?"true":"false",probed.ownerMap?"true":"false",
                probed.ownerCollection?"true":"false",probed.chainComplete?"true":"false");
    }
    // ── THE DERIVED SIGNATURE SLOT, probed the same way and emitted right beside the tempo owner so one
    // reply answers both. This is the STAGE-1 confirmation: it makes no call, so a row here is evidence
    // that costs nothing, and a failure names the hop instead of reading a guessed offset.
    {
        const TimeSignatureOwnerFind sig=findTimeSignatureOwner(h,classBase);
        fputs(",\"derived_signature_owner_slot\":",f);
        emitTimeSignatureOwnerFind(f,sig,h);
    }
    static TempoOwnerCensusRecord records[TEMPO_OWNER_SCAN_RECORDS];
    const char* baseNames[TEMPO_OWNER_SCAN_BASES]={"project","project_class","project_data"};
    const uintptr_t baseValues[TEMPO_OWNER_SCAN_BASES]={base,classBase,dataBase};
    const bool baseValid[TEMPO_OWNER_SCAN_BASES]={projectOk,classOk,dataOk};
    int recordCount=0,qwordsProbed=0,qwordsNonZero=0,qwordsUnreadable=0,qwordsWithVtable=0;
    int familyHits=0,nodeSignatures=0,chainCompleteHits=0,basesUsed=0;bool truncated=false;
    for(int b=0;b<TEMPO_OWNER_SCAN_BASES;++b){
        if(!baseValues[b]||!baseValid[b])continue;
        ++basesUsed;
        for(size_t offset=0;offset<TEMPO_OWNER_SCAN_BYTES;offset+=sizeof(void*)){
            void* raw=nullptr;
            ++qwordsProbed;
            if(!nativePointerAt((void*)baseValues[b],offset,&raw)){++qwordsUnreadable;continue;}
            if(!raw)continue;
            ++qwordsNonZero;
            const uintptr_t target=(uintptr_t)raw;void* cv=nullptr;
            if(!nativePointerAt((void*)target,0,&cv)||!cv)continue;
            const size_t rva=(size_t)(reinterpret_cast<const unsigned char*>(cv)-h);
            if(rva>=0x8000000)continue;   // not an in-image vtable: not an object of this project graph
            ++qwordsWithVtable;
            TempoOwnerCensusRecord probe{};
            probe.target=target;probe.vtableRva=rva;probe.family=tempoFamilyName(rva);
            tempoOwnerCensusProbe(h,target,probe);
            if(probe.family)++familyHits;
            if(probe.nodeSignature)++nodeSignatures;
            if(probe.chainComplete)++chainCompleteHits;
            if(!(probe.family||probe.nodeSignature||probe.chainComplete))continue;
            if(recordCount>=TEMPO_OWNER_SCAN_RECORDS){truncated=true;continue;}
            TempoOwnerCensusRecord& row=records[recordCount++];
            row=probe;row.base=baseNames[b];row.offset=offset;
        }
    }
    fprintf(f,",\"census\":{\"bases_used\":%d,\"bytes_per_base\":%d,\"qwords_probed\":%d,"
              "\"qwords_nonzero\":%d,\"qwords_unreadable\":%d,\"qwords_pointing_at_an_image_vtable\":%d,"
              "\"family_hits\":%d,\"node_signature_hits\":%d,\"owner_chain_complete_hits\":%d,"
              "\"records\":%d,\"records_cap\":%d,\"truncated\":%s,\"rows\":[",
            basesUsed,TEMPO_OWNER_SCAN_BYTES,qwordsProbed,qwordsNonZero,qwordsUnreadable,qwordsWithVtable,
            familyHits,nodeSignatures,chainCompleteHits,recordCount,TEMPO_OWNER_SCAN_RECORDS,
            truncated?"true":"false");
    for(int i=0;i<recordCount;++i){
        const TempoOwnerCensusRecord& r=records[i];
        if(i)fputc(',',f);
        fprintf(f,"{\"base\":\"%s\",\"offset\":\"%zx\",\"target\":\"%llx\",\"vtable_rva\":\"%zx\","
                  "\"family\":",r.base,r.offset,(unsigned long long)r.target,r.vtableRva);
        if(r.family)jsonString(f,r.family);else fputs("null",f);
        fprintf(f,",\"owner_primary\":%s,\"owner_generic\":%s,\"owner_third\":%s,\"owner_map\":%s,"
                   "\"owner_collection\":%s,\"chain_complete\":%s,\"fast_path_bpm\":",
                r.ownerPrimary?"true":"false",r.ownerGeneric?"true":"false",r.ownerThird?"true":"false",
                r.ownerMap?"true":"false",r.ownerCollection?"true":"false",r.chainComplete?"true":"false");
        if(r.fastReadable)fprintf(f,"%.9g",(double)r.fastBpm);else fputs("null",f);
        fprintf(f,",\"fast_path_mode\":%s,\"float_at_plus48\":",
                r.fastReadable?(r.fastMode?"true":"false"):"null");
        if(r.payloadReadable&&std::isfinite(r.spb))fprintf(f,"%.9g",(double)r.spb);else fputs("null",f);
        fputs(",\"double_at_plus58\":",f);
        if(r.payloadReadable&&std::isfinite(r.position))fprintf(f,"%.17g",r.position);else fputs("null",f);
        fputs(",\"int32_at_plus60\":",f);
        if(r.curveReadable)fprintf(f,"%d",r.curve);else fputs("null",f);
        fprintf(f,",\"node_signature\":%s",r.nodeSignature?"true":"false");
        // The signature chain, per row. A row at offset 0x100 of the class object with
        // sig_chain_complete:true IS the signature owner -- that is the whole point of these fields.
        fprintf(f,",\"sig_primary\":%s,\"sig_generic\":%s,\"sig_third\":%s,\"sig_map\":%s,"
                   "\"sig_collection\":%s,\"sig_chain_complete\":%s",
                r.sigPrimary?"true":"false",r.sigGeneric?"true":"false",r.sigThird?"true":"false",
                r.sigMap?"true":"false",r.sigCollection?"true":"false",
                r.sigChainComplete?"true":"false");
        if(r.sigPayloadReadable){
            fprintf(f,",\"sig_payload_readable\":true,\"sig_numerator\":%d,\"sig_denominator\":%d,"
                       "\"sig_position\":%lld",r.sigNumerator,r.sigDenominator,r.sigPosition);
        }else{
            fputs(",\"sig_payload_readable\":false,\"sig_numerator\":null,\"sig_denominator\":null,"
                  "\"sig_position\":null",f);
        }
        fputc('}',f);
    }
    fputs("]},",f);
    fputs("\"established_path\":\"project_interface(61d9160) -0x98-> project_class(61d8c80/61d9058) "
          "+0xf8 -> tempo_owner(61dcb80/61dd068/61dd170, map 61dd1d0 at +0x1a8) +0x58 -> collection"
          "(61dd658, first-node getter 3168af0)\","
          "\"how_to_read_this\":\"owner_chain_complete:true on a row IS the owner: no other object type on "
          "this image carries those five vtable words at those five offsets in one object. A row with "
          "node_signature:true is a possible tempo NODE (its +0x48 float reads as seconds-per-beat and its "
          "+0x58 as a finite position); node_signature is a signature, not an identification, and no "
          "offset is decoded from it unless the owner chain verified first.\","
          "\"why_no_calls\":\"not calling a slot on an unproven candidate is the whole safety property of "
          "this diagnostic. The only virtual calls it makes are the two inside currentProjectOwned(), which "
          "the deployed inspect_project_history has always made.\","
          "\"unknown_is_not_negative\":\"an empty census is a statement about THESE THREE BASES, not about "
          "the project. bases_used says how many were usable at all.\"}",f);
}

// ── THE OWNER, FOUND BY A POINTER PATH FROM THE PROJECT OBJECT -- NOT BY SEARCHING THE EVENT TREE. ──
//
// WHAT WAS WRONG, STATED AS A MEASUREMENT. The tree walk this replaced (project -> query(genericEventID)
// -> children -> recurse, testing 0x61dd068 at [event+0x00] and 0x61dcb80 at [event-0x20]) ran LIVE on
// 2026-10-23: 169 objects walked, 0 matches, NOT truncated. A completed walk with zero matches is a
// statement about the project, not about the search -- the owner is not a child node of that tree.
//
// THE PATH IS READ OFF THE CONSTRUCTOR at RVA 0x31bec00 (a 0x1c0-byte object, one function, `rdi` held):
//     [rdi+0x00] = 0x61d8c80            class primary vtable
//     [rdi+0x20] = 0x61d9058            class generic-event interface
//     [rdi+0x98] = 0x61d9160            the PROJECT INTERFACE, EMBEDDED at +0x98
//     new(0x1a0); ...; [rdi+0x178] member; [member+0x110] = new(0x1a0)
//     new(0x1c0); call 0x31dc200; [rdi+0xf8] = rax     <-- the TEMPO OWNER, built by its own ctor
//     new(0x1b8); call 0x31cf5d0; [rdi+0x100] = rax     <-- its companion, then [owner_vt+0x1f8](owner,rdi)
// and the owner ctor at 0x31dc200 stores the identity words this file checks:
//     [rbx+0x00]=61dcb80 [rbx+0x20]=61dd068 [rbx+0x40]=61dd170 [rbx+0x1a8]=61dd1d0 [rbx+0x1b0]=61dd230
//     [rbx+0x1b8]=0x42f00000 (120.0f fast-path BPM), [rbx+0x1bc]=0 (fast-path mode)
//     and it inserts the FIRST node with `call 0x31db940(node, xmm1=0.0, xmm2=<bpm>, r9d=0)`, i.e. the
//     first tempo node sits at POSITION 0.0 -- the precondition native-time-roundtrip-candidate.hpp:24
//     already asserts on live.
//
// `currentProjectOwned()` returns the EMBEDDED interface: LIVE on 2026-10-23 the project object was
// 0x90c68f60 and the object this bridge calls the project root was 0x90c68ff8 == object + 0x98, with
// [root] == 0x61d9160 verified by the deployed `inspect_native_project_activation`
// (project-activation-readonly.hpp:32 derives root = object+0x98 and refuses on a vtable mismatch).
// So project_class = project - 0x98 and THE FIRST PLACE TO LOOK for the owner is project_class + 0xf8,
// which is PROJECT + 0x60.
//
// TWO ROUTES, AND BOTH END IN A REFUSAL RATHER THAN A GUESS:
//   derived_slot  project_class+0xf8, accepted only when the FULL owner chain verifies.
//   census        if that slot does not verify, an 0x400-byte window of project_class (and of the
//                 project-data member when [class+0xe0] is the project-data object) is scanned for
//                 objects whose full owner chain verifies. EXACTLY ONE may be taken; zero or many is a
//                 refusal that names the count. This is the same unique-or-refuse rule the tree walk
//                 had, applied to a set of addresses the bridge can actually reach.
// No slot is called anywhere in this finder: every step is a guarded memory read.
struct TempoOwnerStep {
    const char* name;const char* offset;uintptr_t target;
    size_t expectedRva,observedRva;bool readable,matched;
};
#define TEMPO_OWNER_PATH_MAX_STEPS 12
struct TempoMapOwnerFind {
    bool ok;
    uintptr_t project,projectClass,projectData,owner,generic,collection,map;
    size_t projectVtableRva;
    const char* route;
    size_t routeOffset;uintptr_t routeBase;int routeCandidates;
    int steps;
    TempoOwnerStep path[TEMPO_OWNER_PATH_MAX_STEPS];
    const char* error;
};
static void tempoOwnerStep(TempoMapOwnerFind& r,const char* name,const char* offset,uintptr_t target,
                           size_t expectedRva,size_t observedRva,bool matched){
    if(r.steps>=TEMPO_OWNER_PATH_MAX_STEPS)return;
    TempoOwnerStep& s=r.path[r.steps++];
    s.name=name;s.offset=offset;s.target=target;
    s.expectedRva=expectedRva;s.observedRva=observedRva;s.matched=matched;
    s.readable=observedRva!=0||!expectedRva||matched;
}
static void emitTempoOwnerStep(FILE* f,const TempoOwnerStep& s){
    fprintf(f,"{\"name\":\"%s\",\"offset\":\"%s\",\"target\":\"%llx\",\"expected_vtable_rva\":",
            s.name,s.offset,(unsigned long long)s.target);
    if(s.expectedRva)fprintf(f,"\"%zx\"",s.expectedRva);else fputs("null",f);
    fputs(",\"observed_vtable_rva\":",f);
    if(s.observedRva)fprintf(f,"\"%zx\"",s.observedRva);else fputs("null",f);
    fprintf(f,",\"matched\":%s}",s.matched?"true":"false");
}
// The path, on the success path AND on every refusal, so a reader never has to guess how far it got.
static void emitTempoOwnerPath(FILE* f,const TempoMapOwnerFind& r){
    fprintf(f,"{\"method\":\"direct pointer path from the project object this bridge already holds. The "
              "project interface is EMBEDDED at class+0x98 (ctor RVA 0x31bec00, and the deployed "
              "project-activation reader derives root=object+0x98 the same way), the class stores the tempo "
              "owner at class+0xf8, so the FIRST place looked is project+0x60. If that slot does not verify, "
              "a bounded window of the class object is scanned for a UNIQUE full owner chain. Every hop is "
              "checked by its own vtable before a byte is decoded; the failing hop is named. No slot is "
              "called.\",\"ok\":%s,\"failed_step\":",r.ok?"true":"false");
    if(!r.ok&&r.steps>0)jsonString(f,r.path[r.steps-1].name);else fputs("null",f);
    fputs(",\"route\":",f);
    if(r.route)jsonString(f,r.route);else fputs("null",f);
    fprintf(f,",\"route_base\":\"%llx\",\"route_offset\":\"%zx\",\"route_candidates\":%d,"
              "\"steps_evaluated\":%d,\"steps\":[",
            (unsigned long long)r.routeBase,r.routeOffset,r.routeCandidates,r.steps);
    for(int i=0;i<r.steps;++i){
        if(i)fputc(',',f);
        emitTempoOwnerStep(f,r.path[i]);
    }
    fprintf(f,"],\"owner\":\"%llx\",\"owner_generic\":\"%llx\",\"owner_map\":\"%llx\","
              "\"owner_collection\":\"%llx\",\"path_notation\":\"project_interface(61d9160) -0x98-> "
              "project_class(61d8c80, +0x20=61d9058) +0xf8 -> tempo_owner(61dcb80, +0x20=61dd068, "
              "+0x40=61dd170, +0x1a8=61dd1d0) +0x58 -> collection(61dd658, slot 0xe0=3168af0)\"}",
            (unsigned long long)r.owner,(unsigned long long)r.generic,(unsigned long long)r.map,
            (unsigned long long)r.collection);
}
static void releaseTempoMapOwnerFind(TempoMapOwnerFind& r){
    if(!r.project)return;
    reinterpret_cast<BridgeUnknown*>(r.project)->release();
    r.project=0;
}
// The vtable word at `object+offset` as an RVA, or 0 when unreadable. RVA 0 is not a vtable on any image
// this bridge runs against, so 0 is the honest "nothing there".
static size_t tempoVtableRvaAt(const unsigned char* h,uintptr_t object,size_t offset){
    void* vt=nullptr;
    if(!nativePointerAt((void*)object,offset,&vt)||!vt)return 0;
    const size_t rva=(size_t)(reinterpret_cast<const unsigned char*>(vt)-h);
    return rva<0x8000000?rva:0;
}
// The five words that make an object the tempo owner, in the order they are checked. The collection's
// own first-node getter is the sixth: a 0x61dd658 vtable whose slot 0xe0 is not the pinned getter is a
// different class that happens to share a vtable address in a different image.
static bool tempoOwnerChainOk(const unsigned char* h,uintptr_t owner,uintptr_t* collectionOut,int* failedOut){
    if(failedOut)*failedOut=0;
    if(collectionOut)*collectionOut=0;
    if(!owner)return false;
    if(tempoVtableRvaAt(h,owner,0x00)!=tempoMapOwnerVtableRva){if(failedOut)*failedOut=1;return false;}
    if(tempoVtableRvaAt(h,owner,tempoOwnerGenericOffset)!=tempoMapOwnerGenericVtableRva){if(failedOut)*failedOut=2;return false;}
    if(tempoVtableRvaAt(h,owner,0x40)!=tempoOwnerThirdVtableRva){if(failedOut)*failedOut=3;return false;}
    if(tempoVtableRvaAt(h,owner,tempoOwnerMapOffset)!=tempoOwnerMapVtableRva){if(failedOut)*failedOut=4;return false;}
    void* raw=nullptr;
    if(!nativePointerAt((void*)owner,tempoOwnerCollectionOffset,&raw)||!raw){if(failedOut)*failedOut=5;return false;}
    const uintptr_t collection=(uintptr_t)raw;
    if(tempoVtableRvaAt(h,collection,0x00)!=tempoMapCollectionVtableRva){if(failedOut)*failedOut=5;return false;}
    if(tempoVtableRvaAt(h,(uintptr_t)(h+tempoMapCollectionVtableRva),0xe0)!=tempoCollectionFirstNodeGetterRva){
        if(failedOut)*failedOut=6;
        return false;
    }
    if(collectionOut)*collectionOut=collection;
    return true;
}
// Record the six checks of one candidate as path steps, so a refusal shows WHICH word was wrong.
static bool tempoOwnerRecordChain(TempoMapOwnerFind& r,const unsigned char* h,uintptr_t owner,
                                 uintptr_t* collectionOut){
    static const char* names[6]={"owner_primary_vtable","owner_generic_vtable","owner_third_vtable",
                                 "owner_map_vtable","owner_collection_vtable",
                                 "collection_first_node_getter"};
    static const char* fields[6]={"owner+0x00","owner+0x20","owner+0x40","owner+0x1a8","owner+0x58",
                                  "collection_vtable+0xe0"};
    const size_t offsets[4]={0x00,tempoOwnerGenericOffset,0x40,tempoOwnerMapOffset};
    const size_t expected[4]={tempoMapOwnerVtableRva,tempoMapOwnerGenericVtableRva,
                              tempoOwnerThirdVtableRva,tempoOwnerMapVtableRva};
    for(int i=0;i<4;++i){
        const size_t vt=tempoVtableRvaAt(h,owner,offsets[i]);
        tempoOwnerStep(r,names[i],fields[i],owner,expected[i],vt,vt==expected[i]);
        if(vt!=expected[i])return false;
    }
    void* raw=nullptr;
    const bool slotOk=nativePointerAt((void*)owner,tempoOwnerCollectionOffset,&raw)&&raw;
    const uintptr_t collection=slotOk?(uintptr_t)raw:0;
    const size_t collectionVt=slotOk?tempoVtableRvaAt(h,collection,0x00):0;
    tempoOwnerStep(r,names[4],fields[4],collection,tempoMapCollectionVtableRva,collectionVt,
                   slotOk&&collectionVt==tempoMapCollectionVtableRva);
    if(!slotOk||collectionVt!=tempoMapCollectionVtableRva)return false;
    const size_t firstFn=tempoVtableRvaAt(h,(uintptr_t)(h+tempoMapCollectionVtableRva),0xe0);
    tempoOwnerStep(r,names[5],fields[5],(uintptr_t)(h+tempoMapCollectionVtableRva),
                   tempoCollectionFirstNodeGetterRva,firstFn,firstFn==tempoCollectionFirstNodeGetterRva);
    if(firstFn!=tempoCollectionFirstNodeGetterRva)return false;
    if(collectionOut)*collectionOut=collection;
    return true;
}
static TempoMapOwnerFind tempoMapFindOwner(const unsigned char* h){
    TempoMapOwnerFind r{};
    r.error="no_current_project";
    BridgeUnknown* project=currentProjectOwned();
    if(!project)return r;
    r.project=(uintptr_t)project;
    // 1. the object the bridge holds must be THIS class's project interface.
    size_t vt=tempoVtableRvaAt(h,r.project,0x00);
    r.projectVtableRva=vt;
    tempoOwnerStep(r,"project_interface_vtable","project+0x00",r.project,
                   tempoProjectInterfaceVtableRva,vt,vt==tempoProjectInterfaceVtableRva);
    if(vt!=tempoProjectInterfaceVtableRva){r.error="project_interface_vtable_mismatch";return r;}
    // 2. the interface is EMBEDDED, so the class object is this pointer minus 0x98; two independent
    //    vtable words of that object are checked before any slot of it is followed.
    if(r.project<=tempoProjectInterfaceOffset){r.error="project_pointer_underflow";return r;}
    r.projectClass=r.project-tempoProjectInterfaceOffset;
    vt=tempoVtableRvaAt(h,r.projectClass,0x00);
    tempoOwnerStep(r,"project_class_primary_vtable","project-0x98",r.projectClass,
                   tempoProjectClassVtableRva,vt,vt==tempoProjectClassVtableRva);
    if(vt!=tempoProjectClassVtableRva){r.error="project_class_vtable_mismatch";return r;}
    vt=tempoVtableRvaAt(h,r.projectClass,0x20);
    tempoOwnerStep(r,"project_class_generic_vtable","project-0x98+0x20",r.projectClass,
                   tempoProjectClassGenericVtableRva,vt,vt==tempoProjectClassGenericVtableRva);
    if(vt!=tempoProjectClassGenericVtableRva){r.error="project_class_generic_vtable_mismatch";return r;}
    // 3. THE DERIVED SLOT.
    {
        void* raw=nullptr;
        const bool slotOk=nativePointerAt((void*)r.projectClass,tempoProjectTempoOwnerOffset,&raw)&&raw;
        const uintptr_t owner=slotOk?(uintptr_t)raw:0;
        tempoOwnerStep(r,"tempo_owner_pointer","project-0x98+0xf8",owner,0,0,slotOk);
        if(slotOk&&tempoOwnerRecordChain(r,h,owner,&r.collection)){
            r.owner=owner;r.route="derived_slot_project_class_plus_0xf8";
            r.routeBase=r.projectClass;r.routeOffset=tempoProjectTempoOwnerOffset;r.routeCandidates=1;
            r.map=r.owner+tempoOwnerMapOffset;r.generic=r.owner+tempoOwnerGenericOffset;
            r.ok=true;r.error=nullptr;
            return r;
        }
    }
    // 4. THE CENSUS FALLBACK: the derived slot did not hold the owner on THIS host. The class object is
    //    still verified, so its own 0x400-byte window (and the project-data member's, when that member is
    //    recognisable) is scanned for a UNIQUE full chain. This runs instead of a guess, and it refuses
    //    on zero or on more than one.
    {
        int candidates=0;uintptr_t found=0,foundBase=0,foundCollection=0;size_t foundOffset=0;
        const char* foundBaseName=nullptr;
        {
            void* raw=nullptr;
            if(nativePointerAt((void*)r.projectClass,tempoProjectDataOffset,&raw)&&raw){
                const uintptr_t data=(uintptr_t)raw;
                if(tempoVtableRvaAt(h,data,0x00)==tempoProjectDataVtableRva)r.projectData=data;
            }
        }
        const uintptr_t bases[2]={r.projectClass,r.projectData};
        const char* baseNames[2]={"project_class","project_data"};
        const char* routeNames[2]={"census_unique_match_project_class","census_unique_match_project_data"};
        int foundBaseIndex=-1;
        for(int b=0;b<2;++b){
            if(!bases[b])continue;
            for(size_t offset=0;offset<TEMPO_OWNER_SCAN_BYTES;offset+=sizeof(void*)){
                void* raw=nullptr;
                if(!nativePointerAt((void*)bases[b],offset,&raw)||!raw)continue;
                const uintptr_t candidate=(uintptr_t)raw;
                uintptr_t collection=0;int failed=0;
                if(!tempoOwnerChainOk(h,candidate,&collection,&failed))continue;
                ++candidates;found=candidate;foundBase=bases[b];foundBaseName=baseNames[b];
                foundBaseIndex=b;foundOffset=offset;foundCollection=collection;
            }
        }
        r.routeCandidates=candidates;
        if(candidates==1&&foundBaseIndex>=0){
            r.owner=found;r.collection=foundCollection;
            r.route=routeNames[foundBaseIndex];
            r.routeBase=foundBase;r.routeOffset=foundOffset;
            tempoOwnerStep(r,"census_unique_match",foundBaseName,found,tempoMapOwnerVtableRva,
                           tempoVtableRvaAt(h,found,0x00),true);
            r.map=r.owner+tempoOwnerMapOffset;r.generic=r.owner+tempoOwnerGenericOffset;
            r.ok=true;r.error=nullptr;
            return r;
        }
        tempoOwnerStep(r,"census_unique_match","project_class/project_data",0,0,0,false);
        r.error=candidates==0?"tempo_owner_not_found_in_project_class_or_project_data"
                             :"tempo_owner_ambiguous_more_than_one_match";
        return r;
    }
}
// ── TEMPO AT A MUSICAL POSITION, AND THE GRID -> SECONDS MAPPING. Both are DERIVATIONS and both say so.
//
// WHY BOTH CANDIDATES ARE REPORTED AND NEITHER IS CHOSEN BY DEFAULT. The int32 at node+0x60 is the host's
// curve/interp enum, and its VALUE->MEANING mapping is NOT established anywhere in this tree. A reader that
// picked one would be a guess wearing a number, and on a track that visibly ramps 110-120 -> ~60 BPM the
// difference between the two candidates is tens of BPM. So `interp=host|constant|ramp` is REQUIRED to select,
// `interp=host` is the only "no assumption" mode, and even that one reports what it consulted.
struct TempoAtPosition {bool ok;const char* error;int index;double ppq;float spb;double bpm;
                        int curveRaw;double bpmConstant;double bpmRamp;
                        double secondsConstant;double secondsRamp;double secondsHost;
                        bool haveNext;double nextPpq;double nextBpm;};
static bool tempoMapResolveAt(const TempoNativeFrame& frame,double quarters,const char* interp,
                              TempoAtPosition* out){
    memset(bridgeTrivialBytes(out),0,sizeof(*out));
    out->error="tempo_position_outside_the_map";
    if(!frame.complete||frame.count<=0){out->error="tempo_map_incomplete_cannot_resolve_a_position";return false;}
    if(!std::isfinite(quarters)||quarters<0){out->error="invalid_tempo_position";return false;}
    int index=-1;
    for(int i=0;i<frame.count&&i<TEMPO_MAP_NODE_CAP;++i){
        if(!frame.nodes[i].validPayload)continue;
        if(frame.nodes[i].positionNative<=quarters)index=i;else break;
    }
    if(index<0){out->error="tempo_position_before_the_first_node";return false;}
    const TempoNativeNode& node=frame.nodes[index];
    out->index=index;out->ppq=node.positionNative;out->spb=node.spbRaw;
    out->bpm=60.0/(double)node.spbRaw;
    out->curveRaw=node.curveType;
    out->haveNext=(index+1)<frame.count&&frame.nodes[index+1].validPayload;
    // Candidate 1: the segment holds this node's BPM to the next node (CONSTANT).
    out->bpmConstant=out->bpm;
    // Candidate 2: BPM moves LINEARLY in PPQ from this node to the next (RAMP). Linear in BPM per BEAT is
    // the model the brief names; linear in SPB per beat is a different curve and is NOT produced here.
    out->bpmRamp=out->bpm;
    if(out->haveNext){
        const TempoNativeNode& next=frame.nodes[index+1];
        out->nextPpq=next.positionNative;out->nextBpm=60.0/(double)next.spbRaw;
        const double span=next.positionNative-node.positionNative;
        if(span>0&&std::isfinite(out->nextBpm)){
            const double t=(quarters-node.positionNative)/span;
            out->bpmRamp=out->bpm+(out->nextBpm-out->bpm)*t;
        }
    }
    // Candidate seconds, integrated from PPQ 0 to `quarters` over the whole map.
    double secondsConstant=0,secondsRamp=0;
    for(int i=0;i<frame.count&&i<TEMPO_MAP_NODE_CAP;++i){
        if(!frame.nodes[i].validPayload)continue;
        const double a=frame.nodes[i].positionNative;
        if(a>=quarters)break;
        const double b=(i+1)<frame.count&&frame.nodes[i+1].validPayload?frame.nodes[i+1].positionNative:quarters;
        const double hi=b<quarters?b:quarters;
        if(hi<=a)continue;
        const double spbA=(double)frame.nodes[i].spbRaw;
        secondsConstant+=spbA*(hi-a);
        double spbB=spbA;
        if((i+1)<frame.count&&frame.nodes[i+1].validPayload)spbB=(double)frame.nodes[i+1].spbRaw;
        // RAMP in BPM == linear interpolation between spbA and spbB in 1/SPB; integrate 60/BPM over PPQ.
        if(hi>a){
            const double span=(b>a)?(b-a):1.0;
            for(int k=0;k<16;++k){
                const double q0=a+(hi-a)*(double)k/16.0,q1=a+(hi-a)*(double)(k+1)/16.0;
                const double t0=(q0-a)/span,t1=(q1-a)/span;
                const double bpm0=60.0/(spbA+(spbB-spbA)*t0),bpm1=60.0/(spbA+(spbB-spbA)*t1);
                secondsRamp+=0.5*(60.0/bpm0+60.0/bpm1)*(q1-q0);
            }
        }
    }
    out->secondsConstant=secondsConstant;out->secondsRamp=secondsRamp;
    // `interp=host` would consult the host's own scalar mapper here. IT IS DELIBERATELY NOT USED, because
    // `fromScalar`/`toScalar` are PER-CONTEXT (`native-time-roundtrip-candidate.hpp:16-19`) and nothing in
    // this tree proves their domain for a TEMPO NODE's PPQ. Mixing the two would produce a plausible wrong
    // number in the one unit every write tool already uses. Report it as unassessed instead.
    out->secondsHost=NAN;
    out->ok=true;out->error=nullptr;
    (void)interp;
    return true;
}

// ── THE MAP. Uses `captureTempoNativeFrame`, which verifies EVERY node's three vtables and one getter
// pointer before decoding, so a wrong graph yields `complete:false` rather than fabricated numbers.
static void inspectTempoMap(FILE* f,const char* argument){
    double atQuarters=0;bool wantAt=false,wantSeconds=false;const char* interp="unresolved";
    char sections[128]={0};
    if(argument&&*argument){
        if(strlen(argument)>=sizeof(sections)){controlError(f,"tempo_map_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
        strncpy_s(sections,sizeof(sections),argument,sizeof(sections)-1);
        char* cursor=sections;
        while(*cursor){
            char* end=cursor;while(*end&&*end!=',')++end;
            const bool last=(*end==0);*end=0;
            if(!_strnicmp(cursor,"at=",3)){
                char* tail=nullptr;const double v=strtod(cursor+3,&tail);
                if(tail==cursor+3||!std::isfinite(v)){controlError(f,"invalid_tempo_position");return;}
                atQuarters=v;wantAt=true;
            }else if(!_strnicmp(cursor,"to_seconds=",11)){
                char* tail=nullptr;const double v=strtod(cursor+11,&tail);
                if(tail==cursor+11||!std::isfinite(v)||v<0){controlError(f,"invalid_tempo_position");return;}
                atQuarters=v;wantSeconds=true;
            }else if(!_strnicmp(cursor,"interp=",7)){
                if(!_stricmp(cursor+7,"host"))interp="host";
                else if(!_stricmp(cursor+7,"constant"))interp="constant";
                else if(!_stricmp(cursor+7,"ramp"))interp="ramp";
                else {controlError(f,"unknown_tempo_interpolation");return;}
            }else{controlError(f,"unknown_tempo_map_section");return;}
            if(last)break;cursor=end+1;
        }
    }
    auto h=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    // THE PROFILE GATE. `tempoNodeSnapshotBinary` compares the node constructor, copy constructor, BPM getter
    // and the two field-access sites byte for byte against THIS image. If it fails, the offsets below belong
    // to another build and the only correct answer is a refusal.
    const bool profile=tempoNodeSnapshotBinary(h);
    if(!profile){
        // NAME THE SITE. The old refusal said the node LAYOUT did not match this image, which on
        // 2026-10-23 was false: five sites matched and one mis-addressed DATA pin failed. A refusal is a
        // fact about one comparison, so it reports that comparison and nothing wider.
        const char* failed=tempoNodeSnapshotWhichPin(h);
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"error\":"
              "\"tempo_node_profile_unassessed\",\"profile_gate\":\"tempoNodeSnapshotBinary\","
              "\"failed_pin\":",f);
        if(failed)jsonString(f,failed);else fputs("null",f);
        fputs(",\"failed_pin_site\":",f);
        emitTempoFailedPin(f,h,failed);
        fputs(",\"profile_gate_pins\":",f);
        emitTempoPinTable(f,h);
        fputs(",\"why\":\"at least one site in tempoNodeSnapshotBinary does not hold on THIS image, so no "
              "offset of any live object was read. The refusal is about the SITE NAMED IN failed_pin and "
              "about nothing wider: the four LAYOUT offsets (+0x48 float SPB, +0x50 double, +0x58 double "
              "PPQ, +0x60 int32 curve enum) are established by p0, p1, p3 and p4, and if the failed site "
              "is p5 those four are intact. Reading any offset anyway would be a guess about a layout, and "
              "a guess about a layout on a live host is a crash rather than a wrong number.\","
              "\"next\":\"compare failed_pin_site.observed_hex against expected_hex. If ONLY "
              "p5_bpm_constant_60_double differs the layout is intact and the 60.0 constant moved: "
              "re-derive its RVA from p2's own disp32 (next-instruction address of the movsd at 0x31e3d00 "
              "plus the disp32) instead of copying an RVA from a listing. If any p0/p1/p3/p4 site differs, "
              "the layout is NOT this image's and nothing below may be read. DO NOT pin a class from "
              "inspect_tempo_walk's vtable_distribution: measured 2026-10-23, the constructor at 0x31db940 "
              "stores exactly 0x61dc6a0 at node+0x00, 0x61dca40 at node+0x20 and 0x61dcb48 at node+0x40, "
              "and the walk saw none of them among its five element classes -- so vtable 0x5f96c88 is not "
              "the tempo-node class.\"}",f);
        return;
    }
    TempoMapOwnerFind found=tempoMapFindOwner(h);
    if(found.error){
        // The retained project reference is released on this path too: a refusal that leaks a host
        // reference is still a defect. The PATH is emitted before the release, because it is the whole
        // evidence for why the refusal happened and which hop failed.
        fputs("\"ok\":false,\"read_only\":true,\"playhead_moved\":false,\"error\":",f);
        jsonString(f,found.error);
        fputs(",\"owner_path\":",f);
        emitTempoOwnerPath(f,found);
        fputs(",\"why\":\"the owner is reached by a fixed pointer path from the project object this bridge "
              "already holds -- interface at class+0x98, owner at class+0xf8 -- and each hop must show its "
              "pinned vtable before the next is read. owner_path.failed_step names the hop that did not "
              "hold. Nothing was decoded: a wrong graph on a live host is a crash, not a wrong number.\","
              "\"next\":\"run inspect_tempo_owner_walk. It censuses every slot of the project object, of the "
              "class it is embedded in and of the project-data member without calling anything, and reports "
              "which slots land on a tempo-family vtable or on a node-shaped payload. If the derived slot "
              "(project+0x60) is not the owner on this host, its rows say where the owner actually is and "
              "which of the eleven hops differ.\"}",f);
        releaseTempoMapOwnerFind(found);
        return;
    }
    // The map object and the two fields the host itself uses for its scalar path. `found.map` is
    // owner+0x1a8, the interface whose own adjustor thunk is `sub rcx,0x1a8` (identity_slots).
    float fastBpm=0;unsigned char fastMode=0;bool mapReadable=false;
    const uintptr_t map=found.map;
    if(readableNative(reinterpret_cast<void*>(map),tempoMapFastModeOffset+1)){
        memcpy(&fastBpm,reinterpret_cast<void*>(map+tempoMapFastBpmOffset),sizeof(fastBpm));
        memcpy(&fastMode,reinterpret_cast<void*>(map+tempoMapFastModeOffset),sizeof(fastMode));
        mapReadable=true;
    }
    static TempoNativeFrame frame;
    BridgeUnknown* generic=reinterpret_cast<BridgeUnknown*>(found.generic);
    const bool complete=captureTempoNativeFrame(generic,h,frame);
    releaseTempoMapOwnerFind(found);
    fputs("\"ok\":true,\"read_only\":true,\"playhead_moved\":false,\"history_command_submitted\":false,"
          "\"profile_gate\":\"tempoNodeSnapshotBinary:passed\",\"profile_gate_pins\":",f);
    emitTempoPinTable(f,h);
    // Emitted on the SUCCESS path too, and that is the point: `profile_gate_pins.all_matched:true` plus
    // `identity_slots.all_matched:true` is evidence about WHICH image answered. Without them a successful
    // reply proves only that no check fired.
    fputs(",\"identity_slots\":",f);
    emitTempoIdentitySlots(f,h);
    // The pointer path is emitted on the SUCCESS path as well, for the same reason: an ok:true reply has
    // to show WHICH object it read the nodes from, which hop each address came from, and that every hop's
    // vtable matched. A success without that is indistinguishable from a success on a different graph.
    fputs(",\"owner_path\":",f);
    emitTempoOwnerPath(f,found);
    fputs(",\"value_source\":\"tempo_track_nodes\","
          "\"position_basis\":\"musical_ppq\",\"beats_per_bar\":\"unassessed\","
          "\"time_signature\":\"not_read_by_this_bridge (tempo_native.inc:666-669)\","
          "\"bar_beat_positions\":\"unassessed: PPQ->bar:beat needs the time signature\","
          "\"tempo_track_active\":\"unassessed: no proven read; tempoTrackActive is a registered parameter "
          "(id 100) and this bridge has no parameter-by-id resolver (tempo_param_sweep.inc:1-2)\",",f);
    fputs("\"fast_path_bpm\":",f);
    if(mapReadable&&std::isfinite(fastBpm))fprintf(f,"%.9g",(double)fastBpm);else fputs("null",f);
    fprintf(f,",\"fast_path_mode\":%s,",mapReadable?(fastMode?"true":"false"):"null");
    fputs("\"fast_path_note\":\"map+0x10 float and map+0x14 byte, the values native-time-roundtrip-"
          "candidate.hpp:20 reads. This is the scalar the host shows when it does NOT sample the map -- "
          "it is what renders 120.000 on a ramping track, so it is NOT the tempo at a position.\",",f);
    fprintf(f, "\"node_count\":%d,\"complete\":%s,\"curve_enum_semantics\":"
               "\"unassessed: the int32 at node+0x60 is echoed raw because no disassembly in this tree maps "
               "its values to CONSTANT/RAMP\",\"segment_kind\":\"see per-node curve_type_raw\",",frame.count,
            complete?"true":"false");
    fputs("\"nodes\":",f);
    emitTempoNativeFrame(f,frame);
    // The positional answers are DERIVATIONS and are emitted inside the SAME object, so a caller can see the
    // map and the resolved point side by side and can re-derive both.
    if(wantAt||wantSeconds){
        TempoAtPosition at{};
        const bool resolved=tempoMapResolveAt(frame,atQuarters,interp,&at);
        if(wantAt){
            if(!resolved){
                fputs(",\"at\":{\"ok\":false,\"error\":",f);
                jsonString(f,at.error?at.error:"tempo_position_unresolved");
                fprintf(f,",\"interp_requested\":\"%s\"}",interp);
            }else{
                fprintf(f,",\"at\":{\"ok\":true,\"requested_quarters\":%.17g,\"node_index\":%d,"
                           "\"node_ppq\":%.17g,\"node_curve_type_raw\":%d,"
                           "\"bpm_constant_candidate\":%.9g,\"bpm_ramp_candidate\":%.9g,"
                           "\"selected\":null,\"selection_blocked_by\":\"curve_enum_semantics_unassessed\","
                           "\"interp_requested\":\"%s\","
                           "\"interpolation_policy\":\"linear_in_bpm_per_quarter_note (assumption, named)\","
                           "\"next_node_ppq\":",
                        atQuarters,at.index,at.ppq,at.curveRaw,at.bpmConstant,at.bpmRamp,interp);
                if(at.haveNext)fprintf(f,"%.17g",at.nextPpq);else fputs("null",f);
                fputs(",\"next_node_bpm\":",f);
                if(at.haveNext)fprintf(f,"%.9g",at.nextBpm);else fputs("null",f);
                fputc('}',f);
            }
        }
        // `to_seconds=<quarters>` IS A WIRE FORM OF ITS OWN, so it is emitted whenever it was ASKED FOR. The
        // sketch emitted it only inside `wantSeconds&&wantAt`, which made the advertised `to_seconds=` form
        // answer an `at` object and no `to_seconds` at all -- an accepted payload that is silently ignored,
        // the defect this repository names in `prepare_multi_bridge.py:1765`.
        if(wantSeconds){
            fputs(",\"to_seconds\":{\"quarters\":",f);
            fprintf(f,"%.17g",atQuarters);
            fputs(",\"seconds_if_constant_segments\":",f);
            if(resolved)fprintf(f,"%.17g",at.secondsConstant);else fputs("null",f);
            fputs(",\"seconds_if_ramps\":",f);
            if(resolved)fprintf(f,"%.17g",at.secondsRamp);else fputs("null",f);
            fputs(",\"interp_requested\":\"",f);
            fputs(interp,f);
            fputs("\",\"seconds_host_mapper\":\"unassessed\","
                  "\"why_not_the_host_mapper\":\"fromScalar/toScalar are PER-CONTEXT "
                  "(native-time-roundtrip-candidate.hpp:16-19) and no artifact in this tree proves their "
                  "domain for a TEMPO NODE's PPQ; mixing the two would yield a plausible wrong number in "
                  "the one unit every write tool already uses\","
                  "\"how_to_settle_it\":\"measure one bar span with cubase_measure_tempo_behaviour on a "
                  "copy, and see which candidate it matches -- that comparison is what pins the curve "
                  "enum\"}",f);
        }
    }
    fputc('}',f);
}
