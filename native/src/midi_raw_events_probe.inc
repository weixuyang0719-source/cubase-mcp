#include "bridge-edit-ambient.hpp"
// Raw MIDI content creation proof: track, part and note queued in one owned mode0 aggregate,
// with no user-facing time-unit claim. Include track_create_probe.inc, clip_factory_probe.inc
// and midi_content_detached.inc first. Routing lives in multi_bridge.inc.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   test_midi_raw_events_undo          MUTATING: creates a MIDI track, a part and one note
//                                      (pitch 60, velocity 100), verifies them by reading the
//                                      project structure, then native-Undo and Redo-verifies
//                                      the removal. Leaves no probe material behind.
//   demo_midi_keep                     MUTATING: the same creation, but the material is
//                                      RETAINED for review and never auto-undone
//
// Both are bare names: no payload follows the operation.
static void testMidiRawEventsUndo(FILE* f,unsigned long long id,bool keepForReview=false){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Factory=BridgeUnknown*(*)(void*,const char*);using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Add=Result(*)(void*,void*,void*);using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);
    BridgeUnknown *project=currentProjectOwned(),*context=nullptr,*created=nullptr,*event=nullptr,*track=nullptr,*edit=nullptr;
    BridgeUnknown *beforeOwned=nullptr,*afterOwned=nullptr;FILE* journal=nullptr;
    MidiRawContent content;
    auto cleanup=[&](){if(edit)edit->release();content.clear();if(afterOwned)afterOwned->release();if(beforeOwned)beforeOwned->release();if(track)track->release();if(event)event->release();if(created)created->release();if(context)context->release();if(project)project->release();if(journal)fclose(journal);};
    auto fail=[&](const char* reason){cleanup();controlError(f,reason);};
    if(!project){fail("no_current_project");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);
    if(!history){fail(error);return;}
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail("project_history_inhibited_or_grouped");return;}
    wchar_t name[256]={},label[256]={};
    swprintf_s(name,L"CODEX_MIDI_RAW_PROBE_%lu_%llu",GetCurrentProcessId(),id);
    swprintf_s(label,L"Codex MIDI raw event creation proof %lu %llu",GetCurrentProcessId(),id);
    TrackProbeCount before=trackProbeCount(project,name,nullptr);
    // No precondition about which tracks already exist. This probe CREATES the
    // track it works on, so "there must already be a MIDI track" is a tautology
    // that proves nothing, and it has broken this probe twice: first when it
    // demanded a track called LLM_TEST (the user renamed that track), then again
    // when the replacement counter matched an audio track by prefix.
    //
    // What is actually required is a project whose history is usable and a probe
    // name that is free; both are checked here and below.
    if(!before.complete||before.named){
        fprintf(f,"\"ok\":false,\"error\":\"project_enumeration_failed_or_probe_name_in_use\","
                  "\"complete\":%s,\"total\":%d,\"named\":%d,"
                  "\"project_untouched_by_this_request\":true}",
                before.complete?"true":"false",before.total,before.named);
        cleanup();return;}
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
    wchar_t path[1024];swprintf_s(path,L"%lsmidi-raw-events-journal.jsonl",bridgeDir);
    _wfopen_s(&journal,path,L"ab");if(!journal){fail("track_create_journal_unavailable");return;}
    auto journalPhase=[&](const char* phase){return fprintf(journal,"{\"id\":%llu,\"pid\":%lu,\"phase\":\"%s\",\"type\":\"MIDI\",\"name\":\"%ls\"}\n",id,GetCurrentProcessId(),phase,name)>=0&&fflush(journal)==0&&_commit(_fileno(journal))==0;};
    if(!journalPhase("before_factory")){fail("track_create_journal_write_failed");return;}
    created=slot<Factory>(project,17)(project,"MIDI");
    if(!created){fail("MIDI_factory_returned_null");return;}
    if(created->query(genericEventID,reinterpret_cast<void**>(&event))!=OK||!event||created->query(trackCompatibleID,reinterpret_cast<void**>(&track))!=OK||!track){fail("factory_track_interfaces_unavailable");return;}
    TrackProbeCount detached=trackProbeCount(project,name,event);
    if(!same()||!detached.complete||detached.total!=before.total||detached.identity||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=beforeTop){fail("factory_not_detached_or_project_changed");return;}
    if(slot<Rename>(event,11)(event,context,name,nullptr)!=OK){fail("detached_MIDI_name_rejected");return;}
    wchar_t observed[256]={};if(!copiedEventName(event,observed)||wcscmp(observed,name)){fail("detached_MIDI_name_readback_failed");return;}
    const char* contentError=prepareMidiRawContent(content,created,context);
    if(contentError){fail(contentError);return;}
    TrackProbeCount afterContent=trackProbeCount(project,name,event);
    if(!same()||!afterContent.complete||afterContent.total!=before.total||afterContent.identity||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=beforeTop){fail("detached_content_changed_project_or_history");return;}
    if(!midiRawChildCount(event,content.partEvent,0)||!midiRawChildCount(content.partEvent,content.noteEvent,0)){fail("raw_content_not_initially_detached");return;}
    Result added=slot<Add>(edit,5)(edit,context,created);
    // Success transfers the initial factory reference to the insertion command.
    // event/track QI references are independent and remain ours through Undo.
    if(added==OK){created=nullptr;added=queueMidiRawContent(content,edit);}
    TrackProbeCount queued=trackProbeCount(project,name,event);
    bool deferred=midiRawChildCount(event,content.partEvent,0)&&midiRawChildCount(content.partEvent,content.noteEvent,0)&&queued.complete&&queued.total==before.total&&!queued.identity&&!queued.named;
    bool submitted=false,ownership=false,undoCalled=false,undoResult=false,eventsInserted=false,valuesAfterSubmit=false;
    TrackProbeCount inserted;
    bool journalOk=true;
    if(added==OK&&deferred&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==beforeTop&&(journalOk=journalPhase("before_submit"))){
        bridge_edit::submit(edit,project,label);submitted=true;
        inserted=trackProbeCount(project,name,event);
        void* top=bridge_edit::top<Entry>(history);
        ownership=top&&top!=beforeTop&&ownedHistoryLabel(top,label);
        if(ownership){afterOwned=reinterpret_cast<BridgeUnknown*>(top);afterOwned->addRef();}
        eventsInserted=midiRawChildCount(event,content.partEvent,1)&&midiRawChildCount(content.partEvent,content.noteEvent,1);
        valuesAfterSubmit=midiRawContentValues(content);
        bool changed=eventsInserted&&valuesAfterSubmit&&inserted.complete&&inserted.total==before.total+1&&inserted.identity==1&&inserted.named==1&&true;
        if(!keepForReview&&changed&&ownership&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)&&(journalOk=journalPhase("before_native_undo"))){
            undoCalled=true;undoResult=bridge_edit::step<Flag>(history,5);
        }
    }
    TrackProbeCount finalState=trackProbeCount(project,name,event);
    bool eventsRemoved=midiRawChildCount(event,content.partEvent,0)&&midiRawChildCount(content.partEvent,content.noteEvent,0);
    bool absent=eventsRemoved&&finalState.complete&&finalState.total==before.total&&!finalState.identity&&!finalState.named&&true;
    bool historyRestored=same()&&bridge_edit::top<Entry>(history)==beforeTop;
    bool redoVerified=afterOwned&&bridge_edit::redo<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label,2);
    bool retained=keepForReview&&added==OK&&deferred&&submitted&&ownership&&!undoCalled&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)
        &&finalState.complete&&finalState.total==before.total+1&&finalState.identity==1&&finalState.named==1&&true
        &&midiRawChildCount(event,content.partEvent,1)&&midiRawChildCount(content.partEvent,content.noteEvent,1)&&midiRawContentValues(content);
    bool ok=keepForReview?retained:(added==OK&&deferred&&submitted&&ownership&&undoCalled&&undoResult&&absent&&historyRestored&&redoVerified);
    if(keepForReview){bool finished=journalPhase(retained?"retained_for_review":"retain_verification_failed");journalOk=journalOk&&finished;ok=ok&&finished;}
    fprintf(f,"\"retained_for_review\":%s,\"keep_requested\":%s,\"created_track_name\":\"%ls\",\"created_part_name\":\"CODEX_RAW_UNIT_PART\",\"part_position_raw\":0,\"note_pitch\":60,\"note_velocity\":100,",retained?"true":"false",keepForReview?"true":"false",name);
    fprintf(f,"\"coordinate_unit\":\"seconds\",\"part_duration_seconds\":4,\"note_position_seconds\":0.5,\"note_duration_seconds\":1,\"unit_evidence\":\"time-unit-resolved.md\",\"part_and_note_inserted\":%s,\"event_values_after_submit_verified\":%s,\"part_and_note_removed\":%s,",eventsInserted?"true":"false",valuesAfterSubmit?"true":"false",eventsRemoved?"true":"false");
    fprintf(f,"\"journal_ok\":%s,",journalOk?"true":"false");
    fprintf(journal,"{\"id\":%llu,\"phase\":\"finished\",\"ok\":%s,\"probe_absent\":%s,\"native_undo_called\":%s}\n",id,ok?"true":"false",absent?"true":"false",undoCalled?"true":"false");fflush(journal);_commit(_fileno(journal));
    fprintf(f,"\"ok\":%s,\"track_type\":\"MIDI\",\"add_result\":%d,\"factory_detached_verified\":true,\"deferred_before_submit\":%s,\"submitted\":%s,\"history_label_verified\":%s,\"native_undo_called\":%s,\"native_undo_result\":%s,\"probe_absent\":%s,\"history_restored\":%s,\"redo_probe_verified\":%s,\"probe_may_remain\":%s,\"project_saved\":false}",ok?"true":"false",added,deferred?"true":"false",submitted?"true":"false",ownership?"true":"false",undoCalled?"true":"false",undoResult?"true":"false",absent?"true":"false",historyRestored?"true":"false",redoVerified?"true":"false",absent?"false":"true");
    cleanup();
}
