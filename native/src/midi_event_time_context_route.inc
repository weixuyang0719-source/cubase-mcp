// Include after midi_notes_read.inc; standalone readonly route candidate.
#include "midi_event_time_context_probe.inc"
static void inspectMidiTimeContext(FILE* f,const char* argument){
    MidiNoteReadArgument options;
    if(!midiNoteReadArgument(argument,&options)){controlError(f,options.error?options.error:"invalid_argument");return;}
    if(!(options.hasPart||options.hasPartId||options.hasPartPath)){controlError(f,"explicit_part_selector_required");return;}
    wchar_t name[1024]={};
    if(options.hasPart&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,options.part,-1,name,1024)<=0){controlError(f,"part_name_not_utf8");return;}
    BridgeUnknown* project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
    BridgeUnknown* generic=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&generic))!=OK||!generic){if(generic)generic->release();project->release();controlError(f,"project_event_interface_unavailable");return;}
    using RootContext=BridgeUnknown*(*)(void*,void*);
    BridgeUnknown* rootContext=slot<RootContext>(project,16)(project,nullptr);
    MidiPartTargetSelector selector;selector.name=options.hasPart?name:nullptr;selector.objectId=options.partId;
    selector.pathLength=options.partPathLength;for(int i=0;i<selector.pathLength;++i)selector.path[i]=options.partPath[i];
    MidiCensusFind find;findMidiCensusEventSelected(generic,rootContext,selector,find);
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"project_touched\":false,\"setter_called\":false,\"owner_method_called\":false,\"aggregate_created\":false,\"edit_effect\":\"not_attempted\"",find.matched?"true":"false");
    emitMidiPartResolution(f,find);
    auto host=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    auto parent=probeMidiTimeContext(find.parentContext,host);auto part=probeMidiTimeContext(find.partContext,host);
    fputs(",\"contexts\":{",f);emitMidiTimeContextProbe(f,"parent_context_for_part_time",parent);fputc(',',f);emitMidiTimeContextProbe(f,"part_context_for_child_time",part);
    fputs("},\"time_setter_class\":\"MEditContext\",\"field_setter_class\":\"MContext\",\"transaction_verified\":false}",f);
    releaseMidiCensusFind(find);if(rootContext)rootContext->release();generic->release();project->release();
}
