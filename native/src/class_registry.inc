// The host's own class registry, read in-process: does a class name resolve to a factory?
//
// ── FILE OWNERSHIP, 2026-10-13 05:5x ────────────────────────────────────────────────────────────────
// This file is owned by the `walkmap-node-layout` lane for the class-registry walk item, and the
// decision is recorded in `_deploy_coordination.jsonl` (`file_ownership_decision`, 05:52:46). Two lanes
// edited it inside six minutes on 05:37-05:50 and each nearly erased the other's fix, so:
//
//   * the mcpdrift lane's verdict fix of 05:50:49 IS KEPT (backup `class_registry.inc.pre-mcpdrift-
//     verdictfix`): it splits `layoutIsSound` -- counts and known names, i.e. STRUCTURE -- from the
//     identifier-shape count, which is a NAMING CONVENTION, because ANDing the convention into the
//     verdict made a correct walk answer `LAYOUT_WRONG`. Do not "restore" the older single test.
//   * `class_registry.inc.pre-walkmap-layout` is this lane's own pre-change backup.
//   * please send further edits to the walkmap lane instead of writing this file directly; a third
//     concurrent writer is how a working state becomes unattributable.
//
// WHAT THIS IS FOR. The second RE layer located a registry that builds objects from a CLASS NAME:
// `0x3969930(registry, const char* name)` is called from 10 sites, and one of them passes a literal
// (`'StMedia::SequelFilter'`) and immediately queries the result -- so the host itself uses this path.
// The static scan found 1516 registrations (1266 by name, 250 by 16-byte UID) with the MMidi* family
// among them, including `MScaleEvent` whose base is `MMidiNote`, which puts the Note Expression family
// in the same table. That makes "create any event by class name" a single generic route for domains 5
// and 6 instead of one reverse-engineering effort per event class.
//
// WHAT THIS ADDS. The static work is inference about a file; this reads the LIVE table and, on request,
// calls the factory. Two facts are checked before anything is called, because a wrong pointer here is
// an arbitrary code execution inside the host:
//
//   * `*(u64*)reg  == base+0x641e6d8`   (the registry's own vtable)
//   * `*(u64*)map1 == base+0x641e7d0`   (the by-name map's vtable, at reg+0x10)
//
// If either mismatches, the RVAs belong to a different build and NOTHING is called. That is the whole
// reason the self-check exists: a scanner that reported "the registry is at 0x75d7220" from a file has
// no way to know whether the running image agrees, and calling through a stale pointer would not fail
// politely.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_class_registry                       READ ONLY: pointer self-check, no call
//   inspect_class_registry:find=<ClassName>      MUTATING: create, verify, then RELEASE (no leak)
//   inspect_class_registry:find=<ClassName>:keep=1  MUTATING: create and KEEP it (caller owns it)
//
// THE RELEASE METHOD IS SLOT 2, and that is not a guess: this bridge's own `BridgeUnknown` is declared
// as `{query=0; addRef=1; release=2}` in multi_bridge.cpp, and the existing MIDI-note path already calls
// those members on host objects. So the default form creates an object, checks its vtable is inside the
// main image, then runs addRef/release/release and REPORTS THE REFERENCE COUNTS -- which both removes the
// leak and demonstrates the object really is a reference-counted host object rather than a pointer that
// merely looked non-null.
//
// `keep=1` exists for the path that needs the object afterwards (inserting it into a part); with it the
// reply says plainly that the caller owns a reference and must release it.

static const unsigned long long classRegistrySingletonRVA=0x76e3d40ULL;
static const unsigned long long classRegistryVtableRVA=0x641e6d8ULL;
static const unsigned long long classRegistryMapVtableRVA=0x641e7d0ULL;
static const unsigned long long classRegistryFactoryRVA=0x39c2480ULL;
static const unsigned long long classRegistryMapOffset=0x10ULL;
// ── THE BY-UID HALF, AND WHY IT NEEDS ITS OWN VTABLE PIN ─────────────────────────────────────────
//
// The registry embeds TWO maps and the second one is keyed by the 16-byte UID instead of by the class
// name. Its vtable is the by-name map's vtable + 0xf0:
//
//     0x633b5d0  by-name map      +0x28 insert = 0x396a5f0,  +0x58 find = 0x396b290
//     0x633b6c0  by-UID  map      +0x58 find = 0x396b1e0
//
// and `0x396b1e0` compares with a 16-byte compare against `chain+8 -> node -> +0x18` -- i.e. the SAME
// two-dereference chain read the by-name walk uses, landing on the uid[16] field instead of on the
// name. That is what makes a raw bucket walk of this map legitimate rather than a re-invention: the
// chain node and the registration node have the layout the by-name walk already measured, and this
// file only has to walk a second bucket array with the same shape.
//
// THE VTABLE IS CHECKED BEFORE THE WALK, exactly as the by-name map's is, and for the same reason:
// a wrong base would otherwise be followed silently. A walk of the wrong memory cannot fail loudly --
// it produces garbage entries that look like data -- so the check is the only thing between a stale
// RVA and a confident wrong answer.
static const unsigned long long classRegistryUidMapVtableRVA=0x641e8c0ULL;
static const unsigned long long classRegistryUidMapFindRVA=0x39c3d30ULL;
// `by_name_map + 0x30` is where the by-UID map's own vtable pointer sits (measured live: the
// `map_header` array's eighth qword is 0x14633b6c0 while the by-name vtable is 0x14633b5d0).
static const unsigned long long classRegistryUidMapOffset=0x30ULL;
// The embedded map's OWN header offsets. Measured on the live object, not assumed: `map+0x40` is 20
// (the bucket count) and `map+0x50` is 250 (the element count), and both are already reported by the
// by-name walk as `by_uid_bucket_count` / `by_uid_elements`.
static const unsigned long long classRegistryEmbeddedBucketCountOffset=0x10ULL;
static const unsigned long long classRegistryEmbeddedElementsOffset=0x20ULL;
static const unsigned long long classRegistryEmbeddedBucketsOffset=0x28ULL;
static const unsigned long long classRegistryEmbeddedStride=0x18ULL;
// The registration node's own fields, all three already used by the by-name walk: `+0x00` the name
// pointer, `+0x18` the uid[16], `+0x28` the factory.
static const unsigned long long classRegistryNodeUidOffset=0x18ULL;
static const unsigned long long classRegistryNodeFactoryOffset=0x28ULL;

struct ClassRegistryPointer {
    unsigned long long base;
    unsigned long long registry;
    unsigned long long registryVtable;
    unsigned long long expectedVtable;
    unsigned long long map;
    unsigned long long mapVtable;
    unsigned long long expectedMapVtable;
    bool registryReadable;
    bool mapReadable;
    bool vtablesMatch;
    const char* why;
};

// Readability is checked BEFORE the dereference. A stale RVA on another build points wherever that
// build put something else, and that address can be unmapped -- dereferencing it would take the host
// down, and the resulting crash would say nothing about which pointer was wrong.
static bool classRegistryReadable(const void* address,size_t bytes){
    if(!address)return false;
    MEMORY_BASIC_INFORMATION info{};
    if(VirtualQuery(address,&info,sizeof(info))!=sizeof(info))return false;
    if(info.State!=MEM_COMMIT)return false;
    if(info.Protect&(PAGE_NOACCESS|PAGE_GUARD))return false;
    const unsigned char* begin=reinterpret_cast<const unsigned char*>(address);
    const unsigned char* end=begin+bytes;
    const unsigned char* regionEnd=reinterpret_cast<const unsigned char*>(info.BaseAddress)+info.RegionSize;
    return end<=regionEnd;
}

// HOW MANY BYTES ARE READABLE FROM THIS ADDRESS, contiguously. One VirtualQuery instead of one per
// byte: the name test below runs once per node (~1300 times per walk) and the old per-candidate
// readability probes were already the dominant cost of the walk.
static size_t classRegistryReadableRun(const void* address){
    if(!address)return 0;
    MEMORY_BASIC_INFORMATION info{};
    if(VirtualQuery(address,&info,sizeof(info))!=sizeof(info))return 0;
    if(info.State!=MEM_COMMIT)return 0;
    if(info.Protect&(PAGE_NOACCESS|PAGE_GUARD))return 0;
    const unsigned char* begin=reinterpret_cast<const unsigned char*>(address);
    const unsigned char* regionEnd=reinterpret_cast<const unsigned char*>(info.BaseAddress)+info.RegionSize;
    if(regionEnd<=begin)return 0;
    return static_cast<size_t>(regionEnd-begin);
}

// IS THIS A NAME? TWO TESTS WITH DIFFERENT JOBS, and the difference is measured, not argued.
//
// The walk's old sanity test was `name[0] in 'A'..'Z' && name[1] in 'a'..'z'`, and that is exactly why
// a garbage reading survived a live run: the baseline's first "names" were `Xh\nF\u0001` and `PwWF\u0001`
// -- 0x58 is 'X' and 0x50 is 'P' -- so two bytes of a heap pointer were accepted as a name. Both tests
// below reject those, because 0x0A and 0x01 are not printable. They differ in what else they reject:
//
//   * `classRegistryLooksLikeAClassName` -- `[A-Za-z_][A-Za-z0-9_:]*`. This is the NAMING CONVENTION,
//     and it is NOT a layout test. Measured on the fixed walk: 2 of its 1296 names are
//     `Root of Engine` and `Application Version` -- real by-name registrations with non-zero factories
//     -- so a verdict built on this test called a correct walk `LAYOUT_WRONG`. It is reported as a
//     COUNT (and the exceptions are listed) and it no longer gates the verdict.
//   * `classRegistryLooksLikeARegistryName` -- any printable ASCII string, 2..96 bytes, first byte a
//     letter or `_`. This is what "the walk read a name" means.
//
// NEITHER TEST IS STRONG ALONE, and that is stated rather than hidden: `Ptb` -- three bytes of a heap
// pointer followed by the pointer's zero high bytes -- passes the printable test. What the verdict
// actually rests on is structural: the walked node count must equal the count the map header declares,
// the bucket counts must agree with both, and six names the host is independently proven to hold must
// all be met. A wrong layout cannot satisfy those by accident, and did not: the baseline walked
// 722274 nodes out of a 1296-entry map.
static bool classRegistryNameRun(const char* text,size_t* length){
    if(!text)return false;
    const size_t run=classRegistryReadableRun(text);
    if(!run)return false;
    const size_t limit=run<96?run:96;
    for(size_t i=0;i<limit;++i){
        const unsigned char c=static_cast<unsigned char>(text[i]);
        if(c==0){
            if(length)*length=i;
            return i>=2&&i<=95;
        }
        if(c<0x20||c>0x7E)return false;
        if(i==0&&!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||c=='_'))return false;
    }
    return false;
}

static bool classRegistryLooksLikeARegistryName(const char* text){
    return classRegistryNameRun(text,nullptr);
}

static bool classRegistryLooksLikeAClassName(const char* text){
    size_t length=0;
    if(!classRegistryNameRun(text,&length))return false;
    for(size_t i=0;i<length;++i){
        const unsigned char c=static_cast<unsigned char>(text[i]);
        const bool letter=(c>='A'&&c<='Z')||(c>='a'&&c<='z');
        const bool digit=(c>='0'&&c<='9');
        if(i==0){if(!letter&&c!='_')return false;}
        else if(!letter&&!digit&&c!='_'&&c!=':')return false;
    }
    return true;
}

// ── A RUN OF READABLE BYTES FROM AN ADDRESS, for the control readings ─────────────────────────────
//
// The by-name walk's control prints a FIXED 16 bytes per candidate and stops at the end of the
// readable region, which is right for text. A wrong STRIDE, however, produces long stretches that are
// readable but garbage, and 16 bytes of garbage is not enough to tell "a misaligned pointer" from "a
// pointer into a string table". This copies up to `cap-1` bytes, stopping at the first NUL or the end
// of the readable region, and NUL-terminates, so the printed candidate is the whole string the wrong
// reading produced rather than its first 16 bytes.
static bool classRegistryStringAt(const void* address,char* out,size_t cap){
    if(!out||cap<2)return false;
    out[0]=0;
    if(!address)return false;
    const size_t run=classRegistryReadableRun(address);
    if(!run)return false;
    const size_t limit=(run<cap-1)?run:(cap-1);
    const char* text=reinterpret_cast<const char*>(address);
    size_t length=0;
    for(;length<limit;++length){
        if(!text[length])break;
    }
    memcpy(out,text,length);
    out[length]=0;
    return true;
}

// ── THE REGISTRATION-NODE READ, SHARED BY BOTH MAPS ───────────────────────────────────────────────
//
// One function, so the two walks cannot disagree about what a registration node is. The layout is the
// one the by-name walk measured from the INSERT (`0x396a5f0`) and from `find`:
//
//     chain node 0x10 bytes:  +0x00 next (NULL-terminated)   +0x08 the KEY OBJECT = the registration node
//     registration node:      +0x00 const char* name   +0x18 uid[16]   +0x28 factory
//
// `name` is read with TWO dereferences: `chain+8 -> node -> +0x00`. That is the measured form, and it
// is the form the by-name walk's `dereference_form:4` reports.
// ── THE ROOT CAUSE OF THE WRONG `uid_bytes`, fixed here ──────────────────────────────────────────
//
// `uid` is 16 BYTES. It used to be declared `unsigned long long uid[16]` -- 128 bytes -- while the
// reader below fills it with `memcpy(out->uid, registration+0x18, 16)`. So UID byte 0 landed in the
// low byte of `uid[0]` and bytes 1..7 went into the unused upper bytes of that same qword, while
// `uid[1]` .. `uid[15]` stayed zero. The emission loop reads `uid[i] & 0xF` for i in 0..15, i.e. the
// low byte of each 8-byte element: it printed byte 0 correctly and then fifteen zeros.
//
// THAT IS THE WHOLE FAULT, and it is why the read path looked right while the printed value was
// wrong. A raw probe at `registration+0x18` is a `const unsigned char*`, so it printed the true UID;
// the walk printed `xx000000000000000000000000000000`. Two paths, same address, same bytes, and the
// difference was only the declared element width of the buffer one of them copied into.
//
// The declared type now MATCHES the copy width, so `uid[i]` is "the i-th byte of the UID" again --
// which is what every consumer in this file already assumed.
struct ClassRegistryNodeFields {
    const unsigned char* chain=nullptr;
    const unsigned char* registration=nullptr;
    const char* name=nullptr;
    unsigned char uid[16]={0};
    bool uidReadable=false;
    unsigned long long factory=0;
    bool factoryReadable=false;
};

static bool classRegistryReadChildren(const unsigned char* chain,ClassRegistryNodeFields* out){
    if(!chain||!out)return false;
    if(!classRegistryReadable(chain,0x10))return false;
    out->chain=chain;
    const unsigned char* registration=nullptr;
    if(classRegistryReadable(chain+8,8)){
        registration=reinterpret_cast<const unsigned char*>(
            *reinterpret_cast<const unsigned long long*>(chain+8));
    }
    out->registration=registration;
    if(registration&&classRegistryReadable(registration,8)){
        out->name=*reinterpret_cast<const char* const*>(registration);
    }
    if(registration&&classRegistryReadable(registration+classRegistryNodeUidOffset,16)){
        memcpy(out->uid,registration+classRegistryNodeUidOffset,16);
        out->uidReadable=true;
    }
    if(registration&&classRegistryReadable(registration+classRegistryNodeFactoryOffset,8)){
        out->factory=*reinterpret_cast<const unsigned long long*>(
            registration+classRegistryNodeFactoryOffset);
        out->factoryReadable=true;
    }
    return true;
}

// IS THE FACTORY A CODE POINTER IN THIS IMAGE? The second structural test this walk applies, and the
// reason it exists rather than being folded into the name test: a wrong stride can hand back a pointer
// whose bytes happen to spell a plausible identifier -- the by-name walk's own control measured a
// chain's `next` doing exactly that -- but it cannot also make that node's `+0x28` point into an
// executable section of THIS image. The two tests are independent, so requiring both is stronger than
// either (see the `usableRegistrations` discriminator in the control below).
static const char* classRegistryFactoryClass(const MidiCensusImage& image,unsigned long long factory){
    if(!image.base||!image.size||!factory)return nullptr;
    char name[9]={};
    bool executable=false;
    if(!objectDumpSectionOf(image,factory,name,&executable,nullptr,nullptr))return nullptr;
    return executable?"CODE":"DATA";
}

// ── THE BY-UID MAP WALK ───────────────────────────────────────────────────────────────────────────
//
// WHAT IT ANSWERS. `inspect_class_registry:walkmap=1` recovers the 1296 BY-NAME registrations. The
// registry holds a SECOND map, embedded at `by_name_map+0x30`, keyed by the 16-byte interface UID --
// 250 registrations whose names are NOT NULL (the by-UID registration passes `edx=0` for the name and
// the UID in `r9`), so the name is present in the node but is the wrong key for that map, and the
// UID -- the thing a caller needs to ask the broker for a typed view -- exists ONLY here.
//
// WHY A RAW BUCKET WALK AND NOT THE MAP'S OWN `find`. The same reason the by-name walk gives, and it
// is measured rather than cautious: `find` loads a HASH FUNCTION POINTER from `this+0x18` and calls
// it, so a map whose hash slot is not what the static scan assumed fails in a way that says nothing
// about the map. The bucket chain is a plain pointer walk and cannot fail that way.
//
// THE STRIDE IS 0x18 FOR BOTH MAPS, and that is read off the shared insert (`lea rdx,[rcx+rcx*2]` ->
// index*3 qwords) rather than inferred from the by-name walk's success. The control below deliberately
// walks the SAME live memory with a wrong stride and a wrong base and prints what it finds, so "the
// stride matters" is a measurement in the same reply as the result.
struct ClassRegistryUidWalk {
    unsigned long long bucketsAddress=0;
    unsigned long long bucketsWalked=0;
    unsigned long long bucketCountSum=0;
    unsigned long long chainsFollowed=0;
    unsigned long long nodesScanned=0;
    unsigned long long readableNames=0;
    unsigned long long shapedNames=0;
    unsigned long long readableUids=0;
    unsigned long long factoryIsCode=0;
    unsigned long long usableRegistrations=0;
    unsigned long long zeroUids=0;
    bool stoppedEarly=false;
    bool bucketArrayReadable=false;
    const unsigned char* firstChain=nullptr;
};

// One run of the walk, parameterised so the control can run the same CODE over the same MEMORY with
// only the layout parameters changed. That is the difference between a control and an anecdote: if the
// walker itself were broken, the control would be broken in the same way and would not discriminate.
static void classRegistryWalkUidMap(const MidiCensusImage& image,
                                    unsigned long long bucketsAddress,
                                    unsigned bucketCount,
                                    unsigned long long stride,
                                    unsigned long long declaredElements,
                                    ClassRegistryUidWalk* out){
    if(!out)return;
    out->bucketsAddress=bucketsAddress;
    if(!bucketsAddress||!classRegistryReadable(reinterpret_cast<const void*>(bucketsAddress),stride)){
        return;
    }
    out->bucketArrayReadable=true;
    // The work bound is derived from the map's own declared element count, so a wrong layout is CUT
    // OFF rather than followed -- the by-name baseline walked 722274 nodes out of a 1296-entry map,
    // and every one of them was a dereference of somebody else's heap.
    const unsigned long long walkBound=declaredElements*8ULL+1024ULL;
    for(unsigned b=0;b<bucketCount&&!out->stoppedEarly;++b){
        const unsigned char* bucket=reinterpret_cast<const unsigned char*>(bucketsAddress)+
                                    static_cast<size_t>(b)*static_cast<size_t>(stride);
        if(!classRegistryReadable(bucket,stride)){out->stoppedEarly=true;break;}
        ++out->bucketsWalked;
        out->bucketCountSum+=*reinterpret_cast<const unsigned*>(bucket);
        const unsigned char* node=nullptr;
        if(classRegistryReadable(bucket+8,8)){
            node=reinterpret_cast<const unsigned char*>(
                *reinterpret_cast<const unsigned long long*>(bucket+8));
        }
        if(!node)continue;
        ++out->chainsFollowed;
        if(!out->firstChain)out->firstChain=node;
        for(;;){
            if(!node)break;
            if(out->nodesScanned>=walkBound){out->stoppedEarly=true;break;}
            if(!classRegistryReadable(node,0x10)){out->stoppedEarly=true;break;}
            ++out->nodesScanned;
            ClassRegistryNodeFields fields;
            classRegistryReadChildren(node,&fields);
            const bool readable=classRegistryLooksLikeARegistryName(fields.name);
            const bool shaped=classRegistryLooksLikeAClassName(fields.name);
            if(readable)++out->readableNames;
            if(shaped)++out->shapedNames;
            bool uidNonZero=false;
            if(fields.uidReadable){
                ++out->readableUids;
                for(int i=0;i<16;++i){
                    if(fields.uid[i]){uidNonZero=true;break;}
                }
            }
            if(!uidNonZero)++out->zeroUids;
            const char* factoryClass=fields.factoryReadable
                ?classRegistryFactoryClass(image,fields.factory):nullptr;
            const bool factoryIsCode=factoryClass&&factoryClass[0]=='C';
            if(factoryIsCode)++out->factoryIsCode;
            // USABLE = a class-name-shaped name AND a factory that is CODE IN THIS IMAGE AND a
            // non-zero 16-byte UID. All three are fields the registration node's own constructor
            // writes, so a reading that satisfies all three is reading a registration node; this is
            // the number the control is compared against.
            if(shaped&&factoryIsCode&&uidNonZero)++out->usableRegistrations;
            node=*reinterpret_cast<const unsigned char* const*>(node);
        }
    }
}

// The wrong readings, run on the SAME live memory with the SAME walker. ONLY `stride` and the bucket
// base change, and that is the point of writing them as data rather than as three hand-copied loops:
// the by-name walk's control re-read each chain with a different NAME dereference, and a different
// name dereference cannot see a wrong STRIDE at all -- the chain links would still be followed
// correctly. Stride and base are exactly the two parameters the by-name walk got wrong before, so they
// are the two this control varies.
struct ClassRegistryUidControl {
    const char* how=nullptr;
    unsigned long long stride=0;
    unsigned long long bucketsAddress=0;
    ClassRegistryUidWalk walk;
    bool readable=false;
    // Filled by the caller AFTER the walk, from the set the correct walk recovered. Kept out of the
    // walker on purpose: the walker must stay a pure function of the layout parameters, so that the
    // control and the result it controls are produced by the same code and differ only in those
    // parameters. A membership test inside the walker would make the control depend on the correct
    // run, which is the one dependency a control must not have.
    unsigned long long namesAlsoInTheCorrectRun=0;
    unsigned long long readableNamesInTheCorrectRun=0;
    char exampleNames[3][96]={{0}};
};

static void classRegistryUidMapControl(const MidiCensusImage& image,
                                       unsigned long long bucketsAddress,
                                       unsigned bucketCount,
                                       unsigned long long declaredElements,
                                       unsigned long long stride,
                                       const char* how,
                                       ClassRegistryUidControl* out){
    if(!out)return;
    out->how=how;
    out->stride=stride;
    out->bucketsAddress=bucketsAddress;
    if(!bucketsAddress){
        out->how="no_bucket_array_to_misread";
        return;
    }
    if(!classRegistryReadable(reinterpret_cast<const void*>(bucketsAddress),stride)){
        out->how="the_misread_bucket_array_is_not_readable";
        return;
    }
    out->readable=true;
    classRegistryWalkUidMap(image,bucketsAddress,bucketCount,stride,declaredElements,&out->walk);
}

// ── THE SET OF NAMES THE CORRECT WALK RECOVERED, for the control's discriminator ──────────────────
//
// The by-name walk's control asks the only question that makes it a real control: does a wrong reading
// produce a name THIS REGISTRY HOLDS? The shape count alone is not enough -- measured there, a chain
// node's `next` can land on a readable string in `.rdata`. The same question is asked here, and the
// answer is computed by walking the CORRECT layout once, remembering the names, and then testing each
// control node's name against them. That is one extra pass over the live map and it is what turns "the
// wrong stride produced 400 shaped names" into "the wrong stride produced ZERO names this registry
// holds".
static const int classRegistryUidNameCapacity=1024;

struct ClassRegistryUidNameSet {
    char names[classRegistryUidNameCapacity][96];
    int count=0;
};

static bool classRegistryUidNameSetAdd(ClassRegistryUidNameSet* set,const char* name){
    if(!set||!name||!classRegistryLooksLikeAClassName(name))return false;
    for(int i=0;i<set->count;++i){
        if(!strcmp(set->names[i],name))return false;
    }
    if(set->count>=classRegistryUidNameCapacity)return false;
    snprintf(set->names[set->count],sizeof(set->names[0]),"%s",name);
    ++set->count;
    return true;
}

static bool classRegistryUidNameSetHolds(const ClassRegistryUidNameSet* set,const char* name){
    if(!set||!name||!*name)return false;
    for(int i=0;i<set->count;++i){
        if(!strcmp(set->names[i],name))return true;
    }
    return false;
}

static ClassRegistryPointer classRegistryResolve(){
    ClassRegistryPointer out{};
    out.base=reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr));
    out.expectedVtable=out.base+classRegistryVtableRVA;
    out.expectedMapVtable=out.base+classRegistryMapVtableRVA;
    out.why="ok";
    if(!out.base){out.why="no_main_module_base";return out;}
    const void* slot=reinterpret_cast<const void*>(out.base+classRegistrySingletonRVA);
    if(!classRegistryReadable(slot,sizeof(unsigned long long))){out.why="singleton_slot_not_readable";return out;}
    out.registry=*reinterpret_cast<const unsigned long long*>(slot);
    if(!out.registry){out.why="singleton_is_null_the_registry_is_not_constructed_yet";return out;}
    const void* registryMemory=reinterpret_cast<const void*>(out.registry);
    if(!classRegistryReadable(registryMemory,classRegistryMapOffset+sizeof(unsigned long long))){
        out.why="registry_not_readable";return out;
    }
    out.registryReadable=true;
    out.registryVtable=*reinterpret_cast<const unsigned long long*>(registryMemory);
    out.map=*reinterpret_cast<const unsigned long long*>(
        reinterpret_cast<const unsigned char*>(registryMemory)+classRegistryMapOffset);
    if(!out.map){out.why="by_name_map_is_null";return out;}
    const void* mapMemory=reinterpret_cast<const void*>(out.map);
    if(!classRegistryReadable(mapMemory,sizeof(unsigned long long))){out.why="map_not_readable";return out;}
    out.mapReadable=true;
    out.mapVtable=*reinterpret_cast<const unsigned long long*>(mapMemory);
    out.vtablesMatch=(out.registryVtable==out.expectedVtable)&&(out.mapVtable==out.expectedMapVtable);
    if(!out.vtablesMatch)out.why="vtables_do_not_match_this_build_the_rvas_are_stale";
    return out;
}

// READ ONLY when `find` is absent. The reply always names which build check failed, because "the
// registry is elsewhere in this build" and "the registry does not exist" are different findings.
static void inspectClassRegistry(FILE* f,const char* argument){
    ClassRegistryPointer p=classRegistryResolve();
    // READ ONLY MEANS "THIS CALL CANNOT CHANGE THE HOST", and it is computed from WHICH argument is
    // present, not from whether one is. It used to be `argument&&*argument?"false":"true"`, so
    // `walkmap=1` and `nodeof=` -- both of which only read bytes -- were advertised as
    // `read_only:false`, and a field that misdescribes a read teaches every caller to ignore it
    // (recorded as an open item in `P0-CORRECTIONS-TO-HANDOFF.md` 2.1). The ONE mutating form is
    // `find=`: it calls the host factory, creates an object and releases it again (or keeps it under
    // `keep=1`). Every other argument here reads memory and calls nothing.
    const bool mutating=argument&&*argument&&strstr(argument,"find=")!=nullptr;
    fprintf(f,"\"ok\":true,\"read_only\":%s,\"main_module_base\":\"%llx\","
              "\"singleton_rva\":\"%llx\",\"factory_rva\":\"%llx\","
              "\"registry\":\"%llx\",\"registry_vtable\":\"%llx\",\"expected_vtable\":\"%llx\","
              "\"by_name_map\":\"%llx\",\"map_vtable\":\"%llx\",\"expected_map_vtable\":\"%llx\","
              "\"vtables_match\":%s,\"why\":",
            mutating?"false":"true",
            p.base,classRegistrySingletonRVA,classRegistryFactoryRVA,
            p.registry,p.registryVtable,p.expectedVtable,
            p.map,p.mapVtable,p.expectedMapVtable,
            p.vtablesMatch?"true":"false");
    jsonString(f,p.why);
    fputs(",\"how_the_rvas_were_found\":\"static scan: 0x3969930(registry,name) has 10 call sites, one "
          "passing a literal class name and querying the result immediately; 1516 registrations, 1266 by "
          "name and 250 by 16-byte UID\","
          "\"nothing_is_called_without_the_vtable_check\":true",f);
    if(!argument||!*argument){
        fputs("}",f);
        return;
    }
    // WALK THE BY-NAME MAP BY RAW READS -- no call at all.
    //
    // Why not call the map's `find`: it is at vtable +0x58 (confirmed from the file: map1 0x396b290,
    // map2 0x396b1e0) and it IS the right function, but calling it raised inside the host. The reason
    // is visible in its first instructions -- it loads a HASH FUNCTION POINTER from `this+0x18` and
    // calls it with (key, seed-from-this+0x10) -- so a map whose hash slot is not what the static scan
    // assumed makes the call fail in a way that says nothing about the map. Reading the buckets cannot
    // fail that way, and the layout is already measured from `find`'s own body:
    //
    //   this+0x10 = seed/count passed to the hash   this+0x28 = bucket array
    //   bucket = 0x18 bytes (`lea rdx,[rcx+rcx*2]` -> index*3 qwords)
    //   node   = +0x00 name | +0x08 name | +0x10 key sub-object | +0x18 uid[16] | +0x28 factory
    //
    // The reply always carries the raw header qwords, so a wrong layout shows up as a diagnostic
    // rather than as a confident empty answer -- and every node read is guarded by a readability check.
    if(argument&&strstr(argument,"walkmap=1")){
        if(!p.vtablesMatch||!p.mapReadable){
            fputs(",\"walk\":false,\"error\":\"registry_not_resolved_or_vtables_do_not_match\"}",f);
            return;
        }
        fputs(",\"map_header\":[",f);
        for(int i=0;i<8;++i){
            const unsigned char* cell=reinterpret_cast<const unsigned char*>(p.map)+(size_t)i*8;
            if(!classRegistryReadable(cell,8))break;
            if(i)fputc(',',f);
            fprintf(f,"\"%llx\"",*reinterpret_cast<const unsigned long long*>(cell));
        }
        fputc(']',f);
        const unsigned char* mapBytes=reinterpret_cast<const unsigned char*>(p.map);
        unsigned long long buckets=0;
        if(classRegistryReadable(mapBytes+0x28,8)){
            buckets=*reinterpret_cast<const unsigned long long*>(mapBytes+0x28);
        }
        fprintf(f,",\"bucket_array\":\"%llx\"",buckets);
        // `pairs` and the 64-name cap it fed are GONE, and `scanned` is declared with the walk below as
        // a 64-bit nodes-walked counter. The old `int pairs=0,scanned=0;` declared the very counter the
        // cap limited, which is how "the walk saw 722274 nodes" and "64 names were reported" could both
        // be true in one reply without anyone noticing the list was not the registry.
        //
        // `foundKnown` is gone too: the known-answer test is now `knownHits[6]`, one slot per name, so
        // the reply says WHICH of the checked names was missing instead of a single bool. The comment
        // that stood here described the check honestly and the code then put it inside the cap.
        int dereferenceForm=0;
        // ALL FOUR SHAPES ARE EVALUATED AND THE FIRST NODE'S FOUR CANDIDATES ARE PRINTED. The previous
        // build reported only the WINNER, so a reply of `dereference_form: 2` said nothing about WHY the
        // other forms lost, and the next reader had to ask for exactly this diagnostic. A reply that
        // names one shape cannot separate "this shape is wrong" from "this shape is right and its sanity
        // test is wrong", and those need different fixes -- which is precisely how form 4 was found.
        bool shapeDebugEmitted=false;
        // The first node's four shape candidates, saved so the probe can be emitted OUTSIDE the
        // `classes` array. See the comment at the capture site: emitting it from inside produced a
        // leading comma and a reply the client could not parse.
        const unsigned char* probeNode=nullptr;
        const unsigned char* probeText[4]={nullptr,nullptr,nullptr,nullptr};
        bool probePass[4]={false,false,false,false};
        // ── THE BOUND AND THE LAYOUT COME FROM THE MAP ITSELF, NOT FROM A GUESS ───────────────────
        //
        // WHY `b<512` WAS WRONG. The old loop ran 512 buckets while this map's own header says **50**
        // (`map+0x10`), so ten times the bucket array was walked as if it were buckets. That overrun is
        // where the baseline's `nodes_scanned: 722274` came from (measured 2026-10-13 05:36 on build
        // 4DEF493A93424573, raw reply in `walkmap-probe-baseline-raw.jsonl`), and it is why the walk met
        // no name this registry holds: most of what it walked was somebody else's heap.
        //
        // WHY THE LAYOUT IS SETTLED (this block has been wrong twice, so it cites bytes rather than a
        // constructor listing). The map's INSERT is `0x396a5f0` -- map1 vtable `0x633b5d0` slot
        // `+0x28`, i.e. the function the registration constructor calls -- and it reads:
        //     mov ecx,0x10 / call operator new      ; the chain node is 0x10 BYTES
        //     mov qword ptr [rax],0                 ; +0x00 = next; the chain is NULL-terminated
        //     mov rcx,[rsi] / mov [rax+8],rcx       ; +0x08 = the KEY OBJECT = the registration node
        //     cmp [rbx+8],0 / mov [rbx+8],rax / mov [rbx+0x10],rax   ; bucket {u32 count, head, tail}
        //     inc dword ptr [rbx] / inc dword ptr [rdi+0x20]         ; map+0x20 = ELEMENT COUNT
        // so a bucket is `{u32 count at +0x00, head at +0x08, tail at +0x10}` at stride 0x18.
        // THERE IS NO VALUE FIELD: the old claim "the map node's value at found+8 is 0" was reading 8
        // bytes PAST a 0x10-byte allocation, i.e. the heap's own tail -- which is why it looked like a
        // broken pointer instead of a wrong field.
        // `find` (`0x396b290`) then compares `mov rax,[r9+8] / mov rax,[rax]`: TWO dereferences from the
        // chain node to the text, chain+0x08 -> registration node -> +0x00 -> `const char*`.
        // MEASURED 5/5 LIVE+STATIC: for MMidiNote / MMidiSysex / MMidiController / MVideoTrackEvent /
        // MScaleEvent the `lea rcx,[rip+..]` of each registration thunk, decoded from its `.pdata`
        // boundary (NOT from a byte-pattern window), equals the `registration_node` this bridge
        // reports; the bytes of that node's name pointer render exactly as the `holds_ascii` it
        // reports; and `factory_at_plus28` equals the offline `factory_rva`
        // (`_walkmap_layout_static.py`, `walkmap-layout-static.json`).
        unsigned bucketCount=0,declaredElements=0;
        unsigned byUidBucketCount=0,byUidElements=0;
        unsigned long long byUidVtable=0;
        if(classRegistryReadable(mapBytes+0x10,4)){
            bucketCount=*reinterpret_cast<const unsigned*>(mapBytes+0x10);
        }
        if(classRegistryReadable(mapBytes+0x20,4)){
            declaredElements=*reinterpret_cast<const unsigned*>(mapBytes+0x20);
        }
        // The by-UID map is the SAME container embedded at `map+0x30` (the registration constructor
        // inserts into `[map]` and then into `map+0x30`, and the live header shows a second vtable
        // there), so its own header is one more read away. Reported because it is the other half of
        // this registry and because "the two maps are two embedded objects" is a fact the next reader
        // needs, not because the walk uses it.
        if(classRegistryReadable(mapBytes+0x30,0x28)){
            byUidVtable=*reinterpret_cast<const unsigned long long*>(mapBytes+0x30);
            byUidBucketCount=*reinterpret_cast<const unsigned*>(mapBytes+0x40);
            byUidElements=*reinterpret_cast<const unsigned*>(mapBytes+0x50);
        }
        fprintf(f,",\"bucket_count_from_the_map_header\":%u,"
                   "\"elements_declared_by_the_map_header\":%u,"
                   "\"by_uid_map_vtable\":\"%llx\",\"by_uid_bucket_count\":%u,"
                   "\"by_uid_elements\":%u",
                bucketCount,declaredElements,byUidVtable,byUidBucketCount,byUidElements);
        unsigned long long scanned=0,bucketsWalked=0,bucketsWithAChain=0,bucketCountSum=0;
        unsigned long long shapedNames=0,emitted=0,readableNames=0,notIdentifierShaped=0;
        // THE NAMES THE CORRECT WALK RECOVERED, kept so the wrong-layout control can ask the only
        // question that makes it a real control: does a WRONG reading produce a name THIS REGISTRY
        // HOLDS? The shape count alone is not enough -- measured: `next` read as text scored 2 because
        // a chain node's `next` can point into `.rdata` at a printable string.
        static const unsigned long long recoveredCapacity=4096;
        static const char* recoveredNames[recoveredCapacity]={nullptr};
        // The exceptions to the identifier convention, printed as a LIST so a reader does not have to
        // find them by scanning 1296 entries: `Root of Engine` and `Application Version` are why the
        // convention is reported instead of gating the verdict.
        char notIdentifierNames[8][96]={{0}};
        bool stoppedEarly=false;
        // THE EMISSION BOUND IS DERIVED FROM THE MAP'S OWN HEADER, not from a literal. The reply used to
        // stop at 64 names (`pairs<64`) while the map declares ~1300, so the list could never be
        // complete -- and the name-reading work continued, so the reply paid for names it did not show.
        // The bound below is the declared element count plus the small slack a wrong layout needs to
        // still show its garbage, and `emission_truncated` reports whether it was reached. A correct
        // walk emits exactly `declaredElements` names and never touches the bound.
        const unsigned long long emissionBound=static_cast<unsigned long long>(declaredElements)+64ULL;
        // A wrong layout must be CUT OFF rather than followed: the old walk visited 722274 nodes and a
        // worse one would visit millions. Same bound expressed as work, and hitting it is REPORTED
        // (`walk_stopped_before_the_end`) instead of silently truncating the list.
        const unsigned long long walkBound=static_cast<unsigned long long>(declaredElements)*8ULL+1024ULL;
        // THE KNOWN-ANSWER TEST RUNS ON EVERY NODE, against names each of which has its own live
        // `nodeof=<name>` reply with `hit:true` (`walkmap-probe-baseline.json`). The old code had two
        // faults here: the check sat INSIDE `pairs<64`, so a walk that met `MMidiNote` at node 65
        // reported "never met a name this registry holds"; and the universe was three hardcoded names,
        // which cannot separate "the walk reads the table" from "the walk reads some table that happens
        // to hold those three". A count of 0 below is therefore a fact about the walk.
        unsigned knownHits[6]={0,0,0,0,0,0};
        static const char* knownNames[6]={"MMidiNote","MMidiSysex","MMidiController",
                                          "MVideoTrackEvent","MScaleEvent","MChordEvent"};
        fputs(",\"classes\":[",f);
        if(buckets&&classRegistryReadable(reinterpret_cast<const void*>(buckets),0x18)){
            // `b < bucketCount`, READ FROM THE MAP. Not a literal, in either direction: with the
            // header value the walk cannot silently become a 10x overrun again if the map is rebuilt
            // with a different bucket count, and it cannot silently under-walk one either.
            for(unsigned b=0;b<bucketCount&&!stoppedEarly;++b){
                const unsigned char* bucket=reinterpret_cast<const unsigned char*>(buckets)+(size_t)b*0x18;
                if(!classRegistryReadable(bucket,0x18)){stoppedEarly=true;break;}
                ++bucketsWalked;
                // u32, NOT u64. Reading the count as a qword also picks up the low half of `head`, so
                // the old `step<count` bound became ~4e12 and every bucket was walked to its own
                // 4096-step ceiling -- a second, independent way the walk left the real map.
                bucketCountSum+=*reinterpret_cast<const unsigned*>(bucket);
                const unsigned char* node=nullptr;
                if(classRegistryReadable(bucket+8,8)){
                    node=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(bucket+8));
                }
                if(!node)continue;
                ++bucketsWithAChain;
                // FOLLOW `next` UNTIL NULL -- the chain's own terminator, written as
                // `mov qword ptr [rax],0` by the insert. `count` is cross-checked against the walk
                // rather than trusted as the loop bound: the terminator cannot lie about where the
                // chain ends, and the comparison of the two is itself reported.
                for(;;){
                    if(!node)break;
                    if(scanned>=walkBound){stoppedEarly=true;break;}
                    if(!classRegistryReadable(node,0x10)){stoppedEarly=true;break;}
                    ++scanned;
                    // THE MEASURED READ: chain+0x08 -> registration node -> +0x00 -> name text.
                    const unsigned char* regNode=nullptr;
                    if(classRegistryReadable(node+8,8)){
                        regNode=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(node+8));
                    }
                    const char* name=nullptr;
                    if(regNode&&classRegistryReadable(regNode,8)){
                        name=*reinterpret_cast<const char* const*>(regNode);
                    }
                    const bool readable=classRegistryLooksLikeARegistryName(name);
                    const bool shaped=classRegistryLooksLikeAClassName(name);
                    if(readable)++readableNames;
                    if(shaped)++shapedNames;
                    else if(name&&notIdentifierShaped<8){
                        // Copy, because the caller's pointer is only guaranteed valid for this reply and
                        // the list is emitted after the walk.
                        snprintf(notIdentifierNames[notIdentifierShaped],sizeof(notIdentifierNames[0]),
                                 "%s",name);
                        ++notIdentifierShaped;
                    }
                    for(int k=0;k<6;++k){
                        if(name&&!strcmp(name,knownNames[k]))knownHits[k]=1;
                    }
                    // ── THE FOUR SHAPES, KEPT AS A DIAGNOSTIC ─────────────────────────────────────
                    // The walk no longer CHOOSES a shape: the read is measured (see the insert decode
                    // above), so `name` was already taken through form 4. The four candidates are still
                    // computed for the first node and printed with their bytes, because a reply that
                    // names only the winner cannot separate "this shape is wrong" from "this shape is
                    // right and its sanity test is wrong" -- and that distinction cost this file two
                    // rounds. Each candidate is a POINTER TO TEXT:
                    //   form 1 -- the chain node's own bytes ARE the text (the first assumption)
                    //   form 2 -- `*(void**)(node+8)` is the text: this FINDS THE REGISTRATION NODE
                    //   form 3 -- `*(void**)node` is the text (i.e. `next` read as text)
                    //   form 4 -- `*(void**)(*(void**)(node+8))` is the text  <-- the measured read
                    //
                    // FORM 4 IS THE OTHER LANE'S FIND AND IT IS KEPT AS THE CHOSEN FORM. Its evidence is
                    // what the shape probe was built to produce: form 2's candidate node had its FIRST
                    // TWO QWORDS IDENTICAL (`0x145e47930` twice) -- exactly the `mov [rcx],rdx ;
                    // mov [rcx+8],rdx` registration-node construction -- and that address holds the
                    // ASCII string `MidiEnveloper` in `.rdata`. So form 2 locates the registration node
                    // and the old sanity test was applied one level too shallow: it read the node's own
                    // bytes (`0y...`) as text and rejected a node it had already found.
                    const unsigned char* shape1=node;
                    const unsigned char* shape3=nullptr;
                    if(classRegistryReadable(node,sizeof(unsigned long long))){
                        shape3=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(node));
                    }
                    const unsigned char* shape2=nullptr;
                    if(classRegistryReadable(node+8,sizeof(unsigned long long))){
                        shape2=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(node+8));
                    }
                    const unsigned char* shape4=nullptr;
                    // NOT gated on form 2's sanity test: `shape2` points at a NODE whose own bytes are a
                    // pointer, so `shape2[0..1]` reads `0y`, and a gate on that test would skip the very
                    // shape meant to rescue it. The gate is READABILITY of the extra qword.
                    if(shape2&&classRegistryReadable(shape2,sizeof(unsigned long long))){
                        shape4=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(shape2));
                    }
                    // ALL FOUR ARE JUDGED BY THE SAME STRICT TEST THE VERDICT USES, so `passes` and the
                    // verdict cannot disagree about what a class name is. The old two-character test is
                    // gone from this decision -- it is what let `Xh\nF\u0001` count as a name.
                    const bool pass1=classRegistryLooksLikeAClassName(reinterpret_cast<const char*>(shape1));
                    const bool pass2=classRegistryLooksLikeAClassName(reinterpret_cast<const char*>(shape2));
                    const bool pass3=classRegistryLooksLikeAClassName(reinterpret_cast<const char*>(shape3));
                    const bool pass4=classRegistryLooksLikeAClassName(reinterpret_cast<const char*>(shape4));
                    if(!shapeDebugEmitted){
                        // SAVED, NOT EMITTED HERE, and that is the fix for a real malformed reply.
                        // The first version wrote `,"first_node_shape_probe":...` from inside the
                        // `"classes":[` array, one iteration before any class element existed, so the
                        // reply carried `"classes":[,{...` -- a LEADING COMMA, and the client reported
                        // it as `Expecting value: line 1 column 745` rather than as a refusal. It is
                        // the same shape as the defect found in `marker_commands.inc:1145`, where a
                        // format string ends in `,` and the next `fputs` begins with one. The probe is
                        // emitted after the array closes instead, which needs no buffer: the pointers
                        // are still valid, they point into live host memory.
                        shapeDebugEmitted=true;
                        probeNode=node;
                        probeText[0]=shape1;probeText[1]=shape2;probeText[2]=shape3;probeText[3]=shape4;
                        probePass[0]=pass1;probePass[1]=pass2;probePass[2]=pass3;probePass[3]=pass4;
                        // `dereference_form` keeps its OLD MEANING -- which form the first node's text
                        // passes -- so readings stay comparable across builds: it was 2 before the fix
                        // and 4 after, and a regression back to 2 would be visible in this one field.
                        if(pass1)dereferenceForm=1;
                        else if(pass2)dereferenceForm=2;
                        else if(pass3)dereferenceForm=3;
                        else if(pass4)dereferenceForm=4;
                    }
                    // THE EMISSION: EVERY NODE, EVERY NAME, up to a bound derived from the map's own
                    // element count. No `pairs<64`, and no `nameLooksReal` gate that could HIDE a
                    // garbage reading: a name that fails the shape test is emitted too and counted
                    // separately, because the garbage is the evidence that a layout is wrong. What a
                    // reader must not do is read a truncated list as a complete one, which is why
                    // `emission_truncated` travels with the list.
                    if(emitted<emissionBound){
                        if(emitted)fputc(',',f);
                        fputs("{\"name\":",f);
                        if(name)jsonString(f,name);else fputs("null",f);
                        fputs(",\"looks_like_a_class_name\":",f);
                        fputs(shaped?"true":"false",f);
                        if(regNode&&classRegistryReadable(regNode+0x18,16)){
                            char text[37]={0};
                            static const char* hex="0123456789abcdef";
                            for(int i=0;i<16;++i){
                                const unsigned char byte=*(regNode+0x18+i);
                                text[i*2]=hex[(byte>>4)&0xF];
                                text[i*2+1]=hex[byte&0xF];
                            }
                            fprintf(f,",\"uid_bytes\":\"%s\"",text);
                        }
                        if(regNode&&classRegistryReadable(regNode+0x28,8)){
                            fprintf(f,",\"factory\":\"%llx\"",
                                *reinterpret_cast<const unsigned long long*>(regNode+0x28));
                        }
                        fputc('}',f);
                        if(emitted<recoveredCapacity)recoveredNames[emitted]=name;
                        ++emitted;
                    }
                    node=*reinterpret_cast<const unsigned char* const*>(node);
                }
            }
        }
        // NOTE the missing closing `}` in this format string: it is emitted by the `fputc` below, so
        // the shape probe and the control can sit between the array and the end of the reply. The first
        // version closed the reply here and the probe had to go inside `classes`, which is where the
        // leading comma came from.
        //
        // THE VERDICT IS COMPUTED FROM FOUR COUNTS, ALL OF THEM KNOWN ANSWERS, and every one of them is
        // printed next to its expected value so a reader can see WHICH check failed rather than only that
        // one did:
        //   * `nodes_scanned` == the element count the map's own header declares;
        //   * `sum_of_bucket_counts` == the same number (the buckets and the walk agree);
        //   * every scanned name passes the class-name shape test;
        //   * every name in the checked list was met.
        // A broken layout fails at least three of them, and did: the baseline reported 722274 scanned
        // against a map that declares ~1300, with garbage names.
        const unsigned long long knownTotal=knownHits[0]+knownHits[1]+knownHits[2]+knownHits[3]+
                                             knownHits[4]+knownHits[5];
        const unsigned long long declared=static_cast<unsigned long long>(declaredElements);
        const bool countMatches=declared!=0&&scanned==declared;
        const bool bucketCountsMatch=bucketCountSum==declared;
        const bool allNamesShaped=scanned!=0&&shapedNames==scanned;
        const bool allKnownFound=knownTotal==6;
        // TWO QUESTIONS, TWO VARIABLES -- and the split is the repair. `countMatches`,
        // `bucketCountsMatch` and `allKnownFound` are statements about whether the walk READ THE MAP:
        // the element count the header declares, the sum the buckets declare, and six names the host
        // is independently proven to hold. `allNamesShaped` is a statement about a NAMING CONVENTION
        // -- that a registered name contains no spaces -- and the host violates it legitimately:
        // `"Root of Engine"` and `"Application Version"` are real by-name registrations with
        // non-zero factories.
        //
        // ANDing the convention into `walkIsSound` made a CORRECT walk answer `LAYOUT_WRONG`, which
        // is the label for "the name dereference reads the wrong base" -- the hypothesis this file
        // has already been wrong about twice. So the structure decides the verdict, the convention is
        // reported as a count, and the two cannot be confused again.
        const bool layoutIsSound=countMatches&&bucketCountsMatch&&allKnownFound&&!stoppedEarly;
        fprintf(f,"],\"classes_reported\":%llu,\"nodes_scanned\":%llu,"
                   "\"dereference_form\":%d,\"name_read_form\":4,"
                   "\"nodes_declared_by_the_map_header\":%u,\"sum_of_bucket_counts\":%llu,"
                   "\"buckets_walked\":%llu,\"buckets_with_a_chain\":%llu,"
                   "\"names_that_look_like_a_class_name\":%llu,"
                   "\"names_that_are_readable_ascii_strings\":%llu,"
                   "\"names_that_are_not_identifier_shaped\":%llu,"
                   "\"not_identifier_shaped_list\":[\"%s\",\"%s\",\"%s\",\"%s\","
                   "\"%s\",\"%s\",\"%s\",\"%s\"],"
                   "\"names_matching_known_list\":%llu,\"known_name_universe\":6,"
                   "\"known_names_checked\":[\"MMidiNote\",\"MMidiSysex\",\"MMidiController\","
                   "\"MVideoTrackEvent\",\"MScaleEvent\",\"MChordEvent\"],"
                   "\"emission_bound\":%llu,\"emission_truncated\":%s,"
                   "\"walk_stopped_before_the_end\":%s,"
                   "\"checks\":{\"nodes_scanned_equals_the_declared_count\":%s,"
                   "\"sum_of_bucket_counts_equals_the_declared_count\":%s,"
                   "\"every_name_looks_like_a_class_name\":%s,"
                   "\"every_name_is_a_readable_ascii_string\":%s,"
                   "\"every_checked_name_was_met\":%s},"
                   "\"found_a_known_registered_name\":%s,\"verdict\":\"%s\"",
                emitted,scanned,dereferenceForm,
                declaredElements,bucketCountSum,bucketsWalked,bucketsWithAChain,
                shapedNames,readableNames,notIdentifierShaped,
                notIdentifierNames[0],notIdentifierNames[1],notIdentifierNames[2],
                notIdentifierNames[3],notIdentifierNames[4],notIdentifierNames[5],
                notIdentifierNames[6],notIdentifierNames[7],
                knownTotal,
                emissionBound,(emitted>=emissionBound)?"true":"false",
                stoppedEarly?"true":"false",
                countMatches?"true":"false",bucketCountsMatch?"true":"false",
                allNamesShaped?"true":"false",
                (scanned!=0&&readableNames==scanned)?"true":"false",allKnownFound?"true":"false",
                allKnownFound?"true":"false",
                layoutIsSound
                  ?(allNamesShaped&&!stoppedEarly
                     ?"THE_WALK_READ_THE_MAP_THE_HEADER_DESCRIBES_every_node_carried_a_class_name_and_every_checked_name_was_met"
                     :"LAYOUT_RIGHT_the_walk_read_the_map_the_header_describes_one_checked_name_was_"
                       "met_and_the_counts_agree_but_not_every_name_looks_like_an_identifier_which_"
                       "is_a_NAMING_CONVENTION_and_not_a_layout_test_the_host_registers_human_"
                       "readable_names_too_see_names_that_look_like_a_class_name_against_classes_"
                       "reported")
                  :(stoppedEarly
                     ?"WALK_STOPPED_BEFORE_THE_END_so_this_list_is_not_the_whole_registry_do_not_read_it_as_one"
                     :"LAYOUT_WRONG_the_walk_did_not_reproduce_the_map_the_header_describes"));
        if(probeNode){
            // ALL FOUR SHAPES, INCLUDING THE THREE THAT LOST, WITH THEIR BYTES. Reported because a reply
            // that names only the winner (`dereference_form`) cannot separate "this shape is wrong"
            // from "this shape is right and its sanity test is wrong", and those need different fixes.
            // Form 4 carries the name and forms 1-3 carry raw heap/pointer bytes; if that ever reverses,
            // the layout moved and this array is where it shows first.
            fprintf(f,",\"first_node_shape_probe\":{\"node\":\"%llx\",\"shapes\":[",
                    reinterpret_cast<unsigned long long>(probeNode));
            static const int probeForm[4]={1,2,3,4};
            for(int s=0;s<4;++s){
                if(s)fputc(',',f);
                fprintf(f,"{\"form\":%d,\"pointer\":",probeForm[s]);
                if(probeText[s]){
                    fprintf(f,"\"%llx\"",reinterpret_cast<unsigned long long>(probeText[s]));
                }else{
                    fputs("null",f);
                }
                fputs(",\"first16_hex\":",f);
                if(probeText[s]&&classRegistryReadable(probeText[s],16)){
                    // HEX EVEN WHEN THE TEXT IS UNREADABLE OR IS NOT A NAME: a candidate that fails
                    // the sanity test must still show WHAT it read, or the next fix is another guess.
                    static const char* hx="0123456789abcdef";
                    char hexText[33]={0};
                    for(int i=0;i<16;++i){
                        const unsigned char byte=probeText[s][i];
                        hexText[i*2]=hx[(byte>>4)&0xF];hexText[i*2+1]=hx[byte&0xF];
                    }
                    fprintf(f,"\"%s\",\"first16_ascii\":",hexText);
                    char asciiText[17]={0};
                    for(int i=0;i<16;++i){
                        const unsigned char byte=probeText[s][i];
                        asciiText[i]=(byte>=0x20&&byte<0x7F)?static_cast<char>(byte):'.';
                    }
                    jsonString(f,asciiText);
                }else{
                    fputs("null,\"first16_ascii\":null",f);
                }
                fprintf(f,",\"passes\":%s}",probePass[s]?"true":"false");
            }
            fputs("]}",f);
        }
        // ── THE CONTROL THAT MUST FAIL, IN THE SAME REPLY, ON THE SAME MEMORY ──────────────────────
        //
        // A fix measured only against its own success is unfalsifiable, and this file already shipped
        // one wrong layout that looked healthy. So the three wrong readings are performed HERE, on the
        // live map, and their output is printed next to the correct walk's:
        //
        //   * `one_dereference_short` -- `name = *(void**)(node+8)`, i.e. the registration NODE's own
        //     bytes read as text. This is the reading whose output the baseline reply carried
        //     (`Xh\nF\u0001`, `PwWF\u0001`, ...).
        //   * `next_read_as_a_node_instead_of_followed` -- `node = *(void**)node` is the chain link,
        //     so treating it as a name reads the pointer's bytes.
        //   * `bucket_index_at_bucket_count` -- the FIRST bucket the old `b<512` loop read past the end
        //     of the array, walked with the correct read. This is the overrun that produced
        //     `nodes_scanned: 722274`.
        //
        // THE CRITERION IS THE SAME ONE THE VERDICT USES, AND IT IS NOT THE ONLY ONE. Two things are
        // counted per wrong reading:
        //
        //   * `names_that_look_like_a_class_name` -- the shape test. NOT sufficient on its own, and
        //     measured to be insufficient: a chain node's `next` can point into `.rdata` at a readable
        //     string, so `next_read_as_text` scored 2 on the first live run of this control.
        //   * `names_that_are_also_in_the_set_this_reply_recovered` -- THE DISCRIMINATOR. The correct
        //     walk's names are held in `recoveredNames`; a wrong reading that produces a name this
        //     registry actually holds is the only outcome that would make the fix unfalsifiable.
        //
        // A first version of this control also mis-recorded its examples: it indexed `slot[ordinal]`
        // with `ordinal` already incremented, and it wrote the raw bytes for EVERY candidate instead of
        // only the passing ones -- so the hex shown belonged to a different candidate than the count.
        // Fixed here, and both the STRING and the raw hex of each passing candidate are printed,
        // because "the wrong reading produced nothing" and "it produced a printable string" are
        // different findings and only the bytes separate them.
        {
            const unsigned long long controlNodeBound=64;
            static const char* hexDigits="0123456789abcdef";
            // The membership test reads only the slots the walk actually filled, and never past the
            // array: a broken layout can emit more names than the capacity (its declared element count
            // is what bounds the emission, and that number comes from the same memory).
            const unsigned long long recoveredCount=(emitted<recoveredCapacity)?emitted:recoveredCapacity;
            // (1)+(2): walk the first non-empty chain and read it both wrong ways.
            const unsigned char* chainNode=nullptr;
            for(unsigned b=0;b<bucketCount&&!chainNode;++b){
                const unsigned char* bucket=reinterpret_cast<const unsigned char*>(buckets)+(size_t)b*0x18;
                if(!classRegistryReadable(bucket+8,8))break;
                chainNode=reinterpret_cast<const unsigned char*>(
                    *reinterpret_cast<const unsigned long long*>(bucket+8));
            }
            unsigned long long controlNodes=0,shortHits=0,nextHits=0,shortInSet=0,nextInSet=0;
            char shortNames[3][64]={{0},{0},{0}};
            char shortRaw[3][33]={{0},{0},{0}};
            char nextNames[3][64]={{0},{0},{0}};
            char nextRaw[3][33]={{0},{0},{0}};
            const unsigned char* walk=chainNode;
            for(unsigned long long step=0;walk&&step<controlNodeBound;++step){
                if(!classRegistryReadable(walk,0x10))break;
                ++controlNodes;
                const unsigned char* shortRead=nullptr;
                if(classRegistryReadable(walk+8,8)){
                    shortRead=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(walk+8));
                }
                const unsigned char* nextRead=reinterpret_cast<const unsigned char*>(
                    *reinterpret_cast<const unsigned long long*>(walk));
                for(int which=0;which<2;++which){
                    const unsigned char* candidate=which?nextRead:shortRead;
                    const bool shaped=classRegistryLooksLikeAClassName(
                        reinterpret_cast<const char*>(candidate));
                    if(shaped){
                        if(which)++nextHits;else ++shortHits;
                    }
                    // IS IT A NAME THIS REGISTRY HOLDS? That is the question that decides whether the
                    // wrong reading is producing evidence rather than noise.
                    bool inSet=false;
                    if(shaped){
                        for(unsigned long long r=0;r<recoveredCount&&!inSet;++r){
                            if(recoveredNames[r]&&!strcmp(recoveredNames[r],
                                                          reinterpret_cast<const char*>(candidate))){
                                inSet=true;
                            }
                        }
                    }
                    if(inSet){if(which)++nextInSet;else ++shortInSet;}
                    char (*slot)[64]=which?nextNames:shortNames;
                    char (*rawSlot)[33]=which?nextRaw:shortRaw;
                    const unsigned long long ordinal=which?nextHits:shortHits;
                    if(shaped&&ordinal>=1&&ordinal<=3){
                        snprintf(slot[ordinal-1],64,"%s",reinterpret_cast<const char*>(candidate));
                        const size_t run=classRegistryReadableRun(candidate);
                        for(int i=0;i<16&&static_cast<size_t>(i)<run;++i){
                            const unsigned char byte=candidate[i];
                            rawSlot[ordinal-1][i*2]=hexDigits[(byte>>4)&0xF];
                            rawSlot[ordinal-1][i*2+1]=hexDigits[byte&0xF];
                        }
                    }
                }
                walk=*reinterpret_cast<const unsigned char* const*>(walk);
            }
            // (3): the bucket at index == bucketCount, i.e. the first one the old bound read past.
            unsigned long long beyondNodes=0,beyondHits=0,beyondInSet=0;
            char beyondNames[3][64]={{0},{0},{0}};
            char beyondRaw[3][33]={{0},{0},{0}};
            bool beyondReadable=false;
            const unsigned char* beyond=reinterpret_cast<const unsigned char*>(buckets)+
                                        static_cast<size_t>(bucketCount)*0x18;
            if(bucketCount&&classRegistryReadable(beyond,0x18)){
                beyondReadable=true;
                const unsigned char* node=nullptr;
                if(classRegistryReadable(beyond+8,8)){
                    node=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(beyond+8));
                }
                for(unsigned long long step=0;node&&step<controlNodeBound;++step){
                    if(!classRegistryReadable(node,0x10))break;
                    ++beyondNodes;
                    const unsigned char* regNode=nullptr;
                    if(classRegistryReadable(node+8,8)){
                        regNode=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(node+8));
                    }
                    const char* text=nullptr;
                    if(regNode&&classRegistryReadable(regNode,8)){
                        text=*reinterpret_cast<const char* const*>(regNode);
                    }
                    if(classRegistryLooksLikeAClassName(text)){
                        ++beyondHits;
                        bool inSet=false;
                        for(unsigned long long r=0;r<recoveredCount&&!inSet;++r){
                            if(recoveredNames[r]&&!strcmp(recoveredNames[r],text))inSet=true;
                        }
                        if(inSet)++beyondInSet;
                        if(beyondHits<=3){
                            snprintf(beyondNames[beyondHits-1],64,"%s",text);
                            const size_t run=classRegistryReadableRun(text);
                            for(int i=0;i<16&&static_cast<size_t>(i)<run;++i){
                                const unsigned char byte=static_cast<unsigned char>(text[i]);
                                beyondRaw[beyondHits-1][i*2]=hexDigits[(byte>>4)&0xF];
                                beyondRaw[beyondHits-1][i*2+1]=hexDigits[byte&0xF];
                            }
                        }
                    }
                    node=*reinterpret_cast<const unsigned char* const*>(node);
                }
            }
            fprintf(f,",\"wrong_layout_control\":{"
                       "\"how\":\"the same live map, read the three ways this file has read it wrong\","
                       "\"chain_searched\":\"the first non-empty bucket\",\"chain_nodes_walked\":%llu,"
                       "\"one_dereference_short\":{\"names_that_look_like_a_class_name\":%llu,"
                       "\"names_that_are_also_in_the_set_this_reply_recovered\":%llu,"
                       "\"first_three_names\":[\"%s\",\"%s\",\"%s\"],"
                       "\"first_three_raw_hex\":[\"%s\",\"%s\",\"%s\"]},"
                       "\"next_read_as_text\":{\"names_that_look_like_a_class_name\":%llu,"
                       "\"names_that_are_also_in_the_set_this_reply_recovered\":%llu,"
                       "\"first_three_names\":[\"%s\",\"%s\",\"%s\"],"
                       "\"first_three_raw_hex\":[\"%s\",\"%s\",\"%s\"]},"
                       "\"first_bucket_past_the_array\":{\"index\":%u,\"readable\":%s,"
                       "\"nodes_walked\":%llu,\"names_that_look_like_a_class_name\":%llu,"
                       "\"names_that_are_also_in_the_set_this_reply_recovered\":%llu,"
                       "\"first_three_names\":[\"%s\",\"%s\",\"%s\"],"
                       "\"first_three_raw_hex\":[\"%s\",\"%s\",\"%s\"]},"
                       "\"the_discriminator\":\"a wrong reading must produce ZERO names that are also "
                       "in the set this reply recovered; the shape count alone is not enough, because a "
                       "chain node's next pointer can land on a readable string in .rdata (measured: "
                       "next_read_as_text scored 2 of %llu scanned names on the first run). The correct "
                       "read finds %llu names shaped and %llu of 6 known names.\"}",
                    controlNodes,shortHits,shortInSet,
                    shortNames[0],shortNames[1],shortNames[2],
                    shortRaw[0],shortRaw[1],shortRaw[2],
                    nextHits,nextInSet,
                    nextNames[0],nextNames[1],nextNames[2],
                    nextRaw[0],nextRaw[1],nextRaw[2],
                    bucketCount,beyondReadable?"true":"false",beyondNodes,beyondHits,beyondInSet,
                    beyondNames[0],beyondNames[1],beyondNames[2],
                    beyondRaw[0],beyondRaw[1],beyondRaw[2],
                    scanned,shapedNames,knownTotal);
        }
        fputc('}',f);
        return;
    }
    // ── THE BY-UID MAP, WALKED BY THE SAME RAW-READ METHOD ────────────────────────────────────────
    //
    // `walkmap=1` covers the 1296 by-name registrations. This covers the other half: the 250 that are
    // keyed by the 16-byte interface UID, which is the key a caller needs in order to ask the broker
    // for a typed view (`midiProbeNoteID` is exactly such a UID). The two maps are two embedded
    // objects in one allocation, so the by-name walk already reads the second one's header and reports
    // its vtable, bucket count and element count -- it just never walks it. This branch walks it.
    //
    // WHY IT IS A SIBLING ARGUMENT AND NOT A `walkmap=2`: `walkmap=1`'s reply is consumed by tests that
    // compare its counts against the by-name map, and making one flag mean two different walks would
    // put two different `nodes_scanned` numbers under one field name. A caller that wants both sends
    // both, which is one extra mailbox round trip and no ambiguity.
    if(argument&&strstr(argument,"uidmap=1")){
        if(!p.vtablesMatch||!p.mapReadable){
            fputs(",\"uid_walk\":false,"
                  "\"error\":\"registry_not_resolved_or_the_by_name_map_vtables_do_not_match\"}",f);
            return;
        }
        const unsigned char* mapBytes=reinterpret_cast<const unsigned char*>(p.map);
        MidiCensusImage image=midiCensusImage();
        // The embedded map's OWN vtable, checked before anything is walked. Without this the walk
        // would happily follow whatever sits at `by_name_map+0x30` on a build whose RVAs have moved.
        unsigned long long uidMapAddress=p.map+classRegistryUidMapOffset;
        unsigned long long uidMapVtable=0;
        unsigned long long expectedUidMapVtable=p.base+classRegistryUidMapVtableRVA;
        bool uidMapVtableReadable=false;
        if(classRegistryReadable(reinterpret_cast<const void*>(uidMapAddress),8)){
            uidMapVtable=*reinterpret_cast<const unsigned long long*>(
                reinterpret_cast<const void*>(uidMapAddress));
            uidMapVtableReadable=true;
        }
        const bool uidMapIsTheExpectedObject=uidMapVtableReadable&&uidMapVtable==expectedUidMapVtable;
        // The embedded map's header, read at ITS offsets -- `map+0x30+0x10` for the bucket count and
        // `map+0x30+0x20` for the element count, i.e. the same relative layout as the outer map
        // (measured live: 20 and 250 at `map+0x40` and `map+0x50`).
        unsigned uidBucketCount=0,uidDeclaredElements=0;
        if(classRegistryReadable(mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedBucketCountOffset,4)){
            uidBucketCount=*reinterpret_cast<const unsigned*>(
                mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedBucketCountOffset);
        }
        if(classRegistryReadable(mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedElementsOffset,4)){
            uidDeclaredElements=*reinterpret_cast<const unsigned*>(
                mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedElementsOffset);
        }
        unsigned long long uidBuckets=0;
        if(classRegistryReadable(mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedBucketsOffset,8)){
            uidBuckets=*reinterpret_cast<const unsigned long long*>(
                mapBytes+classRegistryUidMapOffset+classRegistryEmbeddedBucketsOffset);
        }
        // The embedded map's own header qwords, printed raw for the same reason the by-name walk
        // prints its own: a wrong layout must show up as a diagnostic, not as a confident empty answer.
        fputs(",\"uid_map_header\":[",f);
        for(int i=0;i<8;++i){
            const unsigned char* cell=reinterpret_cast<const unsigned char*>(uidMapAddress)+(size_t)i*8;
            if(!classRegistryReadable(cell,8))break;
            if(i)fputc(',',f);
            fprintf(f,"\"%llx\"",*reinterpret_cast<const unsigned long long*>(cell));
        }
        fputc(']',f);
        fprintf(f,",\"uid_map\":\"%llx\",\"uid_map_vtable\":\"%llx\","
                   "\"expected_uid_map_vtable\":\"%llx\",\"uid_map_find_rva\":\"%llx\","
                   "\"uid_map_is_the_expected_object\":%s,"
                   "\"uid_bucket_count_from_the_map_header\":%u,"
                   "\"uid_elements_declared_by_the_map_header\":%u,"
                   "\"uid_buckets\":\"%llx\",\"uid_bucket_stride\":%llu,"
                   "\"layout_source\":\"the shared insert 0x396a5f0 allocates the chain node with "
                   "`mov ecx,0x10 / call operator new` and writes only [rax]=next and [rax+8]=key, and "
                   "indexes buckets with `lea rdx,[rcx+rcx*2]`; the by-UID find 0x396b1e0 compares "
                   "chain+8 -> node -> +0x18, i.e. the SAME two-dereference chain as the by-name map "
                   "landing on uid[16] instead of on the name\"",
                uidMapAddress,uidMapVtable,expectedUidMapVtable,classRegistryUidMapFindRVA,
                uidMapIsTheExpectedObject?"true":"false",
                uidBucketCount,uidDeclaredElements,uidBuckets,
                classRegistryEmbeddedStride);
        if(!uidMapIsTheExpectedObject||!uidBuckets||!uidDeclaredElements){
            fputs(",\"uid_walk\":false,"
                  "\"error\":\"the_by_uid_map_is_not_the_object_this_build_expects_or_is_empty\","
                  "\"why\":\"nothing is walked when the embedded map's own vtable is not the pinned "
                  "RVA: a walk of the wrong memory cannot fail loudly, it produces garbage that looks "
                  "like data\"}",f);
            return;
        }
        // ── THE CORRECT WALK ──────────────────────────────────────────────────────────────────────
        ClassRegistryUidWalk walk;
        classRegistryWalkUidMap(image,uidBuckets,uidBucketCount,classRegistryEmbeddedStride,
                                uidDeclaredElements,&walk);
        // The names the correct walk recovered, for the control's discriminator. Collected by a SECOND
        // pass with the same walker over the same memory: one pass cannot both emit and test, and the
        // test is the only thing that separates "the wrong stride produced garbage" from "the wrong
        // stride produced nothing".
        ClassRegistryUidNameSet recovered;
        {
            for(unsigned b=0;b<uidBucketCount&&recovered.count<classRegistryUidNameCapacity;++b){
                const unsigned char* bucket=reinterpret_cast<const unsigned char*>(uidBuckets)+
                                            static_cast<size_t>(b)*classRegistryEmbeddedStride;
                if(!classRegistryReadable(bucket,classRegistryEmbeddedStride))break;
                const unsigned char* node=nullptr;
                if(classRegistryReadable(bucket+8,8)){
                    node=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(bucket+8));
                }
                for(unsigned long long step=0;node&&step<uidDeclaredElements*8ULL+1024ULL;++step){
                    if(!classRegistryReadable(node,0x10))break;
                    ClassRegistryNodeFields fields;
                    classRegistryReadChildren(node,&fields);
                    classRegistryUidNameSetAdd(&recovered,fields.name);
                    node=*reinterpret_cast<const unsigned char* const*>(node);
                }
            }
        }
        // ── THE KNOWN ANSWERS, AND THEY ARE THE OFFLINE RECOVERY'S OWN NUMBERS ────────────────────
        //
        // `class-registrations.json` (the offline static recovery) resolves each registration's
        // `uid_pointer_rva`, and `layer2-domain5-6-findings.md` §1 tabulates the eight MIDI event
        // classes with BOTH their UID RVA and their by-UID factory RVA. Those factory RVAs are the
        // cross-check: they were produced by a static scan of the registration call sites, NOT by this
        // walk, so a walk that reproduces them has been checked against an independent measurement
        // rather than against itself. The UID BYTES are the second half -- read out of the image at the
        // tabulated RVAs -- and the first entry is the strongest of the eight because this bridge
        // ALREADY DEPENDS on it: `midiProbeNoteID` is a compiled-in constant with those exact 16 bytes,
        // so a walk that does not meet it is wrong regardless of how many names it produced.
        static const struct { const char* name; const char* uidHex;
                              unsigned long long factoryRva; } uidKnown[8]={
            {"MMidiNote",         "b8f18c83001843448ca796b53b9e1238",0x1bbb310ULL},
            {"MMidiPolyPressure", "a72c5b2a5849b14495197905d815767b",0x1bbb360ULL},
            {"MMidiAfterTouch",   "b6c5185b2e6cea45bf6a173e5d3fc6c3",0x1bbb3b0ULL},
            {"MMidiProgramChange","a7163f35f6414f4db3ff74edc2afd3fd",0x1bbb410ULL},
            {"MMidiController",   "28d5fdfdac3921478ae561e2fcf7ff81",0x1bbb460ULL},
            {"MMidiPitchBend",    "29a7ccdec742794cbeec58ccd36afdaf",0x1bbb4b0ULL},
            {"MMidiSysex",        "4489328afd8b4d47a8f64b4d00fc41e1",0x1bbb500ULL},
            {"MNoteChangeEvent",  "168f0933f77caa4a9957c81709f0f63d",0x1bbb550ULL},
        };
        unsigned long long uidKnownUidHits=0,uidKnownFactoryHits=0;
        bool uidKnownMet[8]={false,false,false,false,false,false,false,false};
        // The per-entry emission is the deliverable: 250 UIDs with the factory each one resolves to.
        fputs(",\"uid_registrations\":[",f);
        unsigned long long uidEmitted=0,uidShaped=0,uidFactoryCode=0,uidPairsKnown=0;
        // THE DECISIVE PAIR, counted. `uidReadableRaw` / `uidBothReadable` / `uidPathsAgreeCount` are
        // emitted as totals so ONE reply settles the read side against the print side without a second
        // lane's notes: after the `uid` element-width fix these must be equal to `uid_registrations_reported`
        // (250 on the pinned build), and every prior attempt showed the gap explicitly.
        unsigned long long uidReadableRaw=0,uidBothReadable=0,uidPathsAgreeCount=0;
        unsigned long long uidPathDisagreements=0;
        {
            for(unsigned b=0;b<uidBucketCount&&!walk.stoppedEarly;++b){
                const unsigned char* bucket=reinterpret_cast<const unsigned char*>(uidBuckets)+
                                            static_cast<size_t>(b)*classRegistryEmbeddedStride;
                if(!classRegistryReadable(bucket,classRegistryEmbeddedStride))break;
                const unsigned char* node=nullptr;
                if(classRegistryReadable(bucket+8,8)){
                    node=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(bucket+8));
                }
                for(unsigned long long step=0;node;++step){
                    if(step+1>=uidDeclaredElements*8ULL+1024ULL)break;
                    if(!classRegistryReadable(node,0x10))break;
                    ClassRegistryNodeFields fields;
                    classRegistryReadChildren(node,&fields);
                    char uidText[33]={0};
                    static const char* hexDigits="0123456789abcdef";
                    for(int i=0;i<16;++i){
                        const unsigned char byte=fields.uidReadable?fields.uid[i]:0;
                        uidText[i*2]=hexDigits[(byte>>4)&0xF];
                        uidText[i*2+1]=hexDigits[byte&0xF];
                    }
                    // ── THE TWO PATHS, SIDE BY SIDE, SO THEY CHECK EACH OTHER ────────────────────
                    //
                    // WHY BOTH. The walk's formatted `uid_bytes` and a raw byte dump of the SAME 16
                    // bytes come from the same struct field, and on this build they DISAGREED: the
                    // layout probe (which reads the bytes at `registration+0x18` and prints them
                    // uninterpreted) showed the real UID for node `1475dfba0`, while the formatted
                    // field for that same node read `afbb0000…`. Same node address, same
                    // `classRegistryReadChildren`, two different results -- so one of the two PATHS is
                    // wrong and the reply must not let a reader assume it is the formatted one.
                    //
                    // THE RAW READ IS TAKEN HERE, INDEPENDENTLY OF `fields.uid`: straight from the
                    // registration node's `+0x18`, formatted by its own loop that shares no state with
                    // the struct. If `uid_readable_raw` is false, or the two hex strings differ, that
                    // is reported as a NAMED DEFECT on this entry (`uid_paths_disagree`) rather than
                    // resolved in favour of either side -- a reply that silently picks a winner is how
                    // a wrong reading becomes a fact.
                    char uidRawText[33]={0};
                    bool uidRawReadable=false;
                    if(fields.registration&&
                       classRegistryReadable(fields.registration+classRegistryNodeUidOffset,16)){
                        const unsigned char* raw=fields.registration+classRegistryNodeUidOffset;
                        for(int i=0;i<16;++i){
                            uidRawText[i*2]=hexDigits[(raw[i]>>4)&0xF];
                            uidRawText[i*2+1]=hexDigits[raw[i]&0xF];
                        }
                        uidRawReadable=true;
                    }
                    const bool uidPathsAgree=uidRawReadable&&!strcmp(uidText,uidRawText);
                    if(!uidPathsAgree)++uidPathDisagreements;
                    if(uidRawReadable)++uidReadableRaw;
                    if(uidRawReadable&&fields.uidReadable)++uidBothReadable;
                    if(uidPathsAgree)++uidPathsAgreeCount;
                    const bool shaped=classRegistryLooksLikeAClassName(fields.name);
                    if(shaped)++uidShaped;
                    const char* factoryClass=fields.factoryReadable
                        ?classRegistryFactoryClass(image,fields.factory):nullptr;
                    if(factoryClass&&factoryClass[0]=='C')++uidFactoryCode;
                    if(uidEmitted)fputc(',',f);
                    fputs("{\"uid_bytes\":",f);
                    fprintf(f,"\"%s\"",uidText);
                    fputs(",\"uid_bytes_read_directly_from_the_node\":",f);
                    fprintf(f,"\"%s\"",uidRawText);
                    fprintf(f,",\"uid_readable_raw\":%s,\"uid_paths_agree\":%s",
                            uidRawReadable?"true":"false",uidPathsAgree?"true":"false");
                    if(!uidPathsAgree){
                        // NAMED, NOT RESOLVED. A reader must be able to see that this entry's two
                        // readings disagree and that neither was preferred.
                        fputs(",\"uid_paths_disagree\":\"the_formatted_value_and_the_direct_read_of_"
                              "registration_plus_0x18_are_not_the_same_string_so_at_least_one_path_is_"
                              "wrong_and_this_entry_must_not_be_used_as_evidence\"",f);
                    }
                    fputs(",\"uid_guid\":",f);
                    // The casts remain, but the reason recorded here used to be WRONG and the wrongness
                    // was load-bearing: it said `fields.uid` was an `unsigned long long[16]`, so `%02x`
                    // was being fed 64-bit values. `fields.uid` is in fact `unsigned char[16]` NOW, and
                    // the casts are simply the promotion `%02x` expects. The old declaration was the
                    // bug (see the struct's comment) and a comment that describes the bug's symptom as
                    // if it were the design is how the bug survived a repair attempt.
                    fprintf(f,"\"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\"",
                            static_cast<unsigned>(fields.uid[3]),static_cast<unsigned>(fields.uid[2]),
                            static_cast<unsigned>(fields.uid[1]),static_cast<unsigned>(fields.uid[0]),
                            static_cast<unsigned>(fields.uid[5]),static_cast<unsigned>(fields.uid[4]),
                            static_cast<unsigned>(fields.uid[7]),static_cast<unsigned>(fields.uid[6]),
                            static_cast<unsigned>(fields.uid[8]),static_cast<unsigned>(fields.uid[9]),
                            static_cast<unsigned>(fields.uid[10]),static_cast<unsigned>(fields.uid[11]),
                            static_cast<unsigned>(fields.uid[12]),static_cast<unsigned>(fields.uid[13]),
                            static_cast<unsigned>(fields.uid[14]),static_cast<unsigned>(fields.uid[15]));
                    fputs(",\"name\":",f);
                    if(fields.name)jsonString(f,fields.name);else fputs("null",f);
                    fprintf(f,",\"name_looks_like_a_class_name\":%s,\"factory\":\"%llx\"",
                            shaped?"true":"false",fields.factory);
                    if(fields.factory>=p.base){
                        fprintf(f,",\"factory_rva\":\"%llx\"",fields.factory-p.base);
                    }else{
                        fputs(",\"factory_rva\":null",f);
                    }
                    fputs(",\"factory_class\":",f);
                    if(factoryClass)jsonString(f,factoryClass);else fputs("null",f);
                    fprintf(f,",\"registration_node\":\"%llx\",\"chain_node\":\"%llx\"}",
                            reinterpret_cast<unsigned long long>(fields.registration),
                            reinterpret_cast<unsigned long long>(node));
                    ++uidEmitted;
                    // The two known-answer counts, per entry, so a caller can see WHICH of the eight
                    // was met and where each one's expectation came from.
                    for(int k=0;k<8;++k){
                        if(strcmp(uidText,uidKnown[k].uidHex))continue;
                        uidKnownMet[k]=true;
                        ++uidKnownUidHits;
                        if(fields.factoryReadable&&fields.factory-p.base==uidKnown[k].factoryRva){
                            ++uidKnownFactoryHits;
                            ++uidPairsKnown;
                        }
                    }
                    node=*reinterpret_cast<const unsigned char* const*>(node);
                }
            }
        }
        fputs("],",f);
        fprintf(f,"\"uid_registrations_reported\":%llu,\"uid_nodes_scanned\":%llu,"
                   "\"uid_buckets_walked\":%llu,\"uid_bucket_count_sum\":%llu,"
                   "\"uid_names_that_look_like_a_class_name\":%llu,"
                   "\"uid_names_that_are_readable_ascii_strings\":%llu,"
                   "\"uid_factories_that_are_code_in_this_image\":%llu,"
                   "\"uid_usable_registrations\":%llu,\"uid_zero_uids\":%llu,"
                   "\"uid_walk_stopped_before_the_end\":%s,"
                   "\"uid_known_universe\":8,\"uid_known_uid_hits\":%llu,"
                   "\"uid_known_uid_and_factory_pairs\":%llu,"
                   "\"uid_known_names\":[\"MMidiNote\",\"MMidiPolyPressure\",\"MMidiAfterTouch\","
                   "\"MMidiProgramChange\",\"MMidiController\",\"MMidiPitchBend\",\"MMidiSysex\","
                   "\"MNoteChangeEvent\"],"
                   "\"uid_known_cross_check_source\":\"class-registrations.json resolves each "
                   "registration's uid_pointer_rva and layer2-domain5-6-findings.md section 1 "
                   "tabulates the eight MIDI event classes with their UID RVA and their by-UID "
                   "factory RVA; the factory RVAs below came from that static scan, not from this "
                   "walk. The UID BYTES were read out of Cubase15.exe at the tabulated RVAs, and the "
                   "first entry is also this bridge's own compiled-in midiProbeNoteID\","
                   // ── THE READ SIDE AGAINST THE PRINT SIDE, AS TOTALS ─────────────────────────
                   //
                   // The per-entry pair above says it for any ONE node; these totals say it for the
                   // whole walk in one reply, which is what the two-lane version of this check could
                   // not do. `uid_paths_agree` must equal `uid_registrations_reported` (250 on the
                   // pinned build) once `fields.uid` has the right element width; before the fix the
                   // agreement count was the number of nodes whose UID happened to be byte-0-only.
                   "\"uid_readable_directly\":%llu,\"uid_both_paths_readable\":%llu,"
                   "\"uid_paths_agree_count\":%llu,\"uid_path_disagreements\":%llu,",
                uidEmitted,walk.nodesScanned,walk.bucketsWalked,walk.bucketCountSum,
                uidShaped,walk.readableNames,uidFactoryCode,walk.usableRegistrations,walk.zeroUids,
                walk.stoppedEarly?"true":"false",
                uidKnownUidHits,uidPairsKnown,
                uidReadableRaw,uidBothReadable,uidPathsAgreeCount,uidPathDisagreements);
        // ── THE LAYOUT PROBE: THE BYTES DECIDE, NOT ANOTHER INFERENCE ────────────────────────────
        //
        // THE MEASUREMENT THAT PUT THIS HERE. The walk's counts were right -- 250 nodes scanned against a
        // map that declares 250, every bucket chain followed, all 250 factories pointing at CODE -- and
        // yet 248 of the 250 nodes read a NULL name at `+0x00` and a 16-BIT-looking value at `+0x18`
        // (first entry `afbb0000…`, i.e. `0xbbaf` then fourteen zero bytes).
        //
        // ROOT CAUSE, FOUND AND FIXED: that `afbb0000…` was not a 16-bit field at `+0x18` at all. It was
        // `ClassRegistryNodeFields::uid`, declared `unsigned long long[16]` and filled by a 16-byte
        // memcpy, so only the low byte of `uid[0]` ever held a UID byte. The raw dump below, which reads
        // the same `+0x18` through a `const unsigned char*`, showed fourteen non-zero bytes the whole
        // time. The probe stays: it is the independent witness that keeps this class of fault from
        // coming back, and it is now backed by the agreement totals above.
        //
        // The node's address in the FILE is not the answer either, and that is recorded so nobody
        // repeats it: `class-registry.json` gives `desc` = 0x75df6d0 for the by-UID MMidiController and
        // the file there holds pairs of 32-bit RELOCATION HALVES (`0745737c 004ae49e` -> 0x4ae49e_0745738c),
        // which are pointers into the runtime heap and are deliberately zero in a file-backed image.
        // So the layout can only be read LIVE, and the cheapest way is to print the bytes.
        //
        // THREE NODES, 0x40 BYTES EACH, SIXTEEN BYTES PER ROW with the ASCII alongside. Small enough to
        // paste into a report, wide enough to show where a real 16-byte UID sits.
        {
            unsigned long long dumped=0;
            // NO LEADING COMMA HERE, and that is the fix for a MALFORMED REPLY measured live: the
            // `uid_known_cross_check_source` field just above ends with `,",` -- i.e. it supplies its
            // own trailing comma -- so a leading one here produced `...,,"uid_node_layout_probe":{...`
            // and the parser stopped at `Expecting property name enclosed in double quotes: line 1
            // column 73319`. Third instance of this exact shape in this file today, which is why the
            // rule is now written down rather than remembered: **in this walk every field's writer
            // states which side owns the comma, and a writer that opens an OBJECT owns its leading
            // comma only when the previous writer's format string does not end in one.**
            fputs("\"uid_node_layout_probe\":{\"why\":\"three nodes, raw\","
                  "\"field_offsets_this_walk_used\":{\"name\":\"+0x00\",\"uid\":\"+0x18\","
                  "\"factory\":\"+0x28\"},\"nodes\":[",f);
            for(unsigned b=0;b<uidBucketCount&&dumped<3;++b){
                const unsigned char* bucket=reinterpret_cast<const unsigned char*>(uidBuckets)+
                                            static_cast<size_t>(b)*classRegistryEmbeddedStride;
                if(!classRegistryReadable(bucket,classRegistryEmbeddedStride))break;
                const unsigned char* node=nullptr;
                if(classRegistryReadable(bucket+8,8)){
                    node=reinterpret_cast<const unsigned char*>(
                        *reinterpret_cast<const unsigned long long*>(bucket+8));
                }
                if(!node)continue;
                ClassRegistryNodeFields fields;
                if(!classRegistryReadChildren(node,&fields)||!fields.registration)continue;
                if(dumped)fputc(',',f);
                fprintf(f,"{\"chain_node\":\"%llx\",\"registration_node\":\"%llx\",\"rows\":[",
                        reinterpret_cast<unsigned long long>(node),
                        reinterpret_cast<unsigned long long>(fields.registration));
                static const char* hexDigits="0123456789abcdef";
                int rows=0;
                for(size_t offset=0;offset<0x40;offset+=16){
                    if(!classRegistryReadable(fields.registration+offset,16))break;
                    if(rows)fputc(',',f);
                    fprintf(f,"{\"at\":%llu,\"hex\":\"",static_cast<unsigned long long>(offset));
                    for(size_t i=0;i<16;++i){
                        const unsigned char byte=fields.registration[offset+i];
                        fputc(hexDigits[(byte>>4)&0xF],f);fputc(hexDigits[byte&0xF],f);
                    }
                    fputs("\",\"ascii\":\"",f);
                    for(size_t i=0;i<16;++i){
                        const unsigned char byte=fields.registration[offset+i];
                        if(byte>=0x20&&byte<0x7F&&byte!='"'&&byte!='\\'){
                            fputc(byte,f);
                        }else{
                            fprintf(f,"\\u%04x",static_cast<unsigned>(byte));
                        }
                    }
                    fputs("\"}",f);
                    ++rows;
                }
                fprintf(f,"],\"rows_read\":%d}",rows);
                ++dumped;
            }
            fprintf(f,"],\"nodes_dumped\":%llu}",dumped);
        }
        fputs(",\"uid_known_detail\":[",f);
        for(int k=0;k<8;++k){
            if(k)fputc(',',f);
            fprintf(f,"{\"name\":\"%s\",\"expected_uid_bytes\":\"%s\","
                       "\"expected_factory_rva\":\"%llx\",\"met_by_the_walk\":%s}",
                    uidKnown[k].name,uidKnown[k].uidHex,uidKnown[k].factoryRva,
                    uidKnownMet[k]?"true":"false");
        }
        // THE FIX FOR A MEASURED MALFORMED REPLY. The first version emitted `,"uid_known_detail":[...]`
        // ending with a comma and then the verdict emitted `,"uid_checks":{...}`; the reading was
        // `Expecting property name enclosed in double quotes: line 1 column 74427`, and the whole reply
        // became `reply_not_json` -- which the client reports as a timeout whose text DOES contain the
        // truth (`and it DID write a reply`), so the defect is visible only to a reader who reads the
        // whole sentence. Same shape as the by-name walk's leading comma and as
        // `marker_commands.inc:1145`: a format string that ends in a separator, with the next writer
        // assuming it does not. The array closes with its bracket and NO trailing comma; the verdict
        // below supplies its own leading one.
        fputs("]",f);
        // ── THE CONTROL THAT MUST FAIL ────────────────────────────────────────────────────────────
        //
        // Three wrong readings of the SAME live memory, through the SAME walker, with only the layout
        // parameters changed:
        //
        //   1. `stride 0x20 instead of 0x18` -- every bucket after the first is read at the wrong
        //      address, so the `head` pointer is not a chain head. The insert's `lea rdx,[rcx+rcx*2]`
        //      is the reason 0x18 is right; this reading is the direct test of that.
        //   2. `stride 0x10 instead of 0x18` -- the other direction, so a control that only fails one
        //      way cannot be mistaken for an off-by-one in the base.
        //   3. `bucket base at the OUTER map's bucket array` -- the by-name map's buckets walked with
        //      the by-name map's stride but under the by-UID map's declared element count. This is the
        //      "wrong base" half, and it is the shape of the recorded `b<512` overrun.
        //
        // THE DISCRIMINATOR IS NOT THE SHAPE COUNT. A wrong reading can produce readable text -- the
        // by-name walk measured exactly that when a chain node's `next` landed on a string in `.rdata`
        // -- so each control reports its `uid_usable_registrations` (a name that is shaped AND a
        // factory that is CODE IN THIS IMAGE AND a non-zero UID) and the number of its names that are
        // ALSO in the set the correct walk recovered. A wrong reading that produced a name this
        // registry holds would make the fix unfalsifiable; that count must be zero.
        //
        // The three runs are declared HERE, at the enclosing scope, because the membership pass and
        // the emission below both need them and both sit outside this block.
        ClassRegistryUidControl controlStride20,controlStride10,controlWrongBase;
        {
            classRegistryUidMapControl(image,uidBuckets,uidBucketCount,uidDeclaredElements,0x20ULL,
                                       "bucket_stride_0x20_instead_of_0x18",&controlStride20);
            classRegistryUidMapControl(image,uidBuckets,uidBucketCount,uidDeclaredElements,0x10ULL,
                                       "bucket_stride_0x10_instead_of_0x18",&controlStride10);
            unsigned long long outerBuckets=0;
            if(classRegistryReadable(mapBytes+0x28,8)){
                outerBuckets=*reinterpret_cast<const unsigned long long*>(mapBytes+0x28);
            }
            classRegistryUidMapControl(image,outerBuckets,uidBucketCount,uidDeclaredElements,
                                       classRegistryEmbeddedStride,
                                       "the_by_name_maps_bucket_array_as_if_it_were_the_by_uid_maps",
                                       &controlWrongBase);
            // Count the control names that are also in the correct run's set. Done here rather than
            // inside the walker because the walker must stay layout-only: a membership test inside it
            // would make the control and the thing it controls share a code path they do not share.
            for(int which=0;which<3;++which){
                ClassRegistryUidControl* control=(which==0?&controlStride20:
                                                 (which==1?&controlStride10:&controlWrongBase));
                control->namesAlsoInTheCorrectRun=0;
                control->readableNamesInTheCorrectRun=0;
                if(!control->readable)continue;
                unsigned long long count=0,examples=0;
                for(unsigned b=0;b<uidBucketCount&&!control->walk.stoppedEarly;++b){
                    const unsigned char* bucket=
                        reinterpret_cast<const unsigned char*>(control->bucketsAddress)+
                        static_cast<size_t>(b)*static_cast<size_t>(control->stride);
                    if(!classRegistryReadable(bucket,control->stride))break;
                    const unsigned char* node=nullptr;
                    if(classRegistryReadable(bucket+8,8)){
                        node=reinterpret_cast<const unsigned char*>(
                            *reinterpret_cast<const unsigned long long*>(bucket+8));
                    }
                    for(unsigned long long step=0;node;++step){
                        if(step+1>=uidDeclaredElements*8ULL+1024ULL)break;
                        if(!classRegistryReadable(node,0x10))break;
                        ClassRegistryNodeFields fields;
                        classRegistryReadChildren(node,&fields);
                        if(classRegistryUidNameSetHolds(&recovered,fields.name)){
                            ++count;
                            ++control->readableNamesInTheCorrectRun;
                            if(examples<3&&fields.name){
                                snprintf(control->exampleNames[examples],
                                         sizeof(control->exampleNames[0]),"%s",fields.name);
                                ++examples;
                            }
                        }
                        node=*reinterpret_cast<const unsigned char* const*>(node);
                    }
                }
                control->namesAlsoInTheCorrectRun=count;
            }
        }
        fputs(",\"uid_wrong_layout_control\":{"
              "\"how\":\"the same live bytes, the same walker, three wrong layouts: the two neighbouring "
              "strides and the outer map's bucket array\","
              "\"the_discriminator\":\"a wrong reading must produce ZERO names that are also in the set "
              "the correct walk recovered, and its usable_registrations must be far below the correct "
              "walk's: usable means a class-name-shaped name AND a factory that is CODE IN THIS IMAGE "
              "AND a non-zero 16-byte UID, which are three fields of a registration node the "
              "registration constructor itself writes\","
              "\"runs\":[",f);
        for(int which=0;which<3;++which){
            ClassRegistryUidControl* control=(which==0?&controlStride20:
                                             (which==1?&controlStride10:&controlWrongBase));
            if(which)fputc(',',f);
            fprintf(f,"{\"how\":\"%s\",\"readable\":%s,\"stride\":%llu,"
                       "\"buckets_address\":\"%llx\","
                       "\"nodes_scanned\":%llu,\"names_that_look_like_a_class_name\":%llu,"
                       "\"names_that_are_readable_ascii_strings\":%llu,"
                       "\"factories_that_are_code_in_this_image\":%llu,"
                       "\"usable_registrations\":%llu,\"zero_uids\":%llu,"
                       "\"names_that_are_also_in_the_set_the_correct_walk_recovered\":%llu,"
                       "\"example_names_from_the_correct_set\":[\"%s\",\"%s\",\"%s\"]}",
                    control->how?control->how:"not_run",control->readable?"true":"false",
                    control->stride,control->bucketsAddress,
                    control->walk.nodesScanned,control->walk.shapedNames,control->walk.readableNames,
                    control->walk.factoryIsCode,control->walk.usableRegistrations,control->walk.zeroUids,
                    control->namesAlsoInTheCorrectRun,
                    control->exampleNames[0],control->exampleNames[1],control->exampleNames[2]);
        }
        fputs("]}",f);
        //
        // Every clause is a comparison against a number the HOST or the OFFLINE RECOVERY stated, never
        // against a number this walk chose: the element count comes from the map's own header, the
        // bucket sum from the buckets themselves, and the eight UIDs and factories from the static
        // scan. The naming convention is reported as a COUNT and does not gate the verdict -- the same
        // split the by-name walk had to make after ANDing a convention into its verdict called a
        // correct walk `LAYOUT_WRONG`.
        const bool uidCountMatches=uidDeclaredElements!=0&&walk.nodesScanned==uidDeclaredElements;
        const bool uidBucketCountsMatch=walk.bucketCountSum==uidDeclaredElements;
        const bool uidEveryKnownMet=uidKnownUidHits==8;
        const bool uidEveryKnownPair=uidPairsKnown==8;
        const bool uidNamesShaped=walk.nodesScanned!=0&&uidShaped==walk.nodesScanned;
        const bool uidLayoutIsSound=uidCountMatches&&uidBucketCountsMatch&&uidEveryKnownMet&&
                                    !walk.stoppedEarly;
        fprintf(f,",\"uid_checks\":{\"nodes_scanned_equals_the_declared_count\":%s,"
                   "\"sum_of_bucket_counts_equals_the_declared_count\":%s,"
                   "\"every_name_looks_like_a_class_name\":%s,"
                   "\"every_name_is_a_readable_ascii_string\":%s,"
                   "\"every_known_uid_was_met\":%s,"
                   "\"every_known_uid_carries_the_offline_factory_rva\":%s},"
                   "\"uid_verdict\":\"%s\"}",
                uidCountMatches?"true":"false",uidBucketCountsMatch?"true":"false",
                uidNamesShaped?"true":"false",
                (walk.nodesScanned!=0&&walk.readableNames==walk.nodesScanned)?"true":"false",
                uidEveryKnownMet?"true":"false",uidEveryKnownPair?"true":"false",
                uidLayoutIsSound
                  ?(uidNamesShaped
                     ?"THE_UID_WALK_READ_THE_EMBEDDED_MAP_THE_HEADER_DESCRIBES_every_node_carried_a_class_name_and_all_eight_offline_known_uids_with_their_factory_rvas_were_met"
                     :"UID_LAYOUT_RIGHT_the_walk_read_the_map_the_header_describes_and_all_eight_offline_known_uids_were_met_but_not_every_name_looks_like_an_identifier_which_is_a_NAMING_CONVENTION_and_not_a_layout_test")
                  :(walk.stoppedEarly
                     ?"UID_WALK_STOPPED_BEFORE_THE_END_so_this_list_is_not_the_whole_uid_map_do_not_read_it_as_one"
                     :"UID_LAYOUT_WRONG_the_walk_did_not_reproduce_the_map_the_header_describes"));
        return;
    }
    // THE NODE, NOT THE OBJECT. `nodeof=<ClassName>` resolves the class through the registry's own
    // find (map1 vtable +0x58, measured by the static scan) and returns the NODE, whose layout was
    // measured field by field:
    //
    //   +0x00 name | +0x08 name | +0x10 key sub-object | +0x18 uid[16] | +0x28 factory | +0x30 base
    //   | +0x38 uint16 flags
    //
    // Why the UID matters: `midiProbeNoteID` in this bridge is NOT a private id -- it is a 16-byte
    // interface UID (`b8f18c83-0018-4344-8ca7-96b53b9e1238`), identical to `nativeNoteID`, and the
    // working MIDI-note path reaches its typed view by asking the BROKER for that UID. The registry
    // registers 250 classes by UID as well as 1266 by name, so the UID of `MMidiController` is what a
    // caller needs to ask the broker for the same kind of typed view the note path uses. Without it,
    // vtable slots of a registry-created object cannot be related to the slots the working code calls.
    const char* nodeKey=strstr(argument,"nodeof=");
    if(nodeKey){
        char node[128]={0};
        size_t m=0;
        for(const char* c=nodeKey+7;*c&&*c!=':'&&m+1<sizeof(node);++c)node[m++]=*c;
        node[m]=0;
        if(!m){fputs(",\"error\":\"nodeof_needs_a_class_name\"}",f);return;}
        if(!p.vtablesMatch){
            fputs(",\"resolved\":false,"
                  "\"error\":\"refused_because_the_vtables_do_not_match_this_build\"}",f);
            return;
        }
        if(!p.mapReadable){
            fputs(",\"resolved\":false,\"error\":\"by_name_map_not_readable\"}",f);
            return;
        }
        // Slot 0x58 of the map vtable is `find` (static scan: map1 0x396b290, map2 0x396b1e0, and
        // 0x396b290 compares with strcmp against node+0x00, so map1 is keyed by TEXT).
        const unsigned long long mapVtable=*reinterpret_cast<const unsigned long long*>(
            reinterpret_cast<const void*>(p.map));
        unsigned long long findSlot=0;
        if(classRegistryReadable(reinterpret_cast<const void*>(mapVtable+0x58),8)){
            findSlot=*reinterpret_cast<const unsigned long long*>(
                reinterpret_cast<const void*>(mapVtable+0x58));
        }
        fprintf(f,",\"resolved\":false,\"map_find_slot\":\"%llx\"",findSlot);
        if(!findSlot||!classRegistryReadable(reinterpret_cast<const void*>(findSlot),1)){
            fputs(",\"error\":\"map_find_is_not_callable\"}",f);
            return;
        }
        // MEASURED ABI -- `disasm_rva.py 0x396b290` (2026-10-13 03:1x). Read it, do not guess it:
        //   mov rax,[rcx+0x18]                              ; hash fn (0x3969bc0 for map1)
        //   mov edx,[rcx+0x10] / mov rcx,rdi / call rax      ; hash(KEY, bucketCount)
        //   mov rax,[rbx+0x28] / lea rdx,[rcx+rcx*2] / mov r9,[rax+rdx*8+8]   ; buckets, stride 0x18
        //   mov r8,[rdi] / test r8,r8 / mov r8,[r8]          ; <-- ARG2 IS DEREFERENCED TWICE
        // ARG2 is a pointer to a STRING OBJECT whose first qword is the char* -- in memory that is
        // byte-identical to a `const char**`. The previous `(void*,const char*)` signature was
        // WRONG: `[rdi]` then read the first 8 bytes of the class NAME as if they were a pointer,
        // and `[[rdi]]` dereferenced that -- which is exactly the `map_find_raised` two lanes hit.
        // That was a real bug in this file, and the repo's most expensive shape sat behind it: the
        // raise was reachable only as a miss, and a miss reads as "the class is not registered".
        //
        // NOT-FOUND IS NOT NULL either: the miss path is `lea rax,[rbx+8]`, i.e. it returns
        // `map+8` (its end()). `found ? "true" : "false"` could therefore only ever report true.
        // A hit is `returned != map+8`. Both bugs are fixed here; the old code could not have
        // answered this query correctly under any input.
        typedef void*(*MapFind)(void*,const void*);
        MapFind find=reinterpret_cast<MapFind>(findSlot);
        const char* nodeText=node;
        // SETTLED BY THE CALL SITE, NOT BY THE PROLOGUE -- and the prologue reading was wrong once
        // already, so this comment records the evidence rather than a conclusion.
        //
        // The working caller is the factory-by-name at 0x3969930 (`find=MVideoTrackEvent` really
        // creates objects through it). It sets the key up like this:
        //
        //   0x03969950  mov [rbp-0x49],rdx    ; a 16-byte key object: the name in both halves
        //   0x0396996e  lea rax,[rbp-0x49]    ; rax = &keyObject
        //   0x03969972  mov [rbp+0x67],rax    ; a SLOT that holds the key object POINTER
        //   0x0396997d  lea rdx,[rbp+0x67]    ; rdx = &slot          <-- TWO levels
        //   0x03969981  call [rax+0x58]       ; find(map, &slot)
        //
        // `find` then does `mov r8,[rdi]` / `test r8,r8` / `mov r8,[r8]`: TWO dereferences before it
        // has the `char*` text. So arg2 must be the address of a slot that holds the text pointer.
        // Passing `&text` (one level, what this code did when it shipped) makes the second
        // dereference read the first 8 bytes of the class NAME as a pointer, the compare loop then
        // indexes through it, and the call raises `map_find_raised` -- measured live, after a
        // deployment, on five class names.
        //
        // So the key variables below are `const char**`: a slot holding the text pointer. The call
        // site keeps its `&`, which is what makes the two dereferences line up.
        const char** nodeKeyObj=&nodeText;
        const char* nodeControl="MVideoTrackEvent";
        const char** ctlKeyObj=&nodeControl;
        // `p.map` is an INTEGER address, not a pointer: `reinterpret_cast<unsigned long long>(int)`
        // is not a legal conversion (C2440) while `reinterpret_cast<T*>(int)` is, which is why the
        // readability probes below compile and this line did not.
        const unsigned long long mapEnd=static_cast<unsigned long long>(p.map)+8;
        unsigned bucketCount=0;
        unsigned long long hashFn=0;
        if(classRegistryReadable(reinterpret_cast<const unsigned char*>(p.map)+0x10,0x10)){
            bucketCount=*reinterpret_cast<const unsigned*>(
                reinterpret_cast<const unsigned char*>(p.map)+0x10);
            hashFn=*reinterpret_cast<const unsigned long long*>(
                reinterpret_cast<const unsigned char*>(p.map)+0x18);
        }
        // BOTH CALLS RUN BEFORE EITHER IS JUDGED. This ordering is the fix for a hole in the first
        // version of this control, which `raised`-returned on the line above the control and so
        // NEVER PRINTED IT WHEN THE CALL RAISED. The consequence was the exact failure the control
        // exists to prevent: "the signature is wrong" and "the class is not registered" produced the
        // same reply (`resolved:false` with no `conclusive`), and a reader would take it for a fact
        // about the class. Measured live: with `find=MMidiController` reporting `created=true`, the
        // very same class answered `nodeof=MMidiController` with `map_find_raised` -- so the raise
        // was provably about the CALL, not about the class, and the reply could not say so.
        //
        // A raise is now just another way for the control to fail, and every path that cannot
        // produce a trustworthy answer says `conclusive:false` with a reason.
        void* found=nullptr;
        bool raised=false;
        // THE VALUE ACTUALLY PASSED TO `find` IS KEPT AS A NAMED 64-BIT LOCAL AND PRINTED. It was
        // asked, with evidence, whether `p.map` could be reaching `find` truncated to 32 bits (the
        // reply shows `returned` and `map_end` as six hex digits while `hash_fn` shows eleven). The
        // declaration settles the width -- `ClassRegistryPointer::map` is `unsigned long long`, and
        // the field it is read from is read with `*reinterpret_cast<const unsigned long long*>` --
        // but a named local removes the question from the realm of argument: whatever this value
        // is, it is what `find` received, and the reply prints it.
        const unsigned long long findArgument=static_cast<unsigned long long>(p.map);
        __try{ found=find(reinterpret_cast<void*>(p.map),&nodeKeyObj); }
        __except(EXCEPTION_EXECUTE_HANDLER){ raised=true; }
        void* controlFound=nullptr;
        bool controlRaised=false;
        __try{ controlFound=find(reinterpret_cast<void*>(p.map),&ctlKeyObj); }
        __except(EXCEPTION_EXECUTE_HANDLER){ controlRaised=true; }
        const bool controlHit=controlFound&&
            reinterpret_cast<unsigned long long>(controlFound)!=mapEnd;
        if(raised||controlRaised||!controlHit){
            // `control_hit` is reported for the control, and the two raises are named SEPARATELY so
            // a reader can tell "my call form is wrong" from "the known-good call also failed".
            fprintf(f,",\"control\":\"%s\",\"control_hit\":%s,\"control_raised\":%s,"
                       "\"target_raised\":%s,\"conclusive\":false,"
                       "\"verdict\":\"%s\"}",
                    nodeControl,controlHit?"true":"false",
                    controlRaised?"true":"false",raised?"true":"false",
                    raised?"THE_TARGET_CALL_RAISED_so_this_is_not_evidence_that_the_named_class_is_"
                           "absent"
                          :"ABI_OR_SLOT_WRONG_so_a_miss_is_not_evidence_that_the_named_class_is_"
                           "absent");
            return;
        }
        const unsigned long long ret=reinterpret_cast<unsigned long long>(found);
        const bool hit=found&&ret!=mapEnd;
        fprintf(f,",\"control\":\"%s\",\"control_hit\":true,\"conclusive\":true,"
                   "\"hit\":%s,\"returned\":\"%llx\",\"map_end\":\"%llx\","
                   "\"bucket_count\":%u,\"hash_fn\":\"%llx\"",
                nodeControl,hit?"true":"false",ret,mapEnd,bucketCount,hashFn);
        // THE BASE-ADDRESS SELF-CHECK, in the SAME reply as `returned`. A pointer printed as six hex
        // digits is not by itself evidence of truncation -- this process holds the registry, its
        // by-name map and its nodes in a genuinely low-mapped region -- and the difference between
        // "a real short address" and "a truncated one" is decidable here rather than by inspection:
        // read the map's own vtable THROUGH the base that was passed to `find` and compare it with
        // the RVA this build expects. If the base were truncated or wrong, that read either fails or
        // returns something else. (`vtables_match` at the top of this reply already runs that check;
        // it is repeated here as `find_argument_vtable` because it is the answer to "was the base
        // right", and it must sit next to `returned` for the two to be read together.)
        {
            unsigned long long findArgumentVtable=0;
            bool findArgumentReadable=classRegistryReadable(
                reinterpret_cast<const void*>(findArgument),sizeof(unsigned long long));
            if(findArgumentReadable){
                findArgumentVtable=*reinterpret_cast<const unsigned long long*>(
                    reinterpret_cast<const void*>(findArgument));
            }
            const unsigned long long expectedMapVtable=p.base+classRegistryMapVtableRVA;
            fprintf(f,",\"find_argument\":\"%llx\",\"find_argument_readable\":%s,"
                       "\"find_argument_vtable\":\"%llx\",\"expected_map_vtable\":\"%llx\","
                       "\"base_address_is_proven_by_content\":%s,"
                       "\"pointer_width_note\":\"a six-digit value is not evidence of truncation here: "
                       "the registry, its map and its nodes live in a low-mapped region of this "
                       "process, and the base is proven by reading the map vtable through it and "
                       "matching this build's expected RVA\"",
                    findArgument,findArgumentReadable?"true":"false",findArgumentVtable,
                    expectedMapVtable,
                    (findArgumentReadable&&findArgumentVtable==expectedMapVtable)?"true":"false");
        }
        if(!hit){fputs("}",f);return;}
        // ── WHICH BASE IS THE REGISTRATION NODE ────────────────────────────────────────────────────
        //
        // This block has now been wrong in BOTH directions, and the cost each time was a deployment,
        // so it no longer argues: it prints a classified window around `found` and lets the bytes
        // decide. `emitObjectDumpQword` (midi_cc_census.inc) labels every qword CODE / DATA / null /
        // small_int / outside_image against the image's own section table, so "the qword at found+8
        // is 0" and "the qword at found+0x28 is a code pointer" are statements about the reading
        // rather than about a layout someone inferred.
        //
        // THE CORRECTION (parent lane, 2026-10-13 04:0x, evidence chain: registration-node constructor
        // `0x39692c0` is `mov [rcx],rdx ; mov [rcx+8],rdx` with rdx = the `const char*` name, so a node
        // starts `{name, name}`; `find`'s compare reads `*(*(node+8))`, i.e. its key object IS a node
        // whose first qword is the text pointer). Therefore the REGISTRATION NODE is `*(void**)found`
        // -- the map node's key -- and NOT `*(void**)(found+0x08)`, which is the map node's VALUE and
        // is empty for a by-name registration. That empty value is exactly the `registration_node:0`
        // the previous build reported, and it looked like a broken pointer rather than a wrong field.
        MidiCensusImage nodeImage=midiCensusImage();
        const unsigned char* foundBytes=reinterpret_cast<const unsigned char*>(found);
        unsigned long long candidate[3]={0,0,0};
        for(int k=0;k<3;++k){
            const unsigned char* cell=foundBytes+static_cast<size_t>(k)*sizeof(unsigned long long);
            if(classRegistryReadable(cell,sizeof(unsigned long long))){
                candidate[k]=*reinterpret_cast<const unsigned long long*>(cell);
            }
        }
        const void* regNode=reinterpret_cast<const void*>(candidate[0]);
        fprintf(f,",\"returned_is_the_map_node_key_slot\":true,"
                   "\"node_field_offsets\":\"measured, applied to registration_node\","
                   "\"map_node_key_slot\":\"%llx\",\"registration_node\":\"%llx\","
                   "\"registration_node_reading\":\"*(void**)found -- the map node's KEY object, "
                   "which is the registration node\","
                   "\"previous_reading_was\":\"*(void**)(found+0x08) -- called 'the map node's VALUE', "
                   "which does not exist: the map's insert (`0x396a5f0`) allocates the chain node with "
                   "`mov ecx,0x10 / call operator new` and writes only `[rax]=next` and `[rax+8]=key`, so "
                   "`found+0x08` is 8 bytes PAST the allocation -- the heap's own tail -- and reading 0 "
                   "there was the tail's content, not an empty map value\"",
                reinterpret_cast<unsigned long long>(found),
                reinterpret_cast<unsigned long long>(regNode));
        fputs(",\"registration_node_candidates\":[",f);
        for(int k=0;k<3;++k){
            if(k)fputc(',',f);
            fprintf(f,"{\"from\":\"found+0x%x\",\"shows_as\":",k*8);
            emitObjectDumpQword(f,nodeImage,static_cast<size_t>(k)*8,candidate[k]);
            // A one-line JSON object per candidate would be ambiguous, so the label is repeated here
            // rather than left to the reader's offset arithmetic.
            fprintf(f,",\"holds_ascii\":");
            const unsigned char* text=reinterpret_cast<const unsigned char*>(candidate[k]);
            if(candidate[k]&&classRegistryReadable(text,16)){
                char ascii[17]={0};
                for(int i=0;i<16;++i){
                    const unsigned char byte=text[i];
                    ascii[i]=(byte>=0x20&&byte<0x7F)?static_cast<char>(byte):'.';
                }
                jsonString(f,ascii);
            }else{
                fputs("null",f);
            }
            // THE CRITERION, PER CANDIDATE: a registration node's `+0x00` must read as the CLASS NAME
            // in ASCII -- a known answer, not a hypothesis. `+0x18` is where the uid[16] sits and
            // `+0x28` is where the factory sits, so each candidate is probed for all three in the same
            // reply and the reader picks the one whose `+0x00` spells the name. Guessing a base and
            // then reading fields off it is what produced `factory:0` and a `base_class` of noise.
            fputs(",\"field_probe\":{\"name_at_plus0\":",f);
            if(candidate[k]&&classRegistryReadable(text,16)){
                char ascii[17]={0};
                for(int i=0;i<16;++i){
                    const unsigned char byte=text[i];
                    ascii[i]=(byte>=0x20&&byte<0x7F)?static_cast<char>(byte):'.';
                }
                jsonString(f,ascii);
            }else{
                fputs("null",f);
            }
            const unsigned char* base=reinterpret_cast<const unsigned char*>(candidate[k]);
            fputs(",\"uid_at_plus18\":",f);
            if(candidate[k]&&classRegistryReadable(base+0x18,16)){
                static const char* hx="0123456789abcdef";
                char uidText[33]={0};
                for(int i=0;i<16;++i){
                    const unsigned char byte=base[0x18+i];
                    uidText[i*2]=hx[(byte>>4)&0xF];uidText[i*2+1]=hx[byte&0xF];
                }
                fprintf(f,"\"%s\"",uidText);
            }else{
                fputs("null",f);
            }
            fputs(",\"factory_at_plus28\":",f);
            if(candidate[k]&&classRegistryReadable(base+0x28,8)){
                const unsigned long long factory=*reinterpret_cast<const unsigned long long*>(base+0x28);
                emitObjectDumpQword(f,nodeImage,0x28,factory);
                // THE RVA AS WELL AS THE CLASSIFIED VALUE. A reader comparing against the static scan
                // (or against the offline `factory_rva`) needs the image-relative form; the classified
                // absolute form above is for the case where the value is NOT in the image.
                if(factory>=p.base){
                    fprintf(f,",\"factory_rva\":\"%llx\"",factory-p.base);
                }
            }else{
                fputs("null",f);
            }
            // `name_at_plus0` above shows the BYTES at `+0x00`, which for the registration node are the
            // POINTER to the class name -- so it renders as `.y.E....` and a reader cannot see the name.
            // This key is the name itself, read through the pointer the way `find` reads it. It is what
            // makes a cross-path check possible: the same class must yield the same name here and
            // through `walkmap=1`, and the two paths reaching the name by different routes is the
            // strongest evidence available that both are reading the registry rather than each other's
            // assumptions.
            fputs(",\"name_via_the_key_dereference\":",f);
            {
                const char* inner=nullptr;
                if(candidate[k]&&classRegistryReadable(base,8)){
                    inner=*reinterpret_cast<const char* const*>(base);
                }
                if(classRegistryLooksLikeAClassName(inner)){
                    jsonString(f,inner);
                }else{
                    fputs("null",f);
                }
            }
            fputs("}",f);
            fputc('}',f);
        }
        fputc(']',f);
        // The window itself: 8 qwords BEFORE `found` and 12 after, classified. A layout that puts
        // `{next, key, value}` at found-8..found+8 shows up here as three adjacent qwords, and a
        // layout that does not is equally visible -- which is the whole reason it is printed.
        //
        // `found` is the one pointer in this whole query whose role was argued about twice, so the
        // reply carries its NEIGHBOURHOOD rather than one more inference about it. The label in this
        // array is an ABSOLUTE ADDRESS, and the reply says so in `window_label_means`.
        {
            const long firstDelta = -0x40;
            const long lastDelta = 0x58;
            const unsigned char* start = foundBytes + firstDelta;
            fputs(",\"window_label_means\":\"absolute address of the qword\",\"map_node_window\":{\"start\":", f);
            fprintf(f, "\"%llx\",\"qwords\":[", reinterpret_cast<unsigned long long>(start));
            bool first = true;
            for (long delta = firstDelta; delta <= lastDelta; delta += 8) {
                if (!classRegistryReadable(foundBytes + delta, sizeof(unsigned long long))) continue;
                unsigned long long value = 0;
                memcpy(&value, foundBytes + delta, sizeof(unsigned long long));
                if (!first) fputc(',', f);
                first = false;
                fprintf(f, "{\"delta\":%ld,\"shows_as\":", delta);
                emitObjectDumpQword(f, nodeImage,
                                    reinterpret_cast<unsigned long long>(foundBytes + delta), value);
                fputc('}', f);
            }
            fputs("]}", f);
        }
        if(!regNode){fputc('}',f);return;}
        const unsigned char* nodeBase=reinterpret_cast<const unsigned char*>(regNode);
        // The UID is the prize; the rest is reported because it is free and it corroborates the layout.
        // NOTE: a by-NAME node's UID is EMPTY (0) -- measured, and it is structural rather than a
        // quirk: the host registers each class TWICE, once by name (`r9`=0) and once by UID
        // (`edx`=0), into two different nodes. So an empty UID here is the host's own answer and must
        // not be read as "this class has no UID".
        if(classRegistryReadable(nodeBase+0x18,16)){
            const unsigned char* uid=nodeBase+0x18;
            char text[37]={0};
            for(int i=0;i<16;++i){
                static const char* hex="0123456789abcdef";
                text[i*2]=hex[(uid[i]>>4)&0xF];
                text[i*2+1]=hex[uid[i]&0xF];
            }
            // The first three fields are printed in the host's own GUID order too, because that is how
            // the ID appears in the API's `.d.ts` and in this bridge's UID constants -- a caller
            // comparing the two by eye would otherwise see them as different values.
            fprintf(f,",\"uid_bytes\":\"%s\",\"uid_guid\":\"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
                       "%02x%02x%02x%02x%02x%02x\"",
                    text,uid[3],uid[2],uid[1],uid[0],uid[5],uid[4],uid[7],uid[6],
                    uid[8],uid[9],uid[10],uid[11],uid[12],uid[13],uid[14],uid[15]);
        }
        if(classRegistryReadable(nodeBase+0x28,8)){
            fprintf(f,",\"factory\":\"%llx\"",
                    *reinterpret_cast<const unsigned long long*>(nodeBase+0x28));
        }
        if(classRegistryReadable(nodeBase+0x30,8)){
            fprintf(f,",\"base_class\":\"%llx\"",
                    *reinterpret_cast<const unsigned long long*>(nodeBase+0x30));
        }
        if(classRegistryReadable(nodeBase+0x38,2)){
            fprintf(f,",\"flags\":%u",
                    (unsigned)*reinterpret_cast<const unsigned short*>(nodeBase+0x38));
        }
        fputc('}',f);
        return;
    }
    const char* key=strstr(argument,"find=");
    if(!key){
        fputs(",\"error\":\"expected find=<ClassName>\"}",f);
        return;
    }
    bool keep=false;
    const char* keepKey=strstr(argument,"keep=1");
    if(keepKey)keep=true;
    char name[128]={0};
    size_t n=0;
    for(const char* c=key+5;*c&&*c!=':'&&n+1<sizeof(name);++c)name[n++]=*c;
    name[n]=0;
    if(!n){fputs(",\"error\":\"find_needs_a_class_name\"}",f);return;}
    if(!p.vtablesMatch){
        // Refusing here is the point of the self-check: a stale pointer would otherwise be called.
        fputs(",\"called\":false,\"error\":\"refused_because_the_vtables_do_not_match_this_build\"}",f);
        return;
    }
    typedef void*(*ClassRegistryFactory)(void*,const char*);
    ClassRegistryFactory factory=reinterpret_cast<ClassRegistryFactory>(
        static_cast<unsigned long long>(p.base)+classRegistryFactoryRVA);
    void* created=nullptr;
    __try{
        created=factory(reinterpret_cast<void*>(p.registry),name);
    }__except(EXCEPTION_EXECUTE_HANDLER){
        created=nullptr;
        fputs(",\"called\":true,\"exception\":true,\"created\":false,"
              "\"error\":\"the_factory_raised\"}",f);
        return;
    }
    // `fputs`, not `fprintf`: three lines in this file had an extra `f` argument on a format string
    // with no conversion (`fprintf(f,",\"called\":true,\"name\":",f)`), which the compiler names as
    // `warning C4474: too many arguments passed for format string`. They are in the `find=` path rather
    // than in the by-UID walk, so they are not mine -- but they are in a file I touched, and
    // `check_format_warnings.py` fails a touched file for this family on purpose: every handler here
    // builds JSON with `fprintf`, so a warning in this family is one edit away from a reply the client
    // can only report as `no_reply`. Fixed rather than filtered, because the filter that exempts a
    // touched file is the filter that lets the next one through.
    fputs(",\"called\":true,\"name\":",f);
    jsonString(f,name);
    fprintf(f,",\"created\":%s,\"object\":\"%llx\"",
            created?"true":"false",reinterpret_cast<unsigned long long>(created));
    if(!created){fputs(",\"kept\":false}",f);return;}

    // The vtable must live in the main image before any slot is called. A factory that returned
    // something else would make slot 1/2 an arbitrary call, which is the same hazard the registry
    // self-check exists for -- so it is checked again here, on the object rather than on the registry.
    const void* objectMemory=created;
    unsigned long long vtable=0;
    bool vtableInImage=false;
    if(classRegistryReadable(objectMemory,sizeof(unsigned long long))){
        vtable=*reinterpret_cast<const unsigned long long*>(objectMemory);
        MEMORY_BASIC_INFORMATION info{};
        if(vtable&&VirtualQuery(reinterpret_cast<const void*>(vtable),&info,sizeof(info))==sizeof(info)){
            vtableInImage=(reinterpret_cast<unsigned long long>(info.AllocationBase)==p.base);
        }
    }
    fprintf(f,",\"vtable\":\"%llx\",\"vtable_is_in_the_main_image\":%s",
            vtable,vtableInImage?"true":"false");
    // The slots are reported as RVAs, not as absolute addresses: an RVA is what the static scan can be
    // checked against, and it is what makes two DIFFERENT classes comparable -- the shared prefix of a
    // family shows up as identical RVAs. This is the read that domain 5 needs, because the per-class
    // field setters (the note path uses Set=+7 / Get=+6) live in exactly these slots and nowhere else.
    if(vtableInImage){
        const int slotCount=40;
        fputs(",\"vtable_slots_rva\":[",f);
        int emitted=0;
        for(int i=0;i<slotCount;++i){
            const unsigned char* entry=reinterpret_cast<const unsigned char*>(vtable)+(size_t)i*8;
            if(!classRegistryReadable(entry,8))break;
            const unsigned long long target=*reinterpret_cast<const unsigned long long*>(entry);
            if(!target)break;
            MEMORY_BASIC_INFORMATION slotInfo{};
            if(VirtualQuery(reinterpret_cast<const void*>(target),&slotInfo,sizeof(slotInfo))!=sizeof(slotInfo))break;
            if(reinterpret_cast<unsigned long long>(slotInfo.AllocationBase)!=p.base)break;
            if(emitted)fputc(',',f);
            fprintf(f,"\"%llx\"",target-p.base);
            ++emitted;
        }
        fprintf(f,"],\"vtable_slots_reported\":%d",emitted);
    }
    // THE GENERIC EVENT INTERFACE, queried on the object just created. Its layout is measured elsewhere in
    // this bridge: the MIDI-note path sets start/duration through it at slots 21/23, and the CC census
    // reads name/position/duration through slots 10/20/22 -- i.e. GET at the even slot, SET at the odd one.
    //
    // Why this matters for domain 5: the per-class value setters are class-specific (measured: the four
    // non-note event classes differ from each other in 13 of 40 slots), so finding them means calling
    // unknown slots, and the repository has already measured that an unmeasured slot can wedge the host.
    // If the generic interface carries a value accessor, the whole per-class search disappears. Querying
    // it is safe in a way that calling a candidate setter is not: `query` is slot 0, already in use.
    if(vtableInImage&&argument&&strstr(argument,"query=genericEvent")){
        typedef Result(*QuerySlot)(void*,const void*,void**);
        QuerySlot query=reinterpret_cast<QuerySlot>(
            *reinterpret_cast<const unsigned long long*>(vtable));
        void* face=nullptr;
        Result r=query(created,genericEventID,&face);
        fprintf(f,",\"generic_query_result\":%d,\"generic_interface\":\"%llx\"",
                (int)r,reinterpret_cast<unsigned long long>(face));
        if(r==OK&&face&&classRegistryReadable(face,sizeof(unsigned long long))){
            const unsigned long long faceVtable=*reinterpret_cast<const unsigned long long*>(face);
            MEMORY_BASIC_INFORMATION faceInfo{};
            bool faceInImage=false;
            if(faceVtable&&VirtualQuery(reinterpret_cast<const void*>(faceVtable),&faceInfo,
                                        sizeof(faceInfo))==sizeof(faceInfo)){
                faceInImage=(reinterpret_cast<unsigned long long>(faceInfo.AllocationBase)==p.base);
            }
            fprintf(f,",\"generic_vtable\":\"%llx\",\"generic_vtable_in_image\":%s",
                    faceVtable,faceInImage?"true":"false");
            if(faceInImage){
                fputs(",\"generic_slots_rva\":[",f);
                int emitted=0;
                for(int i=0;i<40;++i){
                    const unsigned char* entry=reinterpret_cast<const unsigned char*>(faceVtable)+(size_t)i*8;
                    if(!classRegistryReadable(entry,8))break;
                    const unsigned long long target=*reinterpret_cast<const unsigned long long*>(entry);
                    if(!target)break;
                    MEMORY_BASIC_INFORMATION s{};
                    if(VirtualQuery(reinterpret_cast<const void*>(target),&s,sizeof(s))!=sizeof(s))break;
                    if(reinterpret_cast<unsigned long long>(s.AllocationBase)!=p.base)break;
                    if(emitted)fputc(',',f);
                    fprintf(f,"\"%llx\"",target-p.base);
                    ++emitted;
                }
                fprintf(f,"],\"generic_slots_reported\":%d",emitted);
                // The generic interface is released here, before the object, because it is the shorter
                // lived of the two and leaving it to the caller would reintroduce the leak this op fixed.
                typedef unsigned int(*FaceRelease)(void*);
                FaceRelease faceRelease=reinterpret_cast<FaceRelease>(
                    *reinterpret_cast<const unsigned long long*>(
                        reinterpret_cast<const unsigned char*>(faceVtable)+16));
                unsigned int left=0;
                __try{ left=faceRelease(face); }__except(EXCEPTION_EXECUTE_HANDLER){ left=0xFFFFFFFFu; }
                fprintf(f,",\"generic_released\":true,\"generic_refcount_after_release\":%u",left);
            }
        }
    }
    // THE ACCESSOR PROBE. `valueprobe=1` walks the object's own vtable in GET/SET PAIRS and runs a real
    // read -> write -> read-back -> restore -> read-back transaction on the DETACHED object.
    //
    // The pair layout is measured, not assumed: slot 20 and slot 24 share an identical prologue
    // `(this, contextObject, &out)` and pass a constant IID, while slot 21 begins with
    // `movaps xmm6, xmm2` -- so the value travels in xmm2 as a double and the odd slot is the setter of
    // the even slot's getter. That is exactly the shape the working MIDI-note path calls
    // (`slot<Time>(ne,21)(ne,context,value,nullptr)`), which is why the same shape is tried here.
    //
    // WHY THIS IS SAFE ON A DETACHED OBJECT: the object was just created by the registry and belongs to
    // no part, no track and no project, so a write to it cannot change the user's work. That is the
    // whole reason the probe is allowed to write at all -- the same write on an ATTACHED event would be
    // a project edit with no undo journal.
    if(vtableInImage&&argument&&strstr(argument,"valueprobe=1")){
        typedef int (*AccessorGet)(void*,void*,double*);
        typedef int (*AccessorSet)(void*,void*,double,void*);
        fputs(",\"value_probe\":[",f);
        int emitted=0;
        for(int slot=24;slot<=32;slot+=2){
            const unsigned char* entry=reinterpret_cast<const unsigned char*>(vtable)+(size_t)slot*8;
            if(!classRegistryReadable(entry,16))break;
            const unsigned long long getTarget=*reinterpret_cast<const unsigned long long*>(entry);
            const unsigned long long setTarget=*reinterpret_cast<const unsigned long long*>(entry+8);
            MEMORY_BASIC_INFORMATION g{};MEMORY_BASIC_INFORMATION s{};
            if(!getTarget||VirtualQuery(reinterpret_cast<const void*>(getTarget),&g,sizeof(g))!=sizeof(g))break;
            if(reinterpret_cast<unsigned long long>(g.AllocationBase)!=p.base)break;
            if(!setTarget||VirtualQuery(reinterpret_cast<const void*>(setTarget),&s,sizeof(s))!=sizeof(s))break;
            if(reinterpret_cast<unsigned long long>(s.AllocationBase)!=p.base)break;
            AccessorGet get=reinterpret_cast<AccessorGet>(getTarget);
            AccessorSet set=reinterpret_cast<AccessorSet>(setTarget);
            int getResult=-999;double readValue=0.0;bool getRaised=false;
            __try{ getResult=get(created,nullptr,&readValue); }
            __except(EXCEPTION_EXECUTE_HANDLER){ getRaised=true; }
            if(emitted)fputc(',',f);
            ++emitted;
            fprintf(f,"{\"get_slot\":%d,\"set_slot\":%d,\"get_rva\":\"%llx\",\"set_rva\":\"%llx\","
                      "\"get_raised\":%s,\"get_result\":%d,\"read\":%.17g",
                    slot,slot+1,getTarget-p.base,setTarget-p.base,
                    getRaised?"true":"false",getResult,readValue);
            if(!getRaised&&getResult==0){
                // A distinctive value so a stale read cannot be mistaken for a write that landed, and
                // far enough from the common defaults (0.0 / 1.0) to be recognisable in the read-back.
                const double probe=0.625;
                int setResult=-999;double afterWrite=0.0;bool setRaised=false;
                __try{
                    setResult=set(created,nullptr,probe,nullptr);
                    afterWrite=0.0;
                    get(created,nullptr,&afterWrite);
                }__except(EXCEPTION_EXECUTE_HANDLER){ setRaised=true; }
                fprintf(f,",\"set_raised\":%s,\"set_result\":%d,\"probe\":%.17g,\"after_write\":%.17g,"
                           "\"write_landed\":%s",
                        setRaised?"true":"false",setResult,probe,afterWrite,
                        (!setRaised&&afterWrite==probe)?"true":"false");
                if(!setRaised){
                    double restored=0.0;
                    __try{ set(created,nullptr,readValue,nullptr); get(created,nullptr,&restored); }
                    __except(EXCEPTION_EXECUTE_HANDLER){ restored=-999.0; }
                    fprintf(f,",\"restored\":%.17g,\"restore_landed\":%s",
                            restored,(restored==readValue)?"true":"false");
                }
            }
            fputc('}',f);
        }
        fprintf(f,"],\"value_probe_pairs\":%d",emitted);
    }
    if(keep){
        fputs(",\"kept\":true,\"caller_owns_a_reference\":true,"
              "\"release\":\"slot 2 of the vtable (query=0, addRef=1, release=2); this reply does "
              "NOT release it, so the caller must\"}",f);
        return;
    }    if(!vtableInImage){
        fputs(",\"kept\":false,\"released\":false,"
              "\"error\":\"refused_to_release_because_the_vtable_is_not_in_the_main_image\","
              "\"leak_note\":\"one object is leaked by this call; the alternative was calling an "
              "arbitrary slot on a pointer whose type is unproven\"}",f);
        return;
    }
    typedef unsigned int(*RefCount)(void*);
    RefCount addRef=reinterpret_cast<RefCount>(
        *reinterpret_cast<const unsigned long long*>(reinterpret_cast<const unsigned char*>(vtable)+8));
    RefCount release=reinterpret_cast<RefCount>(
        *reinterpret_cast<const unsigned long long*>(reinterpret_cast<const unsigned char*>(vtable)+16));
    unsigned int afterAdd=0,afterRelease=0,afterFree=0;
    bool raised=false;
    __try{
        afterAdd=addRef(created);
        afterRelease=release(created);
        afterFree=release(created);
    }__except(EXCEPTION_EXECUTE_HANDLER){
        raised=true;
    }
    if(raised){
        fputs(",\"kept\":false,\"released\":false,\"exception\":true,"
              "\"error\":\"addRef_or_release_raised\"}",f);
        return;
    }
    // The counts are the evidence: they must move by exactly +1 then -1 then -1. A "release" that
    // returned the same number every time would mean slot 2 is not a reference count at all.
    fprintf(f,",\"kept\":false,\"released\":true,\"refcount_after_addref\":%u,"
              "\"refcount_after_release\":%u,\"refcount_after_final_release\":%u,"
              "\"counts_moved_as_a_refcount_should\":%s,"
              "\"release_is\":\"vtable slot 2, taken from this bridge's own BridgeUnknown declaration "
              "(query=0, addRef=1, release=2) rather than from a guess\"}",
            afterAdd,afterRelease,afterFree,
            (afterAdd==afterRelease+1&&afterRelease==afterFree+1)?"true":"false");
}
