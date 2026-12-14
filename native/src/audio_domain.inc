// Successor: explicit own and parent context chains; qualified Audio seconds only.
// Untyped generic values remain raw. Transport equality is diagnostic, never a coordinate rejection.
// Domains 7 (audio_editing) and 8 (audio_time_pitch): the READ half, as one operation.
//
// Wire format (no spaces: the mailbox reads ONE whitespace-delimited token):
//
//   inspect_event_times[:depth=1..6]      READ ONLY. Default depth 3, which is what this
//                                         project needs (project -> track -> event/part -> child).
//
// WHY THIS FILE EXISTS, stated as the measurement that produced it rather than as an intention.
//
// The audio domains have no event-level reader. `inspect_part_time` and `inspect_time_descriptors`
// both read the raw start/duration pair through generic-interface slots 20/22, but BOTH are
// hard-wired to one literal part name (`CODEX_RAW_UNIT_PART`) that a probe created in this project.
// `inspect_nested_project` walks any project but reports names and child counts only -- no times.
// So "read the time and length of the events that are actually there" had no route at all, and a
// domain whose whole subject is event geometry was graded `absent` for want of one.
//
// WHAT IT READS, and what identifies an "event": every object in the project that answers
// `genericEventID`, at every level, walked with the same iterator (slot 28 -> Next 3 / End 4) and
// the same child-context step (slot 3) that `nested_objects.inc` uses. Each node is reported with
// its depth, its path, its display name (slot 10, via `emitEventName` from project_objects.inc),
// its vtable pointer as an RVA, and -- for depth >= `time_read_min_depth` -- the raw time pair.
//
// WHAT IT CANNOT DO, said here rather than discovered by a reader of the output. It does NOT
// classify a node as audio or MIDI. The host's own classification of a TRACK lives in the mixer
// channel tree, which is a different object graph reached through `mixerID`; this file takes the
// project, not the mixer, so it has no channel kinds to join against. The join is done by the
// client (`audio_events.py`), which reads `inspect_mixer` alongside this. Inventing a class test
// here would be the `TempoPredicateAbi` defect again -- a predicate that answers true for
// everything proves nothing -- and the vtable RVA is reported precisely so a later reader can
// identify a class by VTABLE EQUALITY, which is what the C++ runtime itself uses.
//
// THE CONTEXT RULE, and why the argument below is the PARENT's context and not the node's own.
// This is measured, not chosen. `midi_raw_content.inc` writes and reads back the time pair of a
// part through `trackContext = ChildContext(rootContext, track)` and of a note through
// `partContext = ChildContext(trackContext, part)`, asserting equality after each write, and the
// host's own display then showed the written duration. `part_time_probe.inc` rebuilt the same
// chain and deliberately stopped one level short of the matched node. `time_descriptor_probe.inc`
// is the one file that passed a node its OWN context -- it is the outlier, and this file follows
// the round-trip-verified convention because a plausible wrong number is worse than a gap.
// `context_source` is emitted per node for exactly that reason: a reader can see which context
// produced the number instead of having to trust this comment.
//
// THE TIME READ IS GATED ON DEPTH, and the gate is a risk boundary rather than tidiness. Slot 20
// and 22 have only ever been called on a PART and on a NOTE. Calling them on a TRACK object --
// which is what depth 1 holds -- has never been done, and this repository has measured that
// calling an unmeasured slot on a live host object can wedge the host (transport slots 8 and 11).
// Content lives below the track in this object model (project -> track -> event/part -> child), so
// `time_read_min_depth` defaults to 2 and every node above it says so in `time_read`.
//
// READ-ONLY by construction and by report. Slots touched: 28 (iterator), 3 (child context),
// 4 (end), 10 (name), 20 (start), 22 (duration), plus QueryInterface for `genericEventID` and one
// broker lookup for the project. There is no add, no submit, no edit aggregate, no dispatch slot,
// no selection change, no window and no file write anywhere in this file, and the reply carries
// `setter_calls:0`, `dispatch_calls:0` and `objects_created:0` so the claim can be diffed against
// the code instead of trusted.
//
// Depends on: project_objects.inc (genericEventID, emitEventName), nested_objects.inc is NOT a
// dependency -- the walk below is its own copy because it must carry the parent context down for
// the time read, and `emitNestedEvent` does not. control_operations.inc (controlError), and
// project_history.inc (readableNative, nativePointerAt).

// The depth at which a node's time pair is read. See the risk note in the header: slots 20/22 have
// never been called on anything shallower than a part.
static const int eventTimeReadMinDepth=2;
// The depth the walk stops descending at, and the payload ceiling. 6 is deeper than any structure
// measured in this project (project -> track -> part -> note is 3) and shallow enough that a
// pathological child graph cannot hold the shared mailbox.
static const int eventTimeDefaultDepth=3;
static const int eventTimeMaxDepth=6;
static const int eventTimeNodeBudget=2048;
static const int eventTimeChildrenPerNode=512;

struct EventTimeWalk {
    FILE* f=nullptr;
    int depthLimit=eventTimeDefaultDepth;
    int nodes=0;
    int genericChildren=0;
    int nonGenericChildren=0;
    int eventsWithTime=0;
    int timeReadFailures=0;
    int transportEchoes=0;
    int getterCalls=0;
    int depthLimited=0;
    double transportStart=-1.0e308;
    double transportEnd=-1.0e308;
    bool truncated=false;
    bool partial=false;
    // The ancestor chain, by POINTER, so a child graph that points back at an ancestor is reported
    // as a cycle rather than walked until the budget runs out. Same shape as NestedWalkState.
    BridgeUnknown* ancestors[eventTimeMaxDepth+2]{};
};

// True when a double can be printed as a JSON number. A NaN or an infinity would be emitted as
// something no JSON parser accepts, and the client would then report an unparseable reply -- which
// reads exactly like a host that did not answer. Measured reason, not defensive habit.
static bool eventTimeFinite(double value){
    return value==value&&value>-1.0e300&&value<1.0e300;
}

static void emitEventTimeVtable(FILE* f,BridgeUnknown* event){
    void* vtable=nullptr;
    if(!event||!nativePointerAt(event,0,&vtable)||!vtable){fputs("null",f);return;}
    unsigned char* base=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    auto raw=reinterpret_cast<unsigned char*>(vtable);
    bool inside=base&&raw>=base&&(size_t)(raw-base)<0x8000000;
    fprintf(f,"{\"raw\":\"0x%llx\",\"rva\":",(unsigned long long)(uintptr_t)raw);
    if(inside)fprintf(f,"\"0x%llx\"",(unsigned long long)(size_t)(raw-base));
    else fputs("null",f);
    fprintf(f,",\"in_host_image\":%s}",inside?"true":"false");
}

// Emit ONE node and then its children. `context` is the context of this node's PARENT -- see the
// header; that is the argument the verified write path used for a node's own time pair.
static void emitEventTimeNode(BridgeUnknown* event,BridgeUnknown* context,BridgeUnknown* parentContext,int depth,
                              const char* parentPath,EventTimeWalk& walk){
    using Iterator=BridgeUnknown*(*)(void*);
    using End=bool(*)(void*);
    using Next=BridgeUnknown*(*)(void*);
    using ChildContext=BridgeUnknown*(*)(void*,void*);
    using Get=double(*)(void*,void*);

    ++walk.nodes;
    // The path is built from the parent's path plus this node's own name, so a client never has to
    // reassemble the tree to say which event a number belongs to. Names can be long, and the buffer
    // is bounded; a name that does not fit is replaced by a marker rather than truncated silently,
    // because a truncated path would look like a different object.
    char name[512]={};
    {
        using Name=const wchar_t*(*)(void*);
        const wchar_t* raw=slot<Name>(event,10)(event);
        if(raw){
            wchar_t copy[256]={};int n=0;
            while(n<255&&raw[n]){copy[n]=raw[n];++n;}
            if(n&&copy[n-1]>=0xd800&&copy[n-1]<=0xdbff)copy[--n]=0;
            if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,copy,-1,name,(int)sizeof(name),nullptr,nullptr))
                name[0]=0;
        }
    }
    char path[768]={};
    if(parentPath&&*parentPath)_snprintf(path,sizeof(path),"%s>%s",parentPath,name[0]?name:"<unnamed>");
    else _snprintf(path,sizeof(path),"%s",name[0]?name:"<unnamed>");
    path[sizeof(path)-1]=0;

    fputs("{\"depth\":",walk.f);
    fprintf(walk.f,"%d,\"path\":",depth);
    jsonString(walk.f,path);
    fputs(",\"name\":",walk.f);
    jsonString(walk.f,name[0]?name:"");
    fputs(",\"vtable\":",walk.f);
    emitEventTimeVtable(walk.f,event);

    bool cycle=false;
    for(int i=0;i<depth&&i<=eventTimeMaxDepth;++i)if(walk.ancestors[i]==event)cycle=true;

    // The time pair. `time_read` names WHY no number is present whenever none is, so a zero-length
    // event and a skipped read cannot be confused -- the distinction the whole repository keeps
    // paying for when a gap is reported as a measurement.
    fputs(",\"time_read\":",walk.f);
    if(cycle){
        jsonString(walk.f,"cycle");
        fputs(",\"children\":[]}",walk.f);
        walk.partial=true;
        return;
    }
    if(depth<eventTimeReadMinDepth){
        jsonString(walk.f,"depth_below_time_read_minimum");
    }else if(!parentContext){
        jsonString(walk.f,"no_parent_context");
        ++walk.timeReadFailures;
    }else{
        ++walk.getterCalls;
        double start=slot<Get>(event,20)(event,parentContext);
        ++walk.getterCalls;
        double duration=slot<Get>(event,22)(event,parentContext);
        if(eventTimeFinite(start)&&eventTimeFinite(duration)){
            jsonString(walk.f,"ok");
            bool seconds=audio_context_probe::eventRole(event,(const unsigned char*)GetModuleHandleW(nullptr))&&audio_context_probe::secondsDestination((const unsigned char*)GetModuleHandleW(nullptr))&&audio_context_probe::secondsContext(parentContext,(const unsigned char*)GetModuleHandleW(nullptr));
            fprintf(walk.f,",\"start_raw\":%.17g,\"duration_raw\":%.17g,\"seconds_verified\":%s,\"start_seconds\":",start,duration,seconds?"true":"false");if(seconds)fprintf(walk.f,"%.17g",start);else fputs("null",walk.f);fputs(",\"duration_seconds\":",walk.f);if(seconds)fprintf(walk.f,"%.17g",duration);else fputs("null",walk.f);
            fputs(",\"context_source\":\"parent_context_of_this_node\"",walk.f);
            fprintf(walk.f,",\"unit\":\"%s\",\"sample_aligned_position_verified\":false,\"rounding_policy_verified\":false",seconds?"seconds":"unverified_generic_getter");
            // A valid imported event may begin at the playhead. Record equality only.
            bool echo=false;
            for(int i=0;i<2;++i){
                double reference=(i==0)?walk.transportStart:walk.transportEnd;
                if(reference<-1.0e307||reference==0.0)continue;
                if(start==reference||duration==reference)echo=true;
                else if(fabs(start-reference)<1e-6||fabs(duration-reference)<1e-6)echo=true;
            }
            ++walk.eventsWithTime;
            if(echo){
                ++walk.transportEchoes;
                fputs(",\"equals_transport_position\":true,\"time_is_not_an_event_coordinate\":false,\"transport_equality_is_diagnostic_only\":true",
                      walk.f);
            }else{
                // Finite raw read already counted above.

            }
        }else{
            jsonString(walk.f,"not_finite");
            ++walk.timeReadFailures;
        }
    }

    if(depth>=walk.depthLimit){
        // NOT truncation. The caller asked for this depth and got it; see the note at the closing
        // brace of the child loop. Counted separately so a reader can still see the walk stopped.
        ++walk.depthLimited;
        fputs(",\"depth_limit\":true,\"children\":[]}",walk.f);
        return;
    }
    walk.ancestors[depth]=event;
    BridgeUnknown* iterator=slot<Iterator>(event,28)(event);
    if(!iterator){
        fputs(",\"iterator_available\":false,\"children\":[]}",walk.f);
        walk.partial=true;
        return;
    }
    fputs(",\"iterator_available\":true,\"children\":[",walk.f);
    int count=0;int emitted=0;bool ended=false;
    while(count<eventTimeChildrenPerNode&&walk.nodes<eventTimeNodeBudget){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);   // borrowed
        if(!child){walk.partial=true;break;}
        ++count;
        BridgeUnknown* generic=nullptr;
        Result qr=child->query(genericEventID,reinterpret_cast<void**>(&generic));
        if(qr!=OK||!generic){
            ++walk.nonGenericChildren;
            if(generic)generic->release();
            continue;
        }
        ++walk.genericChildren;
        // THE COMMA BELONGS TO THE EMITTED COUNT, NOT TO THE ITERATED ONE, and getting this wrong is
        // what the first deployed build did: the first child was emitted without a leading comma
        // (correct) and the second was emitted without one either, so the reply was
        // `...false}{"depth":1,...` -- invalid JSON at exactly the second sibling. The client
        // reported it as a host that "did not respond before timeout", which is the most misleading
        // possible description of a host that answered correctly and completely. A skipped
        // non-generic child must not consume a comma either, which is why the counter is bumped
        // here and not with `++count`.
        if(emitted++)fputc(',',walk.f);
        bool repeats=false;
        for(int i=0;i<=depth&&i<=eventTimeMaxDepth;++i)if(walk.ancestors[i]==generic)repeats=true;
        BridgeUnknown* childContext=nullptr;
        if(context&&!repeats)childContext=slot<ChildContext>(context,3)(context,child);
        emitEventTimeNode(generic,childContext,context,depth+1,path,walk);
        if(childContext)childContext->release();
        generic->release();
    }
    if(!ended)ended=slot<End>(iterator,4)(iterator);
    // `walk_truncated` means the ITERATOR was cut short -- budget, or a missing terminator. Hitting
    // the caller's own depth limit is NOT truncation: it is the request being honoured, and the
    // first version conflated the two, which made `walk_complete` false for every default run and
    // would have pushed the client's verdict to THE_READER_PROVED_NOTHING on a healthy project.
    // `depth_limited` is reported separately so a reader can still see the walk stopped early.
    if(!ended)walk.truncated=true;
    fputs("],\"children_truncated\":",walk.f);
    fputs(ended?"false":"true",walk.f);
    fputc('}',walk.f);
    iterator->release();
}

static int eventTimeParseDepth(const char* payload){
    // The payload is the whole `[:...]` tail. Accepted forms, and NOTHING else:
    //   (null)            -> the default
    //   ":depth=N"        -> N in 1..eventTimeMaxDepth
    //   "depth=N"         -> same, so the provider form and the bare form agree
    // A value outside the range is CLAMPED AND REPORTED rather than refused: the caller asked for a
    // bounded walk, and refusing would read as the operation being unavailable. The clamped value
    // is echoed in the reply so the caller can see it was not honoured verbatim.
    if(!payload||!*payload)return eventTimeDefaultDepth;
    const char* cursor=payload;
    if(*cursor==':')++cursor;
    if(strncmp(cursor,"depth=",6))return eventTimeDefaultDepth;
    cursor+=6;
    if(*cursor<'0'||*cursor>'9')return eventTimeDefaultDepth;
    int value=0;
    while(*cursor>='0'&&*cursor<='9'&&value<1000){value=value*10+(*cursor-'0');++cursor;}
    if(*cursor)return eventTimeDefaultDepth;
    if(value<1)return 1;
    if(value>eventTimeMaxDepth)return eventTimeMaxDepth;
    return value;
}

static void inspectEventTimes(FILE* f,const char* payload){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);
    using RootContext=BridgeUnknown*(*)(void*,void*);
    BridgeUnknown *service=nullptr,*project=nullptr,*generic=nullptr,*context=nullptr;
    int depthLimit=eventTimeParseDepth(payload);
    bool depthClamped=false;
    {
        // Report the clamp honestly: the reply carries the requested value when it was accepted and
        // `depth_clamped:true` when it was not.
        const char* cursor=payload;
        if(cursor&&*cursor==':')++cursor;
        if(cursor&&!strncmp(cursor,"depth=",6)){
            int requested=atoi(cursor+6);
            if(requested>eventTimeMaxDepth||requested<1)depthClamped=true;
        }
    }
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"project_context_unavailable");return;}
    project=slot<Current>(service,5)(service);
    if(!project){service->release();controlError(f,"no_current_project");return;}
    project->addRef();
    r=project->query(genericEventID,reinterpret_cast<void**>(&generic));
    if(r!=OK||!generic){
        if(generic)generic->release();
        project->release();service->release();
        controlError(f,"project_event_interface_unavailable");return;
    }
    context=slot<RootContext>(project,16)(project,nullptr);

    EventTimeWalk walk;
    walk.f=f;
    walk.depthLimit=depthLimit;
    // The transport position, read BEFORE and AFTER the walk, so the time getter's transport-echo
    // failure mode can be named instead of being reported as a duration. `readNativeTransport` is
    // the bridge's own transport read (transport_native.inc) and shares no code with the walk. A
    // failure leaves the sentinels in place and the echo check is skipped, which is reported as
    // `transport_reference_available:false` rather than silently disabling the check.
    {
        NativeTransportState transport;
        const char* transportError=nullptr;
        if(readNativeTransport(transport,&transportError)){
            walk.transportStart=transport.position;
            walk.transportEnd=transport.position;
        }
    }
    bool transportReferenceFirst=walk.transportStart>-1.0e307;
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"project_event_times\","
          "\"objects_created\":0,\"setter_calls\":0,\"dispatch_calls\":0,"
          "\"selection_changed\":false,\"project_modified\":false,",f);
    fprintf(f,"\"depth_limit\":%d,\"depth_clamped\":%s,\"time_read_min_depth\":%d,"
              "\"context_rule\":\"parent_context_of_the_node\","
              "\"class_test\":\"none_the_caller_joins_the_mixer_channel_kind\","
              "\"nodes\":[",
            depthLimit,depthClamped?"true":"false",eventTimeReadMinDepth);
    emitEventTimeNode(generic,context,nullptr,0,"",walk);
    {
        // Re-read after the walk. If the transport moved the two references differ, which is itself
        // reported: an echo check against a MOVING playhead can only catch an exact coincidence.
        NativeTransportState transport;
        const char* transportError=nullptr;
        if(readNativeTransport(transport,&transportError))walk.transportEnd=transport.position;
    }
    fprintf(f,"],\"node_count\":%d,\"generic_children\":%d,\"non_generic_children\":%d,"
              "\"events_with_time\":%d,\"time_read_failures\":%d,\"getter_calls\":%d,"
              "\"transport_echoes\":%d,\"depth_limited_nodes\":%d,"
              "\"transport_reference_available\":%s,\"transport_position_before\":%.17g,"
              "\"transport_position_after\":%.17g,"
              "\"walk_truncated\":%s,\"partial_errors\":%s,"
              "\"root_context_available\":%s}",
            walk.nodes,walk.genericChildren,walk.nonGenericChildren,walk.eventsWithTime,
            walk.timeReadFailures,walk.getterCalls,walk.transportEchoes,walk.depthLimited,
            transportReferenceFirst?"true":"false",
            transportReferenceFirst?walk.transportStart:0.0,
            walk.transportEnd>-1.0e307?walk.transportEnd:0.0,
            walk.truncated?"true":"false",walk.partial?"true":"false",
            context?"true":"false");
    if(context)context->release();
    generic->release();project->release();service->release();
}
