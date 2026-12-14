// Read-only raw time coordinates of existing events, for unit calibration.
//
// Criterion 2 of time-unit-calibration-plan.md: read the numbers the HOST holds
// for a part that was created with known input values (0.0 start, 4.0 duration).
// That separates "the setter accepted 4.0" from "the host stores 4.0", and gives
// a fixed anchor to convert once the unit is known.
//
// Deliberately absent, and this is the known gap rather than an oversight:
// the note's own context. note -> part context -> slot 0x20 -> 0x28 -> 0x30 ->
// 0x38 is static evidence that has never been exercised against a live host, so
// note rows carry note_context_available=false. Reading a note through its
// part's context would almost certainly return a plausible wrong number, and a
// plausible wrong number is worse than an explicit gap.
//
// No setter, no edit aggregate, no insertion, no selection change.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_part_time                  READ ONLY: the raw start and duration the HOST holds for one
//                                      existing part named CODEX_RAW_UNIT_PART, read through a
//                                      rebuilt context chain. No payload.
//
// Note rows are enumerated but their times are NOT reported: the note context chain is unverified
// static evidence, so a note time read through it would be a plausible wrong number, which is worse
// than an explicit gap.
static const wchar_t* const partTimeProbeName=L"CODEX_RAW_UNIT_PART";

struct PartTimeFind {
    BridgeUnknown* event=nullptr;        // addRef'd on success
    BridgeUnknown* path[9]={};           // addRef'd, root first, match last
    int depth=0;                         // number of path entries
    int total=0;
    bool truncated=false;
    bool matched=false;
};

static void releasePartTimeFind(PartTimeFind& find){
    if(find.event)find.event->release();
    for(int i=0;i<find.depth;++i)if(find.path[i])find.path[i]->release();
    find.event=nullptr;find.depth=0;
}

// The path stack is explicit: the previous version tried to remember ancestors
// in a struct field that recursion never filled, which left the rebuilt context
// chain meaningless.
static void findPartTimeEvent(BridgeUnknown* event,BridgeUnknown* context,int level,PartTimeFind& find){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);
    using Next=BridgeUnknown*(*)(void*);using ChildContext=BridgeUnknown*(*)(void*,void*);
    if(find.matched||find.total>=2048||level>=8)return;
    ++find.total;
    find.path[level]=event;
    if(clipProbeNameEquals(const_cast<BridgeUnknown*>(event),partTimeProbeName)){
        // addRef now: the iterator hands out borrowed references, so the match
        // must not depend on the iterator staying alive after this returns.
        find.event=event;event->addRef();
        for(int i=0;i<=level;++i){find.path[i]->addRef();}
        find.depth=level+1;
        find.matched=true;
        return;
    }
    if(level>=7){find.truncated=true;return;}
    BridgeUnknown* iterator=slot<Iterator>(event,28)(event);
    if(!iterator)return;
    bool ended=false;int count=0;
    while(count<512&&find.total<2048){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child)break;
        ++count;
        BridgeUnknown* generic=nullptr;
        if(child->query(genericEventID,reinterpret_cast<void**>(&generic))==OK&&generic){
            bool repeats=false;
            for(int i=0;i<=level;++i)if(find.path[i]==generic)repeats=true;
            BridgeUnknown* childContext=nullptr;
            if(context&&!repeats)childContext=slot<ChildContext>(context,3)(context,child);
            findPartTimeEvent(generic,childContext,level+1,find);
            if(childContext)childContext->release();
            generic->release();
            if(find.matched){iterator->release();return;}
        }
    }
    if(!ended)find.truncated=true;
    iterator->release();
}

// Rebuild the context of the matched event from the root context, descending the
// same way the walk did, so the decimals are read through the context the setter
// used rather than a substitute. Returns an addRef'd context or null.
static BridgeUnknown* partTimeContextChain(BridgeUnknown* rootContext,PartTimeFind& find){
    using ChildContext=BridgeUnknown*(*)(void*,void*);
    if(!rootContext||find.depth<2)return nullptr;
    BridgeUnknown* current=slot<ChildContext>(rootContext,3)(rootContext,find.path[0]);
    if(!current)return nullptr;
    current->addRef();
    for(int i=1;i+1<find.depth;++i){
        BridgeUnknown* next=slot<ChildContext>(current,3)(current,find.path[i]);
        if(!next){current->release();return nullptr;}
        next->addRef();
        current->release();
        current=next;
    }
    return current;
}

static void inspectPartTime(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);using RootContext=BridgeUnknown*(*)(void*,void*);
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    using Get=double(*)(void*,void*);
    BridgeUnknown *service=nullptr,*project=nullptr,*generic=nullptr,*context=nullptr;
    PartTimeFind find;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"project_context_unavailable");return;}
    project=slot<Current>(service,5)(service);
    if(!project){service->release();controlError(f,"no_current_project");return;}
    project->addRef();
    if(project->query(genericEventID,reinterpret_cast<void**>(&generic))!=OK||!generic){
        if(generic)generic->release();project->release();service->release();
        controlError(f,"project_event_interface_unavailable");return;}
    context=slot<RootContext>(project,16)(project,nullptr);
    findPartTimeEvent(generic,context,0,find);

    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"raw_time_coordinates_of_one_existing_part\"",f);
    fprintf(f,",\"probe_name\":\"%ls\",\"walked_objects\":%d,\"walk_truncated\":%s",partTimeProbeName,find.total,find.truncated?"true":"false");
    if(!find.matched){
        fputs(",\"found\":false}",f);
        if(context)context->release();
        generic->release();project->release();service->release();return;
    }
    fputs(",\"found\":true",f);
    BridgeUnknown* chain=partTimeContextChain(context,find);
    fprintf(f,",\"path_depth\":%d,\"context_chain_rebuilt\":%s",find.depth,chain?"true":"false");
    fputs(",\"values\":[",f);
    int emitted=0;
    if(chain){
        double start=slot<Get>(find.event,20)(find.event,chain);
        double duration=slot<Get>(find.event,22)(find.event,chain);
        fprintf(f,"{\"kind\":\"part\",\"context_from\":\"rebuilt_chain\",\"start_raw\":%.17g,\"duration_raw\":%.17g}",
                start,duration);
        emitted=1;
    }
    BridgeUnknown* iterator=slot<Iterator>(find.event,28)(find.event);
    int noteChildren=0;
    if(iterator){
        while(noteChildren<64&&!slot<End>(iterator,4)(iterator)){
            BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
            if(!child)break;
            ++noteChildren;
        }
        iterator->release();
    }
    if(noteChildren){
        if(emitted)fputc(',',f);
        fputs("{\"kind\":\"note\",\"child_index\":0,\"note_context_available\":false,"
              "\"note\":\"the note context chain is unverified static evidence, so no note time is reported\"}",f);
        emitted=1;
    }
    fputs("]",f);
    fprintf(f,",\"note_children_reported\":%d",noteChildren?1:0);
    if(chain)chain->release();
    if(context)context->release();
    releasePartTimeFind(find);
    generic->release();project->release();service->release();
    fputs("}",f);
}
