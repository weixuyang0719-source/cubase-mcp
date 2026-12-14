#include "bridge-edit-ambient.hpp"
// Candidate only. Include after project_rename_probe.inc. No deployment implied.
// Factory/insert effects are verified by fresh project enumeration; never blind-Undo.
//
// `usable` counts tracks a CONTENT probe can attach to: a track whose display name
// starts with one of the probe prefixes this toolchain creates. It replaces a
// check for a track called LLM_TEST, which broke when the user renamed that track.
//
// A class-based test was tried first (MMidiTrack/MInstrumentTrack through the
// native predicate at slot 7 of native+0x20-0x20) and reported 0 MIDI tracks in a
// project that demonstrably has one, so it must not gate anything. It is kept
// below, unused except for reporting, because it may be right for another purpose;
// an unverified predicate must not decide whether a probe runs.
struct TrackProbeCount { int total=0,test=0,named=0,identity=0,midi=0,usable=0; bool complete=false; };
static bool trackIsMidiClass(BridgeUnknown* event){
    using IsClass=bool(*)(void*,const char*,bool);
    if(!event)return false;
    // Generic interface is native MEvent+0x20 in this pinned host build.
    void* nativeTrack=reinterpret_cast<unsigned char*>(event)-0x20;
    return slot<IsClass>(nativeTrack,7)(nativeTrack,"MMidiTrack",true)||
           slot<IsClass>(nativeTrack,7)(nativeTrack,"MInstrumentTrack",true);
}
static const wchar_t* const trackProbePrefixes[]={L"CODEX_MIDI_RAW_PROBE_",L"CODEX_MIDI_PROBE_",
                                                  L"CODEX_MIDI_NOTES_",L"LLM_TEST"};
static bool trackNameIsProbeHost(const wchar_t* text){
    if(!text)return false;
    for(const wchar_t* prefix:trackProbePrefixes){
        if(!wcsncmp(text,prefix,wcslen(prefix)))return true;
    }
    return false;
}
static TrackProbeCount trackProbeCount(BridgeUnknown* project,const wchar_t* name,BridgeUnknown* expected){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    TrackProbeCount result;BridgeUnknown* root=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){if(root)root->release();return result;}
    BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
    if(!iterator){root->release();return result;}
    int visited=0;bool valid=true;
    while(visited<512&&!slot<End>(iterator,4)(iterator)){
        ++visited;BridgeUnknown* child=slot<Next>(iterator,3)(iterator);if(!child){valid=false;break;}
        BridgeUnknown *event=nullptr,*track=nullptr;
        Result er=child->query(genericEventID,reinterpret_cast<void**>(&event));
        Result tr=child->query(trackCompatibleID,reinterpret_cast<void**>(&track));
        if(er!=OK||!event)valid=false;
        if(er==OK&&event&&tr==OK&&track){
            ++result.total;wchar_t text[256]={};
            if(copiedEventName(event,text)){
                if(!wcscmp(text,L"LLM_TEST"))++result.test;
                if(!wcscmp(text,name))++result.named;
                if(trackNameIsProbeHost(text))++result.usable;
            }else valid=false;
            if(trackIsMidiClass(event))++result.midi;
            // Same pinned generic interface for a retained object, not display-name identity.
            if(expected&&event==expected)++result.identity;
        }
        if(event)event->release();if(track)track->release();
    }
    result.complete=valid&&slot<End>(iterator,4)(iterator);
    iterator->release();root->release();return result;
}
static void testTrackCreateUndo(FILE* f,unsigned long long id,bool keepForReview=false){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Factory=BridgeUnknown*(*)(void*,const char*);using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Add=Result(*)(void*,void*,void*);using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);
    BridgeUnknown *project=currentProjectOwned(),*context=nullptr,*created=nullptr,*event=nullptr,*track=nullptr,*edit=nullptr;
    BridgeUnknown *beforeOwned=nullptr,*afterOwned=nullptr;FILE* journal=nullptr;
    auto cleanup=[&](){if(edit)edit->release();if(afterOwned)afterOwned->release();if(beforeOwned)beforeOwned->release();if(track)track->release();if(event)event->release();if(created)created->release();if(context)context->release();if(project)project->release();if(journal)fclose(journal);};
    auto fail=[&](const char* reason){cleanup();controlError(f,reason);};
    if(!project){fail("no_current_project");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);
    if(!history){fail(error);return;}
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail("project_history_inhibited_or_grouped");return;}
    wchar_t name[256]={},label[256]={};
    swprintf_s(name,L"CODEX_FOLDER_PROBE_%lu_%llu",GetCurrentProcessId(),id);
    swprintf_s(label,L"Codex folder creation proof %lu %llu",GetCurrentProcessId(),id);
    TrackProbeCount before=trackProbeCount(project,name,nullptr);
    // This probe creates the folder track itself, so requiring any pre-existing
    // track class was never a real precondition. "The gate was uniform" is not a
    // reason to keep a check that can only ever fail for unrelated reasons.
    if(!before.complete||before.named){fail("project_enumeration_failed_or_probe_name_in_use");return;}
    void* beforeTop=bridge_edit::top<Entry>(history);
    if(beforeTop){if(!supportedHistoryEntry(beforeTop)){fail("unsupported_previous_history_entry");return;}beforeOwned=reinterpret_cast<BridgeUnknown*>(beforeTop);beforeOwned->addRef();}
    auto same=[&](){BridgeUnknown* current=currentProjectOwned();const char* why=nullptr;bool ok=current&&current==project&&checkedProjectHistory(current,&why)==history;if(current)current->release();return ok;};
    context=slot<Context>(project,16)(project,nullptr);
    if(!context){fail("root_edit_context_unavailable");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit))!=OK||!edit){fail("edit_aggregate_unavailable");return;}
#ifndef CUBASE_BRIDGE_TEST
    void* editVt=nullptr;
    if(!nativePointerAt(edit,0,&editVt)||editVt!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+0x61d3c30){fail("unsupported_edit_aggregate_vtable");return;}
#endif
    if(slot<Mode>(edit,3)(edit,0)!=OK){fail("edit_mode_zero_rejected");return;}
    wchar_t path[1024];swprintf_s(path,L"%lstrack-create-journal.jsonl",bridgeDir);
    _wfopen_s(&journal,path,L"ab");if(!journal){fail("track_create_journal_unavailable");return;}
    auto journalPhase=[&](const char* phase){return fprintf(journal,"{\"id\":%llu,\"pid\":%lu,\"phase\":\"%s\",\"type\":\"folder\",\"name\":\"%ls\"}\n",id,GetCurrentProcessId(),phase,name)>=0&&fflush(journal)==0&&_commit(_fileno(journal))==0;};
    if(!journalPhase("before_factory")){fail("track_create_journal_write_failed");return;}
    created=slot<Factory>(project,17)(project,"folder");
    if(!created){fail("folder_factory_returned_null");return;}
    if(created->query(genericEventID,reinterpret_cast<void**>(&event))!=OK||!event||created->query(trackCompatibleID,reinterpret_cast<void**>(&track))!=OK||!track){fail("factory_track_interfaces_unavailable");return;}
    TrackProbeCount detached=trackProbeCount(project,name,event);
    if(!same()||!detached.complete||detached.total!=before.total||detached.identity||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=beforeTop){fail("factory_not_detached_or_project_changed");return;}
    if(slot<Rename>(event,11)(event,context,name,nullptr)!=OK){fail("detached_folder_name_rejected");return;}
    wchar_t observed[256]={};if(!copiedEventName(event,observed)||wcscmp(observed,name)){fail("detached_folder_name_readback_failed");return;}
    Result added=slot<Add>(edit,5)(edit,context,created);
    // Success transfers the initial factory reference to the insertion command.
    // event/track QI references are independent and remain ours through Undo.
    if(added==OK)created=nullptr;
    TrackProbeCount queued=trackProbeCount(project,name,event);
    bool deferred=queued.complete&&queued.total==before.total&&!queued.identity&&!queued.named;
    bool submitted=false,ownership=false,undoCalled=false,undoResult=false;
    TrackProbeCount inserted;
    bool journalOk=true;
    if(added==OK&&deferred&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==beforeTop&&(journalOk=journalPhase("before_submit"))){
        bridge_edit::submit(edit,project,label);submitted=true;
        inserted=trackProbeCount(project,name,event);
        void* top=bridge_edit::top<Entry>(history);
        ownership=top&&top!=beforeTop&&ownedHistoryLabel(top,label);
        if(ownership){afterOwned=reinterpret_cast<BridgeUnknown*>(top);afterOwned->addRef();}
        bool changed=inserted.complete&&inserted.total==before.total+1&&inserted.identity==1&&inserted.named==1;
        if(!keepForReview&&changed&&ownership&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)&&(journalOk=journalPhase("before_native_undo"))){
            undoCalled=true;undoResult=bridge_edit::step<Flag>(history,5);
        }
    }
    TrackProbeCount finalState=trackProbeCount(project,name,event);
    bool absent=finalState.complete&&finalState.total==before.total&&!finalState.identity&&!finalState.named;
    bool historyRestored=same()&&bridge_edit::top<Entry>(history)==beforeTop;
    bool redoVerified=afterOwned&&bridge_edit::redo<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label,2);
    bool retained=keepForReview&&added==OK&&deferred&&submitted&&ownership&&same()
        &&finalState.complete&&finalState.total==before.total+1&&finalState.identity==1&&finalState.named==1
        &&afterOwned&&bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)
        &&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&!undoCalled;
    bool ok=keepForReview?retained:(added==OK&&deferred&&submitted&&ownership&&undoCalled&&undoResult&&absent&&historyRestored&&redoVerified);
    fprintf(f,"\"retained_for_review\":%s,\"track_name\":\"%ls\",",retained?"true":"false",name);
    fprintf(f,"\"journal_ok\":%s,",journalOk?"true":"false");
    fprintf(journal,"{\"id\":%llu,\"phase\":\"finished\",\"ok\":%s,\"probe_absent\":%s,\"native_undo_called\":%s}\n",id,ok?"true":"false",absent?"true":"false",undoCalled?"true":"false");fflush(journal);_commit(_fileno(journal));
    fprintf(f,"\"ok\":%s,\"track_type\":\"folder\",\"add_result\":%d,\"factory_detached_verified\":true,\"deferred_before_submit\":%s,\"submitted\":%s,\"history_label_verified\":%s,\"native_undo_called\":%s,\"native_undo_result\":%s,\"probe_absent\":%s,\"history_restored\":%s,\"redo_probe_verified\":%s,\"probe_may_remain\":%s,\"project_saved\":false}",ok?"true":"false",added,deferred?"true":"false",submitted?"true":"false",ownership?"true":"false",undoCalled?"true":"false",undoResult?"true":"false",absent?"true":"false",historyRestored?"true":"false",redoVerified?"true":"false",absent?"false":"true");
    cleanup();
}
