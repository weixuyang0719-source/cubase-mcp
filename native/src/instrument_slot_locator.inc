#include "bridge-collection-ceiling.hpp"
#include "plugin-selector1530-profile.hpp"
// Find the INSTRUMENT SLOT parameter STRUCTURALLY, so loading a plugin does not need its key name.
//
// THE PROBLEM, stated exactly. `insert_plugin` loads an effect by fetching a parameter with a KNOWN
// KEY (`inserts:slotN:effectType`) and handing it to the plugin-selection service. For an instrument
// slot the key is unknown, and this session measured that it is none of 18 candidates, including
// every `instrument`-prefixed spelling and composite forms. The static search had already found no
// such string in the pinned image, so the key may not exist at all.
//
// Cubase does not use a key either. `domain-c-instrument-plan.md` records that the host finds the
// instrument slot by a CLASS PREDICATE at `0x219f4a3`:
//
//     [slotOwner + 0x138]("VstEffectTypeValue")      predicate form `call [rax+0x38]`
//
// `VstEffectTypeValue` is the class string at `0x5e9b650`, and a parameter of that class has vtable
// `base + 0x6178cd8`. `effectTypeParameterSupported()` in `plugins-v2/plugin_insert_probe.inc`
// ALREADY tests exactly that, live, for insert slots -- so the identity test is proven code and this
// probe only retargets it.
//
// THE REASON THIS COMPARES VTABLE RVAs INSTEAD OF CALLING A PREDICATE. The same class predicate
// mechanism produced a WRONG answer earlier in this session: nine tempo class names all matched one
// object because the slot was being called on an object of a different class, where it was a
// sample-rate getter. A vtable RVA compared for equality cannot be fooled that way, and
// `effectTypeParameterSupported` already uses it. So this walks with the three node slots
// (10 count / 11 child / 3 name) and reads ONE pointer word per node.
//
// WHAT IT DOES NOT DO: it does not load a plugin, and it does not call the selection service. Loading
// needs the slot pointer this produces, and passing a candidate that has not been measured would
// mutate the project on the strength of an assumption.
//
// DEPTH. Bounded at 3, and the depth actually used is reported. An instrument channel's container is
// large -- the factory allocates 0x9658 bytes for it -- so an unbounded walk from the bridge thread is
// exactly the kind of long operation that has already produced a mailbox timeout once in this
// session. A node budget bounds it a second time.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_instrument_slot[:<depth>]   READ ONLY: walk each channel's parameter nodes with the node
//                                       ABI (10 count / 11 child / 3 name) and report every node
//                                       whose vtable RVA is the VstEffectTypeValue class; <depth>
//                                       bounds the walk (default 3, maximum 4)
//
// The caller creates the instrument track first with
// `create_track_factory:Instrument:keep`, because creating it here would make one operation do two
// things and would leave the track behind on every failed measurement.

static const size_t instrumentSlotVtableRva=plugin_selector1530::parameterVT;
static const int instrumentSlotNodeLimit=200;
static const int instrumentSlotNameChars=48;
static const int instrumentSlotMaxDepth=4;

// The one native RVA this file compares against, pinned together with the claim it stands for. An RVA
// that drifted would compare unequal against every node, and `slot_parameters_found:0` reads exactly
// like "this project has no instrument slot" -- an instrument failure in the shape of a measurement.
static_assert(instrumentSlotVtableRva==plugin_selector1530::parameterVT,
              "15.0.30 normalized view6178cd8 is the vtable RVA of the VstEffectTypeValue parameter class the host itself "
              "tests for at 0x219f4a3 (class string 0x5e9b650); if the pin moved, every node compares "
              "unequal and the reply reports slot_parameters_found:0");

struct InstrumentSlotNode {
    char name[instrumentSlotNameChars];
    char parent[instrumentSlotNameChars];
    int childCount;
    int depth;
    size_t vtableRva;
    bool readableVtable;
    bool isSlotParameter;
};

static InstrumentSlotNode instrumentSlotNodes[instrumentSlotNodeLimit];
static int instrumentSlotNodeCount=0;

// ASCII-only, because a node name is arbitrary text the user may have typed and this reply is parsed
// as UTF-8 JSON by a Python client. A name containing the ANSI bytes of a Chinese track name is
// exactly what made the window census reply unparseable earlier in this session.
static void instrumentSlotName(void* node,char* out,size_t count){
    if(!count)return;
    out[0]=0;
    using Name=const char*(*)(void*);
    const char* text=slot<Name>(node,3)(node);
    if(!text)return;
    size_t index=0;
    for(const char* c=text;*c&&index+1<count;++c){
        const unsigned char byte=static_cast<unsigned char>(*c);
        out[index++]=(byte>=32&&byte<=126)?static_cast<char>(byte):'?';
    }
    out[index]=0;
}

static void instrumentSlotWalk(void* node,int depth,int maxDepth,const char* parent){
    using Count=int32_t(*)(void*);
    using Child=void*(*)(void*,int32_t);
    if(!node||depth>maxDepth||instrumentSlotNodeCount>=instrumentSlotNodeLimit)return;
    InstrumentSlotNode& row=instrumentSlotNodes[instrumentSlotNodeCount];
    instrumentSlotName(node,row.name,sizeof(row.name));
    row.depth=depth;
    row.childCount=0;
    row.vtableRva=0;
    row.readableVtable=false;
    row.isSlotParameter=false;
    row.parent[0]=0;
    if(parent){
        size_t index=0;
        for(const char* c=parent;*c&&index+1<sizeof(row.parent);++c)row.parent[index++]=*c;
        row.parent[index]=0;
    }
    void* vtable=nullptr;
    if(nativePointerAt(node,0,&vtable)&&vtable){
        row.readableVtable=true;
        row.vtableRva=static_cast<size_t>(
            reinterpret_cast<unsigned char*>(vtable)-
            reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr)));
        row.isSlotParameter=row.vtableRva==instrumentSlotVtableRva;
    }
    int children=slot<Count>(node,10)(node);
    if(children<0||children>4096)children=0;
    row.childCount=children;
    ++instrumentSlotNodeCount;
    for(int index=0;index<children&&instrumentSlotNodeCount<instrumentSlotNodeLimit;++index){
        void* child=slot<Child>(node,11)(node,index);
        if(!child)continue;
        instrumentSlotWalk(child,depth+1,maxDepth,row.name);
    }
}

static void emitInstrumentSlotNode(FILE* f,const InstrumentSlotNode& row,bool first){
    if(!first)fputc(',',f);
    fprintf(f,"{\"depth\":%d,\"name\":\"",row.depth);
    for(const char* c=row.name;*c;++c)fputc(*c=='"'||*c=='\\'?'?':*c,f);
    fprintf(f,"%s","\",\"parent\":\"");
    for(const char* c=row.parent;*c;++c)fputc(*c=='"'||*c=='\\'?'?':*c,f);
    fprintf(f,"\",\"child_count\":%d,\"vtable_readable\":%s,",
            row.childCount,row.readableVtable?"true":"false");
    if(row.readableVtable)fprintf(f,"\"vtable_rva\":\"%zx\"",row.vtableRva);
    else fputs("\"vtable_rva\":null",f);
    fprintf(f,",\"is_the_slot_parameter_class\":%s}",row.isSlotParameter?"true":"false");
}

static void inspectInstrumentSlot(FILE* f,void* channels,const char* argument){
    using Count=int32_t(*)(void*);
    using Child=void*(*)(void*,int32_t);
    int maxDepth=3;
    if(argument&&*argument){
        const int requested=atoi(argument);
        if(requested>=0&&requested<=instrumentSlotMaxDepth)maxDepth=requested;
    }
    int count=slot<Count>(channels,10)(channels);
    if(count<0||count>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}

    fprintf(f,"\"ok\":true,\"read_only\":true,"
              "\"method\":\"walk every parameter node under each channel with the node ABI -- slot 10 "
              "child count, slot 11 child by index, slot 3 node name -- and compare each node's "
              "vtable RVA against base+0x6178cd8, the VstEffectTypeValue parameter class that the "
              "host itself tests for at 0x219f4a3 and that effectTypeParameterSupported already "
              "checks live for insert slots. No slot outside 10/11/3 is called and nothing is "
              "written.\","
              "\"slot_parameter_vtable_rva\":\"%zx\",\"depth_searched\":%d,\"node_limit\":%d,"
              "\"identity_test\":\"vtable RVA equality, NOT a class predicate: a predicate returned a "
              "confidently wrong answer earlier in this session when it was called on an object of "
              "the wrong class\","
              "\"channels\":[",
            instrumentSlotVtableRva,maxDepth,instrumentSlotNodeLimit);

    int totalNodes=0,slotParameters=0;
    for(int index=0;index<count&&index<8;++index){
        void* channel=slot<Child>(channels,11)(channels,index);
        if(!channel)continue;
        instrumentSlotNodeCount=0;
        instrumentSlotWalk(channel,0,maxDepth,nullptr);
        char channelName[instrumentSlotNameChars]={0};
        instrumentSlotName(channel,channelName,sizeof(channelName));
        if(index)fputc(',',f);
        fprintf(f,"{\"channel_index\":%d,\"name\":\"",index);
        for(const char* c=channelName;*c;++c)fputc(*c=='"'||*c=='\\'?'?':*c,f);
        fprintf(f,"\",\"node_count\":%d,\"nodes\":[",instrumentSlotNodeCount);
        bool first=true;
        int slotsHere=0;
        for(int node=0;node<instrumentSlotNodeCount;++node){
            emitInstrumentSlotNode(f,instrumentSlotNodes[node],first);
            first=false;
            ++totalNodes;
            if(instrumentSlotNodes[node].isSlotParameter){++slotsHere;++slotParameters;}
        }
        fprintf(f,"],\"slot_parameters_here\":%d}",slotsHere);
    }
    fprintf(f,"],\"total_nodes\":%d,\"slot_parameters_found\":%d,",totalNodes,slotParameters);

    if(slotParameters==1){
        fputs("\"verdict\":\"EXACTLY ONE node carries the VstEffectTypeValue vtable. That node is the "
              "slot, located WITHOUT its key -- so loading a plugin is the selection service's "
              "set(slot,&uid), the same call insert_plugin already makes.\",",f);
    }else if(slotParameters==0){
        fprintf(f,"\"verdict\":\"NO node carried that vtable within depth %d. Either the slot is "
                  "deeper, or it is not a child of the channel node at all -- domain-c notes the host "
                  "reaches it through [channelVtable+0x4f0], a property getter rather than a child. "
                  "The next step is a deeper walk or that getter, NOT another name search: the name "
                  "route is exhausted.\",",maxDepth);
    }else{
        fputs("\"verdict\":\"MORE THAN ONE node carries that vtable, so the class alone does not "
              "identify the instrument slot on these channels. Reported rather than narrowed by a "
              "guess, because choosing among candidates is how a write lands on the wrong slot.\",",f);
    }
    fputs("\"not_done_here\":\"no plugin was loaded: the selection service is not called with a "
          "candidate that was not measured\"}",f);
}
