#pragma once
// THE TEMPO-NODE PROFILE GATE. Six byte-for-byte pin sites decide whether the node layout
// (+0x48 float seconds-per-beat, +0x50 double, +0x58 double PPQ, +0x60 int32 curve enum) belongs to the
// image that is actually loaded. If any site fails, the caller REFUSES and reads nothing.
//
// WHY THIS FILE NOW RECORDS A TABLE INSTEAD OF SIX IF-STATEMENTS. Two measured defects made the old shape
// unaffordable:
//   1. `tempoNodeSnapshotBinary` returned a bare bool, so the refusal could only say "the profile does not
//      match this image". On 2026-10-23 that sentence was WRONG: five of the six pins matched perfectly and
//      the node layout was fine; exactly one DATA pin was mis-addressed. The refusal sent the next lane
//      looking for a different class instead of at the one wrong address. A guard that reports its own
//      verdict as a fact about the image costs exactly the search it was written to prevent.
//   2. The pins were write-only: a reply could not show which bytes were tested, so "passed" and "not
//      looked at" were indistinguishable from outside.
// So every site is now a row in `tempoNodePinSites` carrying its name, its RVA, its length, its expected
// bytes, and the BASIS of the address ('pinned_code', 'pinned_data' or 'derived' + a derivation string).
// `tempoNodeSnapshotWhichPin` returns the NAME of the first failing site, and the reply can print the whole
// table, including the bytes the loaded image actually has at each RVA.
//
// THE ONE RE-PIN, AND WHY IT IS NOT A GUESS (2026-10-23, Cubase 15.0.30.287, Cubase15.exe).
// p5 asserted a 60.0 double at 0x6000318. On this image 0x6000318 holds 0x1439C1A10 -- a pointer into a
// vtable at RVA 0x39C1A10 -- so the gate refused every map read. The 60.0 constant the BPM getter actually
// divides by is at 0x5f238b8, and that address is NOT a new guess: it is computed from bytes that p2 already
// verifies. p2 begins `[instruction signature]` = `movsd xmm1,[rip+0x2d3fbb0]` at RVA 0x31e3d00; the next
// instruction is at 0x31e3d08, so the operand is 0x31e3d08 + 0x2d3fbb0 = 0x5f238b8, and the double stored
// there is 0x404E000000000000 = 60.0. A displacement that lives INSIDE a byte-pinned instruction cannot drift
// from the instruction that is verified; a hard-coded RVA can, and did. The site is labelled `derived` in the
// table so no reply can report it as pinned.
//
// WHAT IS STILL REFUSED. Nothing here is loosened. The four LAYOUT offsets are established by p0 (constructor),
// p1 (copy constructor), p3 and p4 (both field-access sites), all byte-exact; the BPM semantics by p2; the
// constant by p5. A mismatch anywhere still returns false and the caller still reports
// `tempo_node_profile_unassessed` and reads no offset of any live object.

// A pin site: WHERE it is checked, WHAT is expected, and HOW the address was obtained.
struct TempoNodePinSite {
    const char* name;
    size_t rva;
    const unsigned char* bytes;
    size_t size;
    const char* basis;
    const char* derivation;
};

static constexpr const auto& tempoNodePinBytesP0 = ::compat_pins::tokens.k1269;
static constexpr const auto& tempoNodePinBytesP1 = ::compat_pins::tokens.k1270;
static constexpr const auto& tempoNodePinBytesP2 = ::compat_pins::tokens.k1271;
static constexpr const auto& tempoNodePinBytesP3 = ::compat_pins::tokens.k1272;
static constexpr const auto& tempoNodePinBytesP4 = ::compat_pins::tokens.k1273;
static constexpr const auto& tempoNodePinBytesP5 = ::compat_pins::tokens.k1274;

static const TempoNodePinSite tempoNodePinSites[]={
    {"p0_node_constructor",0x31db940,tempoNodePinBytesP0,sizeof(tempoNodePinBytesP0),"pinned_code",
     "node constructor. Its own lea/mov immediates store vtables at node+0x00 (0x61dc6a0), node+0x20 (0x61dca40) and node+0x40 (0x61dcb48), then movss [rbx+0x48] / mov qword [rbx+0x50],0 / movsd [rbx+0x58] / mov [rbx+0x60] -- this is what establishes the four offsets."},
    {"p1_node_copy_constructor",0x31dba00,tempoNodePinBytesP1,sizeof(tempoNodePinBytesP1),"pinned_code",
     "copy constructor: mov eax,[rbx+0x48]/mov [rdi+0x48], mov rax,[rbx+0x50]/mov [rdi+0x50], mov rax,[rbx+0x58]/mov [rdi+0x58], mov eax,[rbx+0x60]/mov [rdi+0x60] -- the same four fields, at the same offsets, written by independent code."},
    {"p2_node_bpm_getter",0x31e3d00,tempoNodePinBytesP2,sizeof(tempoNodePinBytesP2),"pinned_code",
     "BPM getter: movsd xmm1,[rip+0x2d3fbb0] (=60.0), movss xmm0,[rcx+8], cvtss2sd, divsd xmm1,xmm0. Interface is node+0x40, so rcx+8 is node+0x48: BPM = 60.0 / float at node+0x48, which is the host's own arithmetic."},
    {"p3_node_spb_read_first_site",0x31de557,tempoNodePinBytesP3,sizeof(tempoNodePinBytesP3),"pinned_code",
     "movss xmm1,[rax+0x48]: an independent field-access site for the seconds-per-beat float."},
    {"p4_node_spb_read_second_site",0x31dc52e,tempoNodePinBytesP4,sizeof(tempoNodePinBytesP4),"pinned_code",
     "movss xmm0,[rbx+0x48]; cvtss2sd: a second independent field-access site for the same float."},
    {"p5_bpm_constant_60_double",0x5f238b8,tempoNodePinBytesP5,sizeof(tempoNodePinBytesP5),"derived",
     "RE-PINNED 2026-10-23. The previous RVA 0x6000318 holds a vtable slot pointer on this image (0x1439C1A10 -> RVA 0x39C1A10) and failed every read. This address is computed from the ALREADY-PINNED p2 bytes: movsd xmm1,[rip+0x2d3fbb0] at 0x31e3d00, operand at next-instruction 0x31e3d08, 0x31e3d08+0x2d3fbb0 = 0x5f238b8, where the double is 0x404E000000000000 = 60.0. Derived from a verified instruction, not copied from a listing."},
};
static const int tempoNodePinSiteCount=(int)(sizeof(tempoNodePinSites)/sizeof(tempoNodePinSites[0]));

// The NAME of the first failing site, or null when every site matches. The caller must report this: a
// refusal that cannot name the site it refused on is how five correct pins and one wrong address spent a
// session looking like "the layout is different".
static const char* tempoNodeSnapshotWhichPin(const unsigned char*h){
    for(int index=0;index<tempoNodePinSiteCount;++index){
        const TempoNodePinSite& site=tempoNodePinSites[index];
        if(!readableNative(h+site.rva,site.size))return site.name;
        if( compat_pins::compare(h+site.rva,site.bytes,site.size))return site.name;
    }
    return nullptr;
}
static bool tempoNodeSnapshotBinary(const unsigned char*h){return tempoNodeSnapshotWhichPin(h)==nullptr;}
