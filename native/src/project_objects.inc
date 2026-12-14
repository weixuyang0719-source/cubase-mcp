// First-level discovery only. ABI and ownership: project-events-deep.md.
static const UID genericEventID={0x9f,0x99,0x6f,0x7a,0xbc,0xbd,0xcc,0x4b,0xac,0x40,0x3d,0xab,0xac,0xe8,0xa1,0x71};
static const UID trackCompatibleID={0xeb,0x20,0xc8,0x2f,0x93,0xdc,0x1b,0x44,0x98,0x51,0xef,0x4f,0x32,0x12,0xb0,0x68};
static void emitEventName(FILE* f,BridgeUnknown* event){
    using Name=const wchar_t*(*)(void*);
    const wchar_t* name=slot<Name>(event,10)(event);
    if(!name){fputs("null",f);return;}
    wchar_t copy[256]={};int n=0;
    while(n<255&&name[n]){copy[n]=name[n];++n;}
    // A truncated UTF16 surrogate pair must not produce invalid UTF8.
    if(n&&copy[n-1]>=0xd800&&copy[n-1]<=0xdbff)copy[--n]=0;
    char utf8[1024]={};
    if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,copy,-1,utf8,1024,nullptr,nullptr)){fputs("null",f);return;}
    emitUtf8(f,utf8);
}
static void inspectProjectObjects(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Current=BridgeUnknown*(*)(void*);using Iterator=BridgeUnknown*(*)(void*);
    using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    BridgeUnknown *context=nullptr,*project=nullptr,*event=nullptr,*iterator=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&context));
    if(r!=OK||!context){if(context)context->release();controlError(f,"project_context_unavailable");return;}
    project=slot<Current>(context,5)(context);
    if(!project){context->release();controlError(f,"no_current_project");return;}
    project->addRef();
    r=project->query(genericEventID,reinterpret_cast<void**>(&event));
    if(r!=OK||!event){if(event)event->release();project->release();context->release();controlError(f,"project_event_interface_unavailable");return;}
    iterator=slot<Iterator>(event,28)(event);
    if(!iterator){event->release();project->release();context->release();controlError(f,"project_iterator_unavailable");return;}
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"project_root_first_level\",\"persistent_ids\":false,\"root_display_name\":",f);
    emitEventName(f,event);fputs(",\"objects\":[",f);
    int count=0;bool ended=false,partial=false;
    while(count<512){
        if(slot<End>(iterator,4)(iterator)){ended=true;break;}
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator); // borrowed; never release this pointer
        if(count)fputc(',',f);fprintf(f,"{\"index\":%d",count++);
        if(!child){partial=true;fputs(",\"error\":\"null_iterator_element\"}",f);continue;}
        BridgeUnknown *childEvent=nullptr,*track=nullptr;
        Result er=child->query(genericEventID,reinterpret_cast<void**>(&childEvent));
        Result tr=child->query(trackCompatibleID,reinterpret_cast<void**>(&track));
        fprintf(f,",\"generic_event_supported\":%s,\"track_interface_supported\":%s,\"display_name\":",er==OK&&childEvent?"true":"false",tr==OK&&track?"true":"false");
        if(er==OK&&childEvent)emitEventName(f,childEvent);else fputs("null",f);
        fputc('}',f);
        if(track)track->release();if(childEvent)childEvent->release();
    }
    if(!ended)ended=slot<End>(iterator,4)(iterator);
    fprintf(f,"],\"entry_count\":%d,\"truncated\":%s,\"partial_errors\":%s}",count,ended?"false":"true",partial?"true":"false");
    iterator->release();event->release();project->release();context->release();
}
