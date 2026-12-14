// Read the raw time coordinates the HOST stores on part and note events.
//
// Why three descriptors matter: the transport clock is independently calibrated
// to seconds by wall-clock measurement (measure_transport_slope.py), so the
// transport position becomes a ground-truth ruler. If a musical object's raw
// value equals what the transport would read after spanning that object, the
// object is in the same unit; if it is a tempo-scaled multiple, it is in beats.
// One descriptor alone cannot decide this, because "seconds" and "beats at
// exactly 60 BPM" are numerically identical.
//
// The note context is obtained the way the round-trip-verified write path
// obtained it (root -> track -> part -> note), so it is not a substitute: that
// exact chain already accepted 0.5/1.0 and read them back.
//
// Read-only: no setter, no edit aggregate, no insertion, no selection change.
struct TimeDescriptorFind {
    BridgeUnknown* path[8]={};   // addRef'd: track, part, note, ... in order
    int depth=0;
    int total=0;
    bool truncated=false;
    bool trackFound=false, partFound=false, noteFound=false;
};

static void releaseTimeFind(TimeDescriptorFind& find){
    for(int i=0;i<find.depth;++i)if(find.path[i])find.path[i]->release();
    find.depth=0;
}

// Find a chain of display names: at each name, iterate this element's children
// and descend into the one whose name matches.
//
// An earlier version compared the incoming element against the target name at
// entry, which only ever worked for a single-name search (the root's child was
// examined by luck). For a two-name chain it compared the project itself against
// the track name and returned without walking anything, reporting found=false
// while looking like a successful "no such object".
static void descendTimeFind(BridgeUnknown* event,BridgeUnknown* context,int level,
                            const wchar_t* const* wanted,int wantedCount,TimeDescriptorFind& find){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);
    using Next=BridgeUnknown*(*)(void*);using ChildContext=BridgeUnknown*(*)(void*,void*);
    if(find.depth>=wantedCount||find.total>=4096||level>=8)return;
    BridgeUnknown* iterator=slot<Iterator>(event,28)(event);
    if(!iterator)return;
    bool ended=false;int count=0;
    while(count<512&&find.depth<wantedCount&&find.total<4096){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child)break;
        ++count;
        BridgeUnknown* generic=nullptr;
        if(child->query(genericEventID,reinterpret_cast<void**>(&generic))!=OK||!generic)continue;
        ++find.total;
        BridgeUnknown* childContext=nullptr;
        if(context)childContext=slot<ChildContext>(context,3)(context,child);
        // Ownership: a matched generic is moved into path[]. An unmatched one is
        // released here. Either way the QI reference is accounted for exactly
        // once, and path[] holds the only surviving references.
        bool added=false;
        if(clipProbeNameEquals(generic,wanted[find.depth])){
            find.path[find.depth]=generic;
            ++find.depth;
            added=true;
            if(find.depth<wantedCount)descendTimeFind(generic,childContext,level+1,wanted,wantedCount,find);
        }
        if(childContext)childContext->release();
        if(!added)generic->release();
    }
    if(!ended&&find.depth<wantedCount)find.truncated=true;
    iterator->release();
}

// Walk down the path and rebuild each element's context, exactly as the create
// path did. Returns an addRef'd context for the deepest element, or null.
static BridgeUnknown* timeFindContext(BridgeUnknown* rootContext,TimeDescriptorFind& find){
    using ChildContext=BridgeUnknown*(*)(void*,void*);
    if(!rootContext||!find.depth)return nullptr;
    BridgeUnknown* current=slot<ChildContext>(rootContext,3)(rootContext,find.path[0]);
    if(!current)return nullptr;
    current->addRef();
    for(int i=1;i<find.depth;++i){
        BridgeUnknown* next=slot<ChildContext>(current,3)(current,find.path[i]);
        if(!next){current->release();return nullptr;}
        next->addRef();
        current->release();
        current=next;
    }
    return current;
}

static void inspectTimeDescriptors(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);using RootContext=BridgeUnknown*(*)(void*,void*);
    using Get=double(*)(void*,void*);
    BridgeUnknown *service=nullptr,*project=nullptr,*projectEvent=nullptr,*rootContext=nullptr;
    TimeDescriptorFind partFind,noteFind;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"project_context_unavailable");return;}
    project=slot<Current>(service,5)(service);
    if(!project){service->release();controlError(f,"no_current_project");return;}
    project->addRef();
    if(project->query(genericEventID,reinterpret_cast<void**>(&projectEvent))!=OK||!projectEvent){
        project->release();service->release();controlError(f,"project_event_interface_unavailable");return;}
    rootContext=slot<RootContext>(project,16)(project,nullptr);

    // 1. The part, addressed by track display name then part display name.
    if(rootContext){
        const wchar_t* trackPath[2]={L"CODEX_MIDI_RAW_PROBE_21848_1791713245372599700",L"CODEX_RAW_UNIT_PART"};
        descendTimeFind(projectEvent,rootContext,0,trackPath,2,partFind);
        // The note is only reachable through the PART's context, so the part
        // context must exist before the note search can run at all.
        if(partFind.depth==2){
            BridgeUnknown* partCtx=timeFindContext(rootContext,partFind);
            if(partCtx){
                const wchar_t* notePath[1]={L"音符"};
                descendTimeFind(partFind.path[1],partCtx,0,notePath,1,noteFind);
                partCtx->release();
            }
        }
    }

    NativeTransportState transport;
    const char* transportError=nullptr;
    bool transportOk=readNativeTransport(transport,&transportError);

    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"raw_time_descriptors_for_calibration\"",f);
    fprintf(f,",\"walked_objects\":%d,\"walk_truncated\":%s",partFind.total+noteFind.total,
            (partFind.truncated||noteFind.truncated)?"true":"false");

    fputs(",\"descriptors\":[",f);
    int emitted=0;
    if(transportOk){
        fprintf(f,"{\"kind\":\"transport_position\",\"context_from\":\"host_transport_api\","
                  "\"position_raw\":%.17g,\"unit_note\":\"calibrated_against_wall_clock_elsewhere\"}",
                transport.position);
        emitted=1;
    }
    // One context instance for the part, kept alive until the note has been read
    // through it: releasing it first would leave the note read with a dangling
    // context, which is the kind of defect that yields a plausible-looking number.
    BridgeUnknown* partCtx=timeFindContext(rootContext,partFind);
    if(partCtx){
        double start=slot<Get>(partFind.path[1],20)(partFind.path[1],partCtx);
        double duration=slot<Get>(partFind.path[1],22)(partFind.path[1],partCtx);
        if(emitted)fputc(',',f);
        fprintf(f,"{\"kind\":\"part\",\"context_from\":\"rebuilt_chain\",\"path_depth\":%d,"
                  "\"start_raw\":%.17g,\"duration_raw\":%.17g}",partFind.depth,start,duration);
        emitted=1;
    }
    // The note is read through the context chain the verified write path used:
    // rootContext -> track -> part -> note, descending step by step.
    //
    // Rebuilding a context from the tree structure is NOT the same chain. An
    // earlier attempt reused the part context obtained by descending
    // rootContext -> part and then asked it for the note's child context; that
    // returned nothing, because a part reached structurally from the root is not
    // the part context a track yields. Two contexts can denote "the part" and
    // still be different objects.
    BridgeUnknown* noteCtx=nullptr;
    if(noteFind.depth==1&&partFind.depth==2){
        using ChildContext=BridgeUnknown*(*)(void*,void*);
        BridgeUnknown* trackCtx=nullptr,*partCtx2=nullptr;
        if(rootContext)trackCtx=slot<ChildContext>(rootContext,3)(rootContext,partFind.path[0]);
        if(trackCtx){
            trackCtx->addRef();
            partCtx2=slot<ChildContext>(trackCtx,3)(trackCtx,partFind.path[1]);
            if(partCtx2){
                partCtx2->addRef();
                noteCtx=slot<ChildContext>(partCtx2,3)(partCtx2,noteFind.path[0]);
                if(noteCtx)noteCtx->addRef();
            }
        }
        if(partCtx2)partCtx2->release();
        if(trackCtx)trackCtx->release();
    }
    if(noteCtx){
        double start=slot<Get>(noteFind.path[0],20)(noteFind.path[0],noteCtx);
        double duration=slot<Get>(noteFind.path[0],22)(noteFind.path[0],noteCtx);
        if(emitted)fputc(',',f);
        fprintf(f,"{\"kind\":\"note\",\"context_from\":\"root->track->part->note\",\"own_context\":true,"
                  "\"start_raw\":%.17g,\"duration_raw\":%.17g}",start,duration);
        emitted=1;
    }else{
        if(emitted)fputc(',',f);
        fputs("{\"kind\":\"note\",\"own_context\":false,"
              "\"note\":\"the root->track->part->note context step did not resolve; no note time reported\"}",f);
        emitted=1;
    }
    fputs("]",f);
    fprintf(f,",\"part_found\":%s,\"note_found\":%s,\"transport_ok\":%s",
            partFind.depth==2?"true":"false",noteFind.depth==1?"true":"false",transportOk?"true":"false");
    if(!transportOk&&transportError)fprintf(f,",\"transport_error\":\"%s\"",transportError);
    if(noteCtx)noteCtx->release();
    if(partCtx)partCtx->release();
    if(rootContext)rootContext->release();
    releaseTimeFind(partFind);releaseTimeFind(noteFind);
    projectEvent->release();project->release();service->release();
    fputs("}",f);
}
