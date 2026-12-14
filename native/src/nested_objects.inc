// Depends on project_objects.inc. All objects stay on the existing host callback.
// Static ABI evidence: nested-context-findings.md. No timeline or edit calls.
struct NestedWalkState {
    BridgeUnknown* ancestors[9]{};
    int total=0;
    bool truncated=false, partial=false;
};
static void emitNestedEvent(FILE* f,BridgeUnknown* event,BridgeUnknown* context,int depth,NestedWalkState& state){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);
    using Next=BridgeUnknown*(*)(void*);using ChildContext=BridgeUnknown*(*)(void*,void*);
    ++state.total;
    fprintf(f,"{\"depth\":%d,\"display_name\":",depth);emitEventName(f,event);
    bool cycle=false;for(int i=0;i<depth;++i)if(state.ancestors[i]==event)cycle=true;
    if(cycle){state.partial=true;fputs(",\"cycle\":true,\"children\":[]}",f);return;}
    state.ancestors[depth]=event;
    fprintf(f,",\"context_available\":%s",context?"true":"false");
    if(depth>=8){state.truncated=true;fputs(",\"depth_limit\":true,\"children\":[]}",f);return;}
    BridgeUnknown* iterator=slot<Iterator>(event,28)(event);
    if(!iterator){fputs(",\"iterator_available\":false,\"children\":[]}",f);return;}
    fputs(",\"iterator_available\":true,\"children\":[",f);
    int count=0;bool ended=false;
    while(count<512&&state.total<2048){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator); // borrowed
        if(count++)fputc(',',f);
        BridgeUnknown* generic=nullptr;
        Result qr=child?child->query(genericEventID,reinterpret_cast<void**>(&generic)):NO_INTERFACE;
        if(qr!=OK||!generic){
            ++state.total;state.partial=true;
            fputs("{\"generic_event_supported\":false}",f);
            if(generic)generic->release();continue;
        }
        bool repeats=false;for(int i=0;i<=depth;++i)if(state.ancestors[i]==generic)repeats=true;
        BridgeUnknown* nestedContext=nullptr;
        if(context&&!repeats&&depth+1<8)nestedContext=slot<ChildContext>(context,3)(context,child);
        emitNestedEvent(f,generic,nestedContext,depth+1,state);
        if(nestedContext)nestedContext->release();generic->release();
    }
    if(!ended)ended=slot<End>(iterator,4)(iterator);
    if(!ended)state.truncated=true;
    fprintf(f,"],\"children_truncated\":%s}",ended?"false":"true");
    iterator->release();
}
static void inspectNestedProjectObjects(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);using RootContext=BridgeUnknown*(*)(void*,void*);
    BridgeUnknown *service=nullptr,*project=nullptr,*generic=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"project_context_unavailable");return;}
    project=slot<Current>(service,5)(service);
    if(!project){service->release();controlError(f,"no_current_project");return;}
    project->addRef();r=project->query(genericEventID,reinterpret_cast<void**>(&generic));
    if(r!=OK||!generic){if(generic)generic->release();project->release();service->release();controlError(f,"project_event_interface_unavailable");return;}
    BridgeUnknown* context=slot<RootContext>(project,16)(project,nullptr);
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"bounded_nested_project_objects\",\"persistent_ids\":false,\"root\":",f);
    NestedWalkState state;emitNestedEvent(f,generic,context,0,state);
    fprintf(f,",\"entry_count_including_root\":%d,\"truncated\":%s,\"partial_errors\":%s}",state.total,state.truncated?"true":"false",state.partial?"true":"false");
    if(context)context->release();generic->release();project->release();service->release();
}
