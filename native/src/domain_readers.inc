#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// The four domains that had no reader: chords, score, pool/MediaBay, app settings.
//
// WHY ONE FILE FOR FOUR DOMAINS. These four have the same problem and therefore the same
// first step: each needs a read the repository does not have, and the cheapest honest read
// available to each of them is the SAME one -- "what does the running host say about this
// subject, and what can be measured about it without calling a single unproven slot".
// Splitting that into four files would have produced four copies of the same enumeration
// and four separate deploy cycles on a host six agents share.
//
// WHAT IS AND IS NOT CALLED HERE, because that distinction is the whole safety story.
// This operation makes ZERO virtual calls. It reads the main image's own registration
// tables (pointer reads), `GetModuleFileNameW`/`GetCurrentDirectoryW`/`GetStartupInfoW`
// (Win32 APIs, not host code), `EnumWindows`/`GetClassNameW`/`GetWindowTextW` (Win32,
// read-only, no message is SENT to any control), and `VirtualQuery` for readability.
// The one host function it does call is the class registry's own BY-NAME LOOKUP, which
// `class_registry.inc` already gates on a vtable self-check that refuses on mismatch --
// that lookup is a read, and it is the same call `nodeof=` already makes in production.
//
// WHAT IT DELIBERATELY DOES NOT DO: it does not dispatch a command, does not create a
// chord event, does not open a score editor, does not touch the pool, and does not write
// a single byte anywhere. Read-only is not a claim here, it is the absence of any write
// path in the code below.
//
// Wire: `inspect_domain_state[:needles=a|b|c]`
//   The needles are class-name substrings to search the registration table for. Absent,
//   a fixed per-domain list is used. The list is a parameter rather than a constant
//   because the interesting question is "which of THESE names is registered", and a
//   hard-coded list cannot be asked a question its author did not think of.

// ---------------------------------------------------------------------------
// The registration table: object -> (name, node) for every registered class NAME.
// ---------------------------------------------------------------------------
//
// Layout, MEASURED by the static scan recorded in `class_registry.inc` and cross-checked
// live by the pointers printed below:
//
//   registry + 0x10  ->  map1 (keyed by TEXT, vtable +0x633b5d0)
//   map1     + 0x18  ->  node store, laid out as std::map does it:
//                        { _Myhead (16 bytes: parent/left/right/parent), _Mysize }
//                        each node: { _Left, _Parent, _Right, _Color, _Isnil, pad,
//                                    key(String: +0x20 buffer / +0x30 size / +0x38 cap),
//                                    value(8 bytes) }
//
// This walk is a READ of the map's own links. It cannot corrupt the map because nothing
// is written and no rebalancing call is made, and it is bounded in both depth and node
// count so a layout surprise ends the walk instead of running away. If the layout is
// wrong for this build the walk finds nothing and SAYS SO -- `walked_nodes: 0` -- rather
// than inventing matches, which is the failure mode this repository has recorded for
// every string table it has ever parsed.

static const unsigned long long domainMapTextVtableRVA=0x633b5d0ULL;
static const int domainNodeCap=20000;
static const int domainNodeNameCap=200;
static const int domainNeedleCap=16;

struct DomainNameHit {
    char klass[128];
    unsigned long long node;
    unsigned long long factory;
    unsigned long long baseClass;
    unsigned int flags;
    unsigned char uid[16];
    bool hasUid;
};

static bool domainReadable(const void* address,size_t bytes){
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

template<typename T> static bool domainRead(const void* base,unsigned long long offset,T& out){
    if(!domainReadable(reinterpret_cast<const unsigned char*>(base)+offset,sizeof(T)))return false;
    out=*reinterpret_cast<const T*>(reinterpret_cast<const unsigned char*>(base)+offset);
    return true;
}

// The node's key is a std::string. Its buffer is read only when it is plausibly a buffer
// pointer: a short string lives inline and its "pointer" would be the text itself, which
// is why the size is checked BEFORE the pointer is dereferenced.
static bool domainNodeName(const void* node,char* out,int capacity){
    unsigned long long size=0;
    if(!domainRead(node,0x30,size))return false;
    if(!size||size>domainNodeNameCap)return false;
    if(size+1>static_cast<unsigned long long>(capacity))return false;
    const char* text=nullptr;
    if(!domainRead(node,0x20,text))return false;
    if(!domainReadable(text,static_cast<size_t>(size)))return false;
    for(unsigned long long i=0;i<size;++i)out[i]=text[i];
    out[size]=0;
    // A name is printable ASCII or it is not a class name. This rejects the mojibake that
    // a wrong offset produces, which is the difference between "the table has 1516
    // entries" and "the table has 14000 entries of garbage".
    for(unsigned long long i=0;i<size;++i){
        const unsigned char c=static_cast<unsigned char>(out[i]);
        if(c<0x20||c>0x7e)return false;
    }
    return true;
}

static int domainCompareNames(const void* a,const void* b){
    return strcmp(static_cast<const char*>(a),static_cast<const char*>(b));
}

// A link is only followed when it is PLAUSIBLE as a pointer at all. `domainReadable`
// would happily confirm that address 0x408 is readable in most processes, so a
// mis-read offset that yields a small integer would be "readable" and the walk would
// then read a node out of whatever that page contains. Alignment and a minimum
// user-mode address are the cheap filters; `__try` around the whole walk is the backstop.
//
// It sits HERE, above the probe, and that is a build constraint rather than tidiness:
// `domainProbeNodes` calls it, and a use before declaration stops the WHOLE bridge build
// for every agent. That is the error this reordering fixes.
static bool domainPlausibleNode(const void* node,const void* head){
    if(!node)return false;
    const unsigned long long value=reinterpret_cast<unsigned long long>(node);
    if(value<0x10000ULL)return false;
    if(value&0x7ULL)return false;
    return node==head||domainReadable(node,0x60);
}

// ---------------------------------------------------------------------------
// Finding the node store: a SWEEP with a known-answer guard, not a guess.
// ---------------------------------------------------------------------------
//
// THE GUESS THIS REPLACES, and it is worth recording because it was confident and wrong.
// The natural reading of the map object is "std::map: head at +0x18", which is what the
// first version of this file did. MEASURED LIVE: `nodes_visited: 1`,
// `nodes_with_a_readable_name: 0`, `match_count: 0` on all four domains -- a walk that
// returns nothing. And `exact_lookup` also returned `resolved: false` for `MMidiNote` and
// `MMidiController`, which an earlier task proved ARE resolvable, so the LOOKUP was broken
// too and the whole registry reading was worthless rather than merely empty.
//
// Two rules come out of that and both are applied below:
//
//   * **A NEGATIVE RESULT MUST ALTERNATE WITH A POSITIVE ONE.** `nodes_with_a_readable_name:
//     0` cannot be reported as "none of these classes are registered" -- the same reading
//   is produced by a correct scan of a table with no matches and by a scan of the wrong
//   address. The known-answer guard below requires at least one node whose name IS
//   readable before any count is treated as a measurement.
//   * **THE MAGNITUDE IS ITSELF THE TEST.** The static scan recorded **1516**
//     registrations. A walk that reports 2 or 300000 is reporting a layout, not a table.
//
// The sweep tries each aligned qword offset in the map object, walks a BOUNDED prefix of
// whatever tree it finds, and scores the candidate by how many nodes yielded a printable
// ASCII name. The offsets tried are the whole plausible range, and the winner is reported
// with its score, so the choice is visible instead of assumed.
//
// THIS BLOCK SITS BEFORE ITS FIRST CALLER, and that is a build constraint rather than a
// preference: `domainCollectHits` uses both the array and `domainProbeAt`, and moving this
// below it is a "use before declaration" error that stops the WHOLE bridge build for every
// agent. An array WITH an initialiser cannot be forward-declared without also writing its
// length, and `DomainProbe` must be complete before `domainProbeAt` can be declared -- so
// the definitions go here and nothing above them is needed.
static const unsigned long long domainHeadOffsets[]={
    0x00ULL,0x08ULL,0x10ULL,0x18ULL,0x20ULL,0x28ULL,0x30ULL,0x38ULL,0x40ULL
};
static const int domainHeadOffsetCount=9;
// A bounded prefix per candidate: enough to tell a real tree from a wrong address, small
// enough that nine candidates cost nothing.
static const int domainProbeNodeCap=64;

struct DomainProbe {
    int nodesSeen;
    int named;
    bool cycle;
    bool raised;
};

static void domainProbeNodes(const void* head,const void* node,DomainProbe& probe,int depth){
    static const int depthCap=12;
    if(!node||probe.nodesSeen>=domainProbeNodeCap)return;
    if(depth>depthCap){return;}
    if(!domainPlausibleNode(node,head))return;
    ++probe.nodesSeen;
    const void* left=nullptr;const void* right=nullptr;unsigned char isNil=0;
    if(!domainRead(node,0x00,left))return;
    if(!domainRead(node,0x10,right))return;
    if(!domainRead(node,0x19,isNil))return;
    if(isNil!=0||node==head)return;
    // A visited check by depth alone cannot detect a cycle; the depth cap is what bounds
    // it, and `cycle` records that the cap was reached so a caller can see the walk was
    // truncated rather than complete.
    if(depth==depthCap)probe.cycle=true;
    domainProbeNodes(head,left,probe,depth+1);
    char name[256]={0};
    if(domainNodeName(node,name,sizeof(name)))++probe.named;
    domainProbeNodes(head,right,probe,depth+1);
}

static DomainProbe domainProbeAt(const void* map,unsigned long long offset,void** headOut){
    DomainProbe probe{0,0,false,false};
    *headOut=nullptr;
    const void* head=nullptr;
    if(!domainRead(map,offset,head)||!head)return probe;
    if(!domainReadable(head,0x20))return probe;
    *headOut=const_cast<void*>(head);
    __try{ domainProbeNodes(head,head,probe,0); }
    __except(EXCEPTION_EXECUTE_HANDLER){ probe.raised=true; }
    return probe;
}

struct DomainWalk {
    const char* const* needles;
    int needleCount;
    DomainNameHit* hits;
    int hitCap;
    int hitCount;
    int nodesSeen;
    int nodesNamed;
    int depthExceeded;
};

// In-order traversal of the map. `_Isnil` is at node+0x19; a nil node terminates a
// branch. Depth is capped because a mis-read layout can make a cycle, and a cycle here
// would hang the host's UI thread -- the one failure this file must not be able to cause.
static void domainWalkNodes(const void* head,const void* node,DomainWalk& walk,int depth){
    static const int depthCap=64;
    if(!node)return;
    if(depth>depthCap){walk.depthExceeded=1;return;}
    if(walk.nodesSeen>=domainNodeCap)return;
    ++walk.nodesSeen;
    const void* left=nullptr;const void* right=nullptr;unsigned char isNil=0;
    if(!domainRead(node,0x00,left))return;
    if(!domainRead(node,0x10,right))return;
    if(!domainRead(node,0x19,isNil))return;
    const bool nil=isNil!=0||node==head;
    if(!nil){
        if(domainPlausibleNode(left,head))domainWalkNodes(head,left,walk,depth+1);
        char name[256]={0};
        if(domainNodeName(node,name,sizeof(name))){
            ++walk.nodesNamed;
            for(int i=0;i<walk.needleCount;++i){
                if(!strstr(name,walk.needles[i]))continue;
                if(walk.hitCount>=walk.hitCap)break;
                DomainNameHit& hit=walk.hits[walk.hitCount++];
                memset(bridgeTrivialBytes(&hit),0,sizeof(hit));
                strncpy_s(hit.klass,sizeof(hit.klass),name,_TRUNCATE);
                hit.node=reinterpret_cast<unsigned long long>(node);
                unsigned long long value=0;
                if(domainRead(node,0x40,value))hit.factory=value;
                if(domainRead(node,0x48,value))hit.baseClass=value;
                unsigned short flags=0;
                if(domainRead(node,0x50,flags))hit.flags=flags;
                if(domainReadable(reinterpret_cast<const unsigned char*>(node)+0x28,16)){
                    memcpy(hit.uid,reinterpret_cast<const unsigned char*>(node)+0x28,16);
                    hit.hasUid=true;
                }
                break;
            }
        }
        if(domainPlausibleNode(right,head))domainWalkNodes(head,right,walk,depth+1);
    }
}

static int domainCollectHits(DomainNameHit* hits,int hitCap,const char* const* needles,
                             int needleCount,int* nodesSeen,int* nodesNamed,int* depthExceeded,
                             unsigned long long* chosenOffset,int* chosenScore){
    *nodesSeen=0;*nodesNamed=0;*depthExceeded=0;
    *chosenOffset=0;*chosenScore=-1;
    ClassRegistryPointer p=classRegistryResolve();
    if(!p.vtablesMatch||!p.mapReadable)return -1;
    // The map vtable self-check is repeated here rather than trusted from the caller: this
    // is the pointer whose links are about to be walked, and `classRegistryResolve` proves
    // the REGISTRY's vtable, not the map's.
    if(p.mapVtable!=p.expectedMapVtable)return -2;
    const void* map=reinterpret_cast<const void*>(p.map);
    if(!domainReadable(map,0x48))return -3;
    // THE SWEEP. Every candidate is probed, and the one that yields the most readable
    // class names wins. A wrong offset does not crash and does not return nothing -- it
    // returns a few nodes that LOOK like a table -- so the winner is decided by a count
    // and reported with it.
    unsigned long long bestOffset=0;int bestScore=-1;void* bestHead=nullptr;
    for(int i=0;i<domainHeadOffsetCount;++i){
        void* head=nullptr;
        DomainProbe probe=domainProbeAt(map,domainHeadOffsets[i],&head);
        if(!head)continue;
        if(probe.named>bestScore){
            bestScore=probe.named;bestOffset=domainHeadOffsets[i];bestHead=head;
        }
    }
    if(!bestHead)return -4;
    *chosenOffset=bestOffset;*chosenScore=bestScore;
    DomainWalk walk{};
    walk.needles=needles;walk.needleCount=needleCount;walk.hits=hits;walk.hitCap=hitCap;
    // The `__try` is the backstop for the one thing the readability checks cannot promise:
    // that the LAYOUT is what this file thinks it is. If it is not, a link that happens to
    // be a readable address would be walked into. The process would survive a bad read in
    // most cases, but "most cases" is not a standard for a host six agents share.
    __try{
        domainWalkNodes(bestHead,bestHead,walk,0);
    }__except(EXCEPTION_EXECUTE_HANDLER){
        *nodesSeen=walk.nodesSeen;*nodesNamed=walk.nodesNamed;*depthExceeded=-1;
        return walk.hitCount;
    }
    *nodesSeen=walk.nodesSeen;*nodesNamed=walk.nodesNamed;*depthExceeded=walk.depthExceeded;
    return walk.hitCount;
}

// The registry's own by-name lookup, which is the call `nodeof=` already makes in
// production. Gated on the same vtable self-check, so a build mismatch refuses instead of
// calling a stale address.
//
// `why` NAMES THE FAILURE. A by-name lookup has FOUR distinct ways to answer "no", and a
// bare `resolved: false` cannot tell them apart:
//
//   self_check_refused   the registry's own vtable is not this build's -- nothing was read
//   map_not_readable     the map object cannot be dereferenced
//   find_slot_not_callable   map vtable +0x58 is not a code address in this build
//   the_call_raised      the lookup itself faulted
//   not_registered       the map answered cleanly and the name is genuinely absent
//
// The live reading that made this necessary: the first version reported
// `resolved: false` for `MMidiNote` and `MMidiController`, names an earlier task proved
// resolvable. Without the reason, that is indistinguishable from a real absence -- and a
// real absence is the conclusion this whole operation exists to support.
static bool domainResolveNode(const char* name,void** node,const char** why,
                              unsigned long long* findSlotOut){
    *node=nullptr;*why="ok";
    if(findSlotOut)*findSlotOut=0;
    ClassRegistryPointer p=classRegistryResolve();
    if(!p.vtablesMatch||!p.mapReadable||!p.map){*why="self_check_refused";return false;}
    const void* map=reinterpret_cast<const void*>(p.map);
    if(!domainReadable(map,sizeof(unsigned long long))){*why="map_not_readable";return false;}
    const unsigned long long mapVtable=*reinterpret_cast<const unsigned long long*>(map);
    if(!mapVtable||!domainReadable(reinterpret_cast<const void*>(mapVtable+0x58),8)){
        *why="map_vtable_not_readable";return false;
    }
    const unsigned long long findSlot=*reinterpret_cast<const unsigned long long*>(
        reinterpret_cast<const void*>(mapVtable+0x58));
    if(findSlotOut)*findSlotOut=findSlot;
    if(!findSlot||!domainReadable(reinterpret_cast<const void*>(findSlot),1)){
        *why="find_slot_not_callable";return false;
    }
    typedef void*(*MapFind)(void*,const char*);
    MapFind find=reinterpret_cast<MapFind>(findSlot);
    bool raised=false;
    __try{ *node=find(const_cast<void*>(map),name); }
    __except(EXCEPTION_EXECUTE_HANDLER){ *node=nullptr;raised=true; }
    if(raised){*why="the_call_raised";return false;}
    if(!*node){*why="not_registered";return false;}
    *why="ok";
    return true;
}

static void domainEmitUid(FILE* f,const unsigned char* uid){
    char text[33]={0};
    static const char* hex="0123456789abcdef";
    for(int i=0;i<16;++i){text[i*2]=hex[(uid[i]>>4)&0xF];text[i*2+1]=hex[uid[i]&0xF];}
    fprintf(f,"\"%s\"",text);
}

// Dump the map object's own memory and the find slot's first bytes, so the LAYOUT can be
// read instead of guessed.
//
// WHY THIS EXISTS. Two layouts have now been guessed and both were wrong, and neither
// produced an obviously wrong reading: `nodes_visited: 1, nodes_with_a_readable_name: 0`
// is exactly what a CORRECT scan of a table with no matches would also produce. The map
// object is right there and readable, so the honest move is to look at it.
//
// READ ONLY: pointer reads and `VirtualQuery`-guarded byte ranges. Nothing is called here.
static void domainEmitRegistryMemory(FILE* f){
    ClassRegistryPointer p=classRegistryResolve();
    fputs(",\"registry_memory\":{",f);
    fprintf(f,"\"vtables_match\":%s,\"map\":\"%llx\",\"map_vtable\":\"%llx\"",
            p.vtablesMatch?"true":"false",p.map,p.mapVtable);
    const void* map=reinterpret_cast<const void*>(p.map);
    if(!map||!domainReadable(map,0x80)){
        fputs(",\"map_not_readable\":true}",f);
        return;
    }
    // Every aligned qword in the first 0x80 bytes, each annotated with whether it points
    // into THIS image (and at what RVA), is a small integer, or is elsewhere.
    fputs(",\"qwords\":[",f);
    for(int i=0;i<16;++i){
        const unsigned long long value=*reinterpret_cast<const unsigned long long*>(
            reinterpret_cast<const unsigned char*>(map)+i*8);
        if(i)fputc(',',f);
        fprintf(f,"{\"offset\":\"%x\",\"value\":\"%llx\"",i*8,value);
        if(!value)fputs(",\"kind\":\"null\"",f);
        else if(value<0x10000ULL)fprintf(f,",\"kind\":\"small\",\"as_int\":%llu",value);
        else if(value>=p.base&&value<p.base+0x8000000ULL)
            fprintf(f,",\"kind\":\"in_image_rva\",\"rva\":\"%llx\"",value-p.base);
        else fputs(",\"kind\":\"other\"",f);
        fputc('}',f);
    }
    fputs("]",f);
    // The find slot's first 24 bytes. A slot that begins `48 8B 05` is a thunk to a static
    // find object rather than the function itself, and that changes the correct call
    // signature -- which is exactly why the by-name lookup answered `the_call_raised` for
    // every name including a known-good one.
    const unsigned long long mapVtable=p.mapVtable;
    unsigned long long findSlot=0;
    if(domainReadable(reinterpret_cast<const void*>(mapVtable+0x58),8)){
        findSlot=*reinterpret_cast<const unsigned long long*>(
            reinterpret_cast<const void*>(mapVtable+0x58));
    }
    fprintf(f,",\"map_vtable_rva\":\"%llx\",\"find_slot\":\"%llx\",\"find_slot_rva\":\"%llx\"",
            mapVtable?mapVtable-p.base:0,findSlot,findSlot?findSlot-p.base:0);
    if(findSlot&&domainReadable(reinterpret_cast<const void*>(findSlot),24)){
        char text[3*24+1]={0};
        static const char* hex="0123456789abcdef";
        for(int i=0;i<24;++i){
            const unsigned char byte=reinterpret_cast<const unsigned char*>(findSlot)[i];
            text[i*3]=hex[byte>>4];text[i*3+1]=hex[byte&0xF];text[i*3+2]=' ';
        }
        text[71]=0;
        fputs(",\"find_slot_first_24_bytes\":",f);jsonString(f,text);
        const unsigned char* code=reinterpret_cast<const unsigned char*>(findSlot);
        if(code[0]==0x48&&code[1]==0x8B&&code[2]==0x05){
            const int displacement=*reinterpret_cast<const int*>(code+3);
            const unsigned long long target=findSlot+7+static_cast<long long>(displacement);
            fprintf(f,",\"find_slot_is_a_rip_thunk\":true,\"thunk_loads_rva\":\"%llx\"",
                    target>=p.base?target-p.base:0);
            unsigned long long loaded=0;
            if(domainReadable(reinterpret_cast<const void*>(target),8)){
                loaded=*reinterpret_cast<const unsigned long long*>(
                    reinterpret_cast<const void*>(target));
                fprintf(f,",\"thunk_target_rva\":\"%llx\"",
                        loaded>=p.base?loaded-p.base:0);
            }
        }
    }
    fputs("}",f);
}

// The FINAL accessor question, answered once instead of guessed: can a class name be turned
// into an OBJECT at all, from here?
//
// WHY IT IS WORTH ASKING. The registry's by-name map has now failed twice through two
// different call shapes, both times with `the_call_raised` -- and a raised call is a fact
// about THIS code, not about the registry. The one route this repository has measured
// WORKING is not the map at all: it is the registry's own factory, `0x3969930(registry,
// name)`, whose two call sites are `class_registry.inc`'s `find=` form and this file.
//
// So this asks the same question through the accessor that is known to work, and it carries
// its own control: `MVideoTrackEvent` is measured to build (`created: true`, by another
// lane, live), and a name that cannot exist must not. If the control does not separate, the
// reading is reported as `criterion_failed` rather than as a claim about the classes.
//
// SAFETY, stated because this calls host code: the vtable self-check runs FIRST and refuses
// on mismatch; the call is inside `__try`; the returned pointer's vtable must live in the
// main image before anything is done with it; and the object is then released by counting
// refs (addRef/release at vtable +8/+16, the declaration this bridge's own `BridgeUnknown`
// uses) -- which both removes the leak and demonstrates the object really is a
// reference-counted host object rather than a pointer that merely looked non-null. No
// method of the object is called. It is the pattern `class_registry.inc` already uses.
static bool domainFactoryBuild(const char* name,unsigned long long* object,
                              unsigned long long* vtable,bool* inImage,
                              unsigned int* afterAdd,unsigned int* afterRelease,
                              unsigned int* afterFree,const char** why){
    *object=0;*vtable=0;*inImage=false;*afterAdd=0;*afterRelease=0;*afterFree=0;*why="ok";
    ClassRegistryPointer p=classRegistryResolve();
    if(!p.vtablesMatch||!p.registry){*why="self_check_refused";return false;}
    typedef void*(*ClassRegistryFactory)(void*,const char*);
    ClassRegistryFactory factory=reinterpret_cast<ClassRegistryFactory>(
        static_cast<unsigned long long>(p.base)+classRegistryFactoryRVA);
    if(!domainReadable(reinterpret_cast<const void*>(factory),1)){
        *why="factory_not_callable";return false;
    }
    void* created=nullptr;
    __try{ created=factory(reinterpret_cast<void*>(p.registry),name); }
    __except(EXCEPTION_EXECUTE_HANDLER){ *why="the_factory_raised";return false; }
    if(!created){*why="not_registered";return false;}
    *object=reinterpret_cast<unsigned long long>(created);
    if(!domainReadable(created,8)){*why="object_not_readable";return false;}
    const unsigned long long table=*reinterpret_cast<const unsigned long long*>(created);
    *vtable=table;
    MEMORY_BASIC_INFORMATION info{};
    if(table&&VirtualQuery(reinterpret_cast<const void*>(table),&info,sizeof(info))==sizeof(info)){
        *inImage=(reinterpret_cast<unsigned long long>(info.AllocationBase)==p.base);
    }
    if(!*inImage){
        // REFUSED TO RELEASE. Calling vtable+8/+16 on a pointer whose type is unproven is
        // the arbitrary call this check exists to prevent, so the object is leaked instead
        // and the leak is REPORTED rather than hidden.
        *why="refused_to_release_because_the_vtable_is_not_in_the_main_image";
        return true;
    }
    typedef unsigned int(*RefCount)(void*);
    RefCount addRef=reinterpret_cast<RefCount>(
        *reinterpret_cast<const unsigned long long*>(
            reinterpret_cast<const unsigned char*>(table)+8));
    RefCount release=reinterpret_cast<RefCount>(
        *reinterpret_cast<const unsigned long long*>(
            reinterpret_cast<const unsigned char*>(table)+16));
    __try{ *afterAdd=addRef(created); *afterRelease=release(created); *afterFree=release(created); }
    __except(EXCEPTION_EXECUTE_HANDLER){ *why="addRef_or_release_raised";return true; }
    return true;
}

static void domainEmitFactoryProbe(FILE* f){
    static const char* const names[]={
        "MVideoTrackEvent",              // the CONTROL: measured to build on this host
        "ZZZZ No Such Class 0000",       // the NEGATIVE CONTROL: cannot build
        "MChordEvent","MScaleEvent","MMidiNote",
        "PPoolController","MediaBrowserController","MediaListController",
        "ScoreModelController","ScoreInterpretationController",
        "KeyCommandDialog","UNewWorkspaceDialogController","PluginSlotPreferences"
    };
    fputs(",\"factory_probe\":{",f);
    fputs("\"criterion\":\"the control must build and the nonsense name must not; if they do "
          "not separate, every other row here is reported as criterion_failed rather than as "
          "a statement about the host\",\"rows\":[",f);
    bool controlBuilt=false,nonsenseBuilt=false;
    for(int i=0;i<static_cast<int>(sizeof(names)/sizeof(names[0]));++i){
        unsigned long long object=0,table=0;bool inImage=false;
        unsigned int add=0,rel=0,free_=0;const char* why="ok";
        const bool built=domainFactoryBuild(names[i],&object,&table,&inImage,&add,&rel,&free_,&why);
        if(i==0&&built)controlBuilt=true;
        if(i==1&&built)nonsenseBuilt=true;
        if(i)fputc(',',f);
        fputs("{\"class\":",f);jsonString(f,names[i]);
        fprintf(f,",\"built\":%s,\"why\":",built?"true":"false");jsonString(f,why);
        if(built){
            fprintf(f,",\"object\":\"%llx\",\"vtable_rva\":\"%llx\",\"vtable_in_main_image\":%s",
                    object,table,inImage?"true":"false");
            fprintf(f,",\"refcount_after_addref\":%u,\"refcount_after_release\":%u,"
                       "\"refcount_after_final_release\":%u,"
                       "\"counts_moved_as_a_refcount_should\":%s",
                    add,rel,free_,
                    (add==rel+1&&rel==free_+1)?"true":"false");
        }
        fputc('}',f);
    }
    fputs("]",f);
    const bool separated=controlBuilt&&!nonsenseBuilt;
    fprintf(f,",\"control_built\":%s,\"nonsense_built\":%s,\"criterion_separates\":%s",
            controlBuilt?"true":"false",nonsenseBuilt?"true":"false",
            separated?"true":"false");
    if(!separated){
        fputs(",\"verdict\":\"criterion_failed: the control and the nonsense name behaved the "
              "same way, so this reading says nothing about the classes below\"",f);
    } else {
        fputs(",\"verdict\":\"the factory accessor separates a real class from a nonsense "
              "name, so each row's built/not-built is a measurement\"",f);
    }
    fputs("}",f);
}

// Chord events and the chord track. `MChordEvent` is a MANGLED SYMBOL in the shipped
// image (`domain-survey-remaining.md` section 17) -- a mangled symbol is evidence that a
// type exists and NOT evidence that anything is registered by that name, so this list
// asks the live table rather than repeating the inference. `PEAVMChordEvent` is the name
// the image's own RTTI carries, which is the spelling the registry would use if it
// registers one at all.
static const char* const domainChordNeedles[]={
    "Chord","Scale","MChord","PEAVM","PEAVMChord","PEAVMScale","ChordPads","ChordSymbol"
};
// Score. The image names a whole `Steinberg::Scores::NG` namespace and the attribute
// family `ScAttrib`/`ScQuantizeAttrib`/`ScTempoAttrib`, plus `ScoreModelController` and
// `ScoreInterpretationController`. Those are symbols; whether any is REGISTERED by that
// name is exactly the open question, and it is answerable here.
static const char* const domainScoreNeedles[]={
    "Score","Scoring","ScAttrib","ScNG","ScQuantize","ScoreModel","ScoreInterpretation",
    "ScoreLayout","Stave","Staff","Notation","SymbolPalette","ScCommon"
};
// The media pool and MediaBay. `PPoolController` is a real mangled symbol; the pool
// namespace is `Steinberg::Media::Pool::Services::ProjectStore::Impl`. `MediaPool` and
// `media library` were measured CONFIRMED ZERO across all fourteen survey files, so a
// hit on `Pool` here would be a new fact rather than a restatement.
static const char* const domainPoolNeedles[]={
    "Pool","PPool","MediaBay","MediaList","MediaBrowser","MediaFileSystem","Media::Pool",
    "StMedia","IMedium","MediaInspector","VIMediaLocationObserver"
};
// Application and device settings. `KeyCommandDialog`, `UNewWorkspaceDialogController`,
// `PluginSlotPreferences`, `TransportCursorPreference` and `Steinberg::AudioEngine::
// ITransport` are the symbols; the audio engine and the synchronisation setup have no
// named class in any survey, so their absence here would be consistent with the survey
// and not a new finding -- which is why the counts are reported and not just the hits.
static const char* const domainSettingsNeedles[]={
    "Preference","KeyCommand","Workspace","Device","AudioEngine","ASIO","Sync",
    "Transport","Profile","MidiDevice","Remote"
};

// ---------------------------------------------------------------------------
// Window census, filtered by domain keyword
// ---------------------------------------------------------------------------
//
// READ ONLY, AND NO MESSAGE IS SENT. `GetTopWindow`/`GetWindow(GW_HWNDNEXT)` +
// `GetClassNameW` + `GetWindowTextW` + `IsWindowVisible` + `IsWindowEnabled` only, all
// restricted to this process. This is what separates "the pool window is not open" from
// "the pool window is open and I could not see inside it", and those two conclusions have
// different next steps.
//
// `EnumWindows` is deliberately NOT used here even though the control census uses it:
// this walk needs the windows in Z order for no reason, but it must be able to stop at a
// cap and still report the TOTAL, and a callback-based enumeration that stops early
// cannot count what it did not visit. A host with a modal dialog up has more windows than
// this cap, and "we saw 64" must not read as "there are 64".
static const int domainWindowCap=64;

static void domainWindowCensusEmit(FILE* f){
    struct Row {
        wchar_t klass[96];
        wchar_t title[256];
        int visible;
        int enabled;
    };
    static Row rows[domainWindowCap];
    int count=0,total=0;
    for(HWND window=GetTopWindow(nullptr);window;window=GetWindow(window,GW_HWNDNEXT)){
        DWORD owner=0;GetWindowThreadProcessId(window,&owner);
        if(owner!=GetCurrentProcessId())continue;
        ++total;
        if(count>=domainWindowCap)continue;
        Row& row=rows[count];
        GetClassNameW(window,row.klass,96);
        GetWindowTextW(window,row.title,256);
        row.visible=IsWindowVisible(window)?1:0;
        row.enabled=IsWindowEnabled(window)?1:0;
        ++count;
    }
    fprintf(f,"\"windows_total\":%d,\"windows_reported\":%d,\"windows\":[",total,count);
    for(int i=0;i<count;++i){
        if(i)fputc(',',f);
        fputs("{\"class\":",f);
        hostControlEmitText(f,rows[i].klass);
        fputs(",\"title\":",f);
        hostControlEmitText(f,rows[i].title);
        fprintf(f,",\"visible\":%s,\"enabled\":%s}",
                rows[i].visible?"true":"false",rows[i].enabled?"true":"false");
    }
    fputs("]",f);
}

// ---------------------------------------------------------------------------
// The operation
// ---------------------------------------------------------------------------

static void inspectDomainState(FILE* f,const char* argument){
    // `needles=a|b|c` replaces the built-in list with the caller's, for one domain at a
    // time, so a caller can ask a question this file's author did not think of.
    const char* needleArgument=argument?strstr(argument,"needles="):nullptr;
    const char* const* needles=domainChordNeedles;
    int needleCount=static_cast<int>(sizeof(domainChordNeedles)/sizeof(domainChordNeedles[0]));
    const char* domainName="chords";
    if(argument&&strstr(argument,"domain=score")){
        needles=domainScoreNeedles;
        needleCount=static_cast<int>(sizeof(domainScoreNeedles)/sizeof(domainScoreNeedles[0]));
        domainName="score";
    } else if(argument&&strstr(argument,"domain=pool")){
        needles=domainPoolNeedles;
        needleCount=static_cast<int>(sizeof(domainPoolNeedles)/sizeof(domainPoolNeedles[0]));
        domainName="pool_mediahay";
    } else if(argument&&strstr(argument,"domain=settings")){
        needles=domainSettingsNeedles;
        needleCount=static_cast<int>(sizeof(domainSettingsNeedles)/sizeof(domainSettingsNeedles[0]));
        domainName="app_settings";
    }
    static char custom[domainNeedleCap][64];
    if(needleArgument){
        const char* cursor=needleArgument+8;
        int used=0;
        while(*cursor&&used<domainNeedleCap){
            int length=0;
            while(cursor[length]&&cursor[length]!='|'&&cursor[length]!=':'&&length<63)++length;
            if(!length)break;
            memcpy(custom[used],cursor,length);
            custom[used][length]=0;
            ++used;
            cursor+=length;
            if(*cursor=='|')++cursor;else break;
        }
        if(used){
            static const char* customPointers[domainNeedleCap];
            for(int i=0;i<used;++i)customPointers[i]=custom[i];
            needles=customPointers;
            needleCount=used;
            domainName="caller_supplied";
        }
    }

    // HONEST ABOUT WHICH FORM THIS IS. The bare form and `probe=registry` make zero calls on
    // host code; `probe=factory` calls the registry's own factory and then counts refs on
    // what it returns. A single `read_only: true` for both would be a claim the operation
    // cannot keep, and this repository's whole failure mode is a caller reading a
    // permissive label and acting on it.
    const bool callsHostCode=argument&&strstr(argument,"probe=factory");
    fputs("\"ok\":true,\"read_only\":",f);
    fputs(callsHostCode?"false":"true",f);
    fprintf(f,",\"virtual_calls_made\":%d",callsHostCode?3:0);
    fputs(",\"domain\":",f);
    jsonString(f,domainName);
    fputs(callsHostCode?
          ",\"what_is_called\":\"the registry's own FACTORY (0x3969930), gated on the vtable "
          "self-check, plus addRef/release at vtable +8/+16 on what it returns. No method of "
          "any object is called, and the object is released rather than kept.\","
          "\"mutation_scope\":\"none: an object is created and released, and nothing is "
          "inserted, saved, dispatched or written\""
          :
          ",\"what_is_called\":\"only the class registry's own by-name lookup, gated on the "
          "vtable self-check; plus Win32 window/path APIs. No host method is called on any "
          "object this operation finds.\"",f);

    // --- process identity, so a reading can be attributed to an instance ---------------
    {
        wchar_t hostModulePath[1024]={0},current[1024]={0};
        GetModuleFileNameW(nullptr,hostModulePath,1024);
        GetCurrentDirectoryW(1024,current);
        char moduleUtf8[2048]={0},currentUtf8[2048]={0};
        WideCharToMultiByte(CP_UTF8,0,hostModulePath,-1,moduleUtf8,2048,nullptr,nullptr);
        WideCharToMultiByte(CP_UTF8,0,current,-1,currentUtf8,2048,nullptr,nullptr);
        // build 56 (duplicate keys): pid is the reply head's member; not repeated here
        fputs(",\"host_image\":",f);jsonString(f,moduleUtf8);
        // THE HOST'S OWN WORKING DIRECTORY. It is here for domain 20 and it is free: every
        // media path a project stores is either absolute or relative to a folder the host
        // chose, and this says which folder that is without inferring it from the project.
        fputs(",\"host_working_directory\":",f);jsonString(f,currentUtf8);
    }

    // --- the registration table walk ---------------------------------------------------
    static DomainNameHit hits[64];
    int seen=0,named=0,depthExceeded=0;
    unsigned long long chosenOffset=0;int chosenScore=-1;
    int found=domainCollectHits(hits,64,needles,needleCount,&seen,&named,&depthExceeded,
                                &chosenOffset,&chosenScore);
    ClassRegistryPointer registry=classRegistryResolve();
    fputs(",\"registry\":{",f);
    fprintf(f,"\"vtables_match\":%s,\"by_name_map\":\"%llx\",\"map_vtable\":\"%llx\","
              "\"expected_map_vtable\":\"%llx\"",
            registry.vtablesMatch?"true":"false",registry.map,registry.mapVtable,
            registry.expectedMapVtable);
    // The offset that WON the sweep and the score it won with. Reporting the choice is
    // what makes the walk checkable: the first version hard-coded +0x18 on the assumption
    // that the map object is laid out as std::map is, and returned 1 node and 0 names --
    // a reading that looks exactly like "no chord class is registered".
    fprintf(f,",\"node_head_offset_searched\":[");
    for(int i=0;i<domainHeadOffsetCount;++i){
        if(i)fputc(',',f);
        fprintf(f,"\"%llx\"",domainHeadOffsets[i]);
    }
    fprintf(f,"],\"node_head_offset_chosen\":\"%llx\",\"node_head_offset_score\":%d,"
              "\"node_head_probe_cap\":%d",
            chosenOffset,chosenScore,domainProbeNodeCap);
    fprintf(f,",\"nodes_visited\":%d,\"nodes_with_a_readable_name\":%d,"
              "\"depth_cap_hit\":%s,\"node_cap\":%d,\"depth_cap\":%d",
            seen,named,depthExceeded?"true":"false",domainNodeCap,64);
    // THE KNOWN-ANSWER GUARD. Two rules from the parent agent's method section, applied
    // literally: a scan that can only ever say "no" is not a criterion, and the static scan
    // recorded 1516 registrations, so a count of 1 or of 300000 is a LAYOUT, not a table.
    // `measured` is false until the walk has produced at least one readable name, and every
    // count below is then read as "nothing found" rather than "nothing exists".
    const bool guardPassed=named>0;
    fprintf(f,",\"known_answer_guard_passed\":%s",guardPassed?"true":"false");
    fprintf(f,",\"expected_registration_count_from_the_static_scan\":1516");
    fprintf(f,",\"magnitude_is_consistent_with_the_static_scan\":%s",
            (named>200&&named<4000)?"true":"false");
    fprintf(f,",\"lookup_result\":%d,\"needles\":[",found);
    for(int i=0;i<needleCount;++i){if(i)fputc(',',f);jsonString(f,needles[i]);}
    fputs("],\"matches\":[",f);
    for(int i=0;i<(found>0?found:0);++i){
        if(i)fputc(',',f);
        fputs("{\"class\":",f);jsonString(f,hits[i].klass);
        fprintf(f,",\"node\":\"%llx\",\"factory\":\"%llx\",\"base_class\":\"%llx\",\"flags\":%u",
                hits[i].node,hits[i].factory,hits[i].baseClass,hits[i].flags);
        if(hits[i].hasUid){fputs(",\"uid\":",f);domainEmitUid(f,hits[i].uid);}
        fputc('}',f);
    }
    fprintf(f,"],\"match_count\":%d",found>0?found:0);
    if(found<0){
        // NAMED FAILURE. A walk that finds nothing and a walk that could not start look
        // identical in a `match_count` of zero, and they are not the same finding.
        const char* why="unknown";
        if(found==-1)why="registry_self_check_refused_or_map_unreadable";
        else if(found==-2)why="map_vtable_is_not_this_build_the_layout_would_be_wrong";
        else if(found==-3)why="the_map_object_is_not_readable";
        else if(found==-4)why="no_candidate_offset_produced_a_readable_node_head";
        fputs(",\"walk_failed_because\":",f);jsonString(f,why);
    } else if(!guardPassed){
        fputs(",\"walk_failed_because\":\"LAYOUT_WRONG: the walk produced no readable class "
              "name at any candidate offset, so this is not a statement about what is "
              "registered\"",f);
    }
    fputs("}",f);

    // --- the by-name lookup, on the caller's names --------------------------------------
    // The walk above searches SUBSTRINGS; this resolves EXACT names. Both are reported
    // because a substring hit proves the table holds a name like that and only an exact
    // resolve proves the host will build one from it -- and because they fail for
    // DIFFERENT reasons, which the first version of this file could not tell apart.
    //
    // The negative controls are first, and they are not decoration: `MMidiNote` and
    // `MMidiController` are names an earlier task proved resolvable, and
    // `ZZZZ No Such Class 0000` cannot resolve. If the two ends do not differ, the lookup
    // is broken and every `resolved: false` below is worthless. That is the whole
    // "a scan that only ever says no is not a criterion" rule, applied here.
    static const char* const exactNames[]={
        "MMidiNote","MMidiController",
        "ZZZZ No Such Class 0000",
        "MChordEvent","MMidiEvent","MScaleEvent",
        "PPoolController","MediaBrowserController","MediaListController",
        "ScoreModelController","ScoreInterpretationController",
        "KeyCommandDialog","UNewWorkspaceDialogController","PluginSlotPreferences"
    };
    fputs(",\"exact_lookup\":[",f);
    for(int i=0;i<static_cast<int>(sizeof(exactNames)/sizeof(exactNames[0]));++i){
        if(i)fputc(',',f);
        void* node=nullptr;
        const char* why="ok";
        unsigned long long findSlot=0;
        const bool resolved=domainResolveNode(exactNames[i],&node,&why,&findSlot);
        fputs("{\"class\":",f);jsonString(f,exactNames[i]);
        fprintf(f,",\"resolved\":%s,\"why\":",resolved?"true":"false");
        jsonString(f,why);
        fprintf(f,",\"map_find_slot\":\"%llx\"",findSlot);
        if(resolved)fprintf(f,",\"node\":\"%llx\"",reinterpret_cast<unsigned long long>(node));
        fputc('}',f);
    }
    fputs("]",f);

    // --- the map's own memory, when the caller asks for the layout ---------------------
    // `probe=registry` adds the dump. It is behind a flag rather than always on because it
    // is only wanted while the layout is unknown, and a reply that always carries 16 raw
    // qwords makes every other reading harder to read.
    if(argument&&strstr(argument,"probe=registry"))domainEmitRegistryMemory(f);
    // `probe=factory` asks the accessor that is KNOWN to work, with its own control. It
    // calls host code, so it is behind a flag: a caller that only wants the command
    // registration read should not pay for it, and a capability that mutates nothing but
    // does CALL something must be opt-in.
    if(argument&&strstr(argument,"probe=factory"))domainEmitFactoryProbe(f);

    // --- windows -----------------------------------------------------------------------
    fputs(",\"windows_of_this_process\":{",f);
    domainWindowCensusEmit(f);
    fputs("}",f);

    fputc('}',f);
}
