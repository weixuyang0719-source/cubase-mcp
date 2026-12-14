// Candidate only: integrate after MIDI census/history helpers in a coordinated next build.
// Uses the same retained generic event/context graph as the existing reader, but
// resolves concrete MIDI Part identity before considering the name. No host edits.
#include "bridge-collection-ceiling.hpp"
// build 44 (R25): were depth 8 / 4096 objects walked / 512 children per node -- a medium project made every
// MIDI op refuse with part_target_walk_incomplete. Now the named stack/memory-safety ceilings only.
static const int midiPartResolveMaxDepth=(int)bridge_ceiling::kNestingDepth;
static const int midiPartResolveMaxWalk=(int)bridge_ceiling::kProjectNodes;
static const int midiPartResolveReported=64;
struct MidiPartTargetCandidate {
    uintptr_t objectId=0;
    int path[midiPartResolveMaxDepth]={};
    int pathLength=0;
};
struct MidiPartTargetSelector {
    const wchar_t* name=nullptr; // nullptr lists parts; exact name for a named target
    uintptr_t objectId=0;       // session-scoped generic-view address, matched only in fresh graph
    int path[midiPartResolveMaxDepth]={};
    int pathLength=0;           // 0 means no index-path filter
    // Optional complete list of occurrences, including duplicates and paths.
    std::vector<MidiPartTargetCandidate>* observedParts=nullptr;
};
struct MidiPartTargetResolution {
    BridgeUnknown* event=nullptr;
    BridgeUnknown* parentContext=nullptr;
    BridgeUnknown* partContext=nullptr;
    MidiPartTargetCandidate candidates[midiPartResolveReported];
    int reported=0,nameMatches=0,selectedMatches=0,wrongRoleNameMatches=0,walked=0;
    bool truncated=false,queryFailed=false,cycleDetected=false,layoutVerified=false;
    int selectedPath[midiPartResolveMaxDepth]={},selectedPathLength=0;
    const char* error="not_resolved";
};
static void releaseMidiPartTarget(MidiPartTargetResolution& out){
    if(out.event)out.event->release();if(out.parentContext)out.parentContext->release();
    if(out.partContext)out.partContext->release();
    out.event=out.parentContext=out.partContext=nullptr;
}
static bool midiPartConcreteLayout(const unsigned char* host){
    // Factory 0x1bc7bb0 calls 0x1bc53d0; these actual constructor stores install
    // concrete main 0x5e63130 and generic/iterator +0x20 view 0x5e634e0.
    static constexpr const auto& stores = ::compat_pins::tokens.k455;
    return host&&readableNative(host+0x1bc34ad,sizeof(stores))&&
        ! compat_pins::compare(host+0x1bc34ad,stores,sizeof(stores));
}
static bool midiPartConcreteRole(BridgeUnknown* generic,const unsigned char* host){
    if(!generic||reinterpret_cast<uintptr_t>(generic)<0x20)return false;
    void* view=nullptr;void* main=nullptr;
    auto base=reinterpret_cast<unsigned char*>(generic)-0x20;
    return nativePointerAt(generic,0,&view)&&view==host+0x5f3fd10&&
        nativePointerAt(base,0,&main)&&main==host+0x5f3f960;
}
static bool midiPartExactName(BridgeUnknown* generic,const wchar_t* name){
    if(!name)return true;
    using Name=const wchar_t*(*)(void*);
    const wchar_t* actual=slot<Name>(generic,10)(generic);
    if(!actual)return false;
    for(int i=0;i<256;++i){
        if(!readableNative(actual+i,sizeof(wchar_t))||actual[i]!=name[i])return false;
        if(!name[i])return true;
    }
    return false;
}
static bool midiPartPathMatches(const MidiPartTargetSelector& selector,const int* path,int length){
    if(!selector.pathLength)return true;
    if(selector.pathLength!=length)return false;
    for(int i=0;i<length;++i)if(selector.path[i]!=path[i])return false;
    return true;
}
static void walkMidiPartTargets(BridgeUnknown* event,BridgeUnknown* ownContext,
        BridgeUnknown* parentContext,int depth,int* path,BridgeUnknown** ancestors,
        const unsigned char* host,const MidiPartTargetSelector& selector,MidiPartTargetResolution& out){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    using Context=BridgeUnknown*(*)(void*,void*);
    if(!event)return;
    if(out.walked>=midiPartResolveMaxWalk){out.truncated=true;return;}
    for(int i=0;i<depth;++i)if(ancestors[i]==event){out.cycleDetected=true;return;}
    ++out.walked;ancestors[depth]=event;
    bool nameMatch=midiPartExactName(event,selector.name);
    bool part=midiPartConcreteRole(event,host);
    if(part&&selector.observedParts){
        auto& rows=*selector.observedParts;
        // The boundary caller reserves before taking native references.
        // build 44: rows grow with the project; only an allocation failure ends the walk (refs are released by
        // the callers' leases on the normal return path).
        try{rows.emplace_back();}catch(...){out.truncated=true;return;}
        auto& row=rows.back();
        row.objectId=reinterpret_cast<uintptr_t>(event);
        row.pathLength=depth;
        std::copy_n(path,depth,row.path);
    }
    if(nameMatch&&!part&&selector.name)++out.wrongRoleNameMatches;
    if(nameMatch&&part){
        ++out.nameMatches;
        uintptr_t identity=reinterpret_cast<uintptr_t>(event);
        if(out.reported<midiPartResolveReported){
            MidiPartTargetCandidate& row=out.candidates[out.reported++];row.objectId=identity;row.pathLength=depth;
            for(int i=0;i<depth;++i)row.path[i]=path[i];
        }
        if((!selector.objectId||selector.objectId==identity)&&midiPartPathMatches(selector,path,depth)){
            ++out.selectedMatches;
            if(out.selectedMatches==1){
                out.event=event;event->addRef();
                out.parentContext=parentContext;if(parentContext)parentContext->addRef();
                out.partContext=ownContext;if(ownContext)ownContext->addRef();
                out.selectedPathLength=depth;for(int i=0;i<depth;++i)out.selectedPath[i]=path[i];
            }
        }
    }
    // A MIDI part contains notes/CC, not nested MIDI parts. Avoid descending into
    // its payload on target resolution; event enumeration follows after selection.
    if(part)return;
    BridgeUnknown* iterator=slot<Iterator>(event,28)(event);if(!iterator)return;
    if(depth>=midiPartResolveMaxDepth){out.truncated=true;iterator->release();return;}
    bool ended=false;
    for(int index=0;(size_t)index<bridge_ceiling::kChildrenPerNode;++index){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        if(out.walked>=midiPartResolveMaxWalk){out.truncated=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child){out.queryFailed=true;break;}
        BridgeUnknown* generic=nullptr;
        if(child->query(genericEventID,reinterpret_cast<void**>(&generic))==OK&&generic){
            BridgeUnknown* context=ownContext?slot<Context>(ownContext,3)(ownContext,child):nullptr;
            path[depth]=index;
            walkMidiPartTargets(generic,context,ownContext,depth+1,path,ancestors,host,selector,out);
            if(context)context->release();generic->release();
        }else{if(generic)generic->release();out.queryFailed=true;}
    }
    if(!ended)out.truncated=true;iterator->release();
}
static void resolveMidiPartTarget(BridgeUnknown* rootGeneric,BridgeUnknown* rootContext,
        const unsigned char* host,const MidiPartTargetSelector& selector,MidiPartTargetResolution& out){
    if(selector.pathLength<0||selector.pathLength>midiPartResolveMaxDepth){out.error="invalid_part_index_path";return;}
    out.layoutVerified=midiPartConcreteLayout(host);
    if(!out.layoutVerified){out.error="unsupported_concrete_midi_part_layout";return;}
    int path[midiPartResolveMaxDepth]={};BridgeUnknown* ancestors[midiPartResolveMaxDepth+1]={};
    walkMidiPartTargets(rootGeneric,rootContext,nullptr,0,path,ancestors,host,selector,out);
    if(out.truncated||out.queryFailed||out.cycleDetected){out.error="part_target_walk_incomplete";releaseMidiPartTarget(out);return;}
    if(out.selectedMatches!=1){out.error=out.selectedMatches?"multiple_midi_parts_match_use_object_id_or_index_path":"no_concrete_midi_part_matches";releaseMidiPartTarget(out);return;}
    if(!out.partContext||!out.parentContext){out.error="resolved_part_context_missing";releaseMidiPartTarget(out);return;}
    out.error=nullptr;
}
