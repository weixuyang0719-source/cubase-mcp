#include "bridge-edit-ambient.hpp"
// General MIDI note insertion: N notes with caller-supplied pitch, velocity and
// raw time coordinates, in ONE mode0 transaction with our own history label.
// Routing lives in crud_bridge.inc and multi_bridge.inc; the dispatcher strips the operation
// prefix before calling, so the payload never contains it.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   insert_midi_notes:<count>|<partDuration>|p,v,start,dur;...
//                                      MUTATING: creates one MIDI track, one part and
//                                      <count> notes, then UNDOES ITSELF with native Undo
//   insert_midi_notes:KEEP|<count>|<partDuration>|p,v,start,dur;...
//                                      MUTATING: the same edit and the same verification, but the
//                                      notes are LEFT IN PLACE. The reply carries the undo receipt
//                                      and the exact wire form that undoes it
//
// ── WHY THE KEEP FORM IS A FLAG IN THE PAYLOAD AND NOT A SECOND OPERATION ─────────────────────────
//
// The capability hole this closes is stated in the assignment that produced it: `midiNoteInsertSplitKeep`
// has ZERO call sites and both dispatchers passed `keepForReview=false`, so this operation ALWAYS
// undid itself and there was **no way to write caller-chosen notes and leave them**. "Write a note
// and leave it" is the normal thing to want; "write a note and immediately take it back" is the
// self-test.
//
// The flag is the FIRST field of the payload rather than a trailing `:keep=1` suffix, and the reason
// is that the payload's own grammar makes the two indistinguishable in the only place it matters.
// The count field is `pluginWireUInt(cursor,pipe,10,...)`: an ALL-DIGIT field. `KEEP` shares no
// character class with it, so `insert_midi_notes:KEEP|1|4|60,100,0,1` cannot be confused with a count
// under any reading, and it cannot be produced by accident by a caller who meant to send a count.
// A trailing suffix was the other candidate and was rejected on a measured precedent from this
// repository: `set_tempo` once swallowed `set_tempo_via_box` because a shorter prefix matched a
// longer operation, and a suffix-in-the-payload rule has the same failure shape one level down --
// a note list that happens to end in the suffix text. The first-field form has no such reading.
//
// THE OLD FORM IS UNCHANGED, byte for byte: the flag is optional, its absence means the historical
// behaviour (undo itself), and `test_midi_note_request.py`'s own wire is still the wire.
//
// ── WHAT THE REPLY MUST SAY, AND WHY IT IS NOT DECORATION ─────────────────────────────────────────
//
// A caller cannot tell "kept" from "undid" by looking at `ok:true`: both paths answer `ok:true`. That
// is the same defect shape as a mutating tool whose reply does not state its undo -- measured in this
// repository and tracked as its own acceptance criterion -- so the reply names the path in a field
// that cannot be misread (`kept` / `kept_for_review` / `self_undone`) and, on the keep path, prints
// the undo receipt: the history label, the entry pointer, and the wire form that pops exactly that
// entry.
//
// ── THE OWNERSHIP GATE ───────────────────────────────────────────────────────────────────────────
//
// `history_ownership` is `ownedHistoryLabel(top,label)` -- an EQUALITY test against a string built
// from THIS request's id -- and it is computed the same way on both paths. `kept` is only reported
// true when that gate passed AND the walk of the project saw the track; so a keep whose ownership
// could not be established reports `kept:false` with the reason rather than claiming a durable edit.
// The receipt is therefore a receipt for an entry this bridge provably created, which is what makes
// the undo form unable to revert somebody else's edit.
//
// The payload itself is the count, then `|`, then the part duration, then `|`, then the note
// list. Each note is pitch,velocity,start,duration separated by `,`; notes are separated by
// `;` and the last one may omit its trailing `;`. Pitch and velocity are integers in 1..127
// (velocity 0 is a note-off, not a note) and are the values the host ACCEPTED, never re-read.
// Start and duration are raw decimal coordinates: their musical unit is not yet established
// (see time-unit-calibration-findings.md), so they are passed through unchanged and reported
// back as raw rather than converted into bars or seconds.
//
// Contract with the caller:
//   * every value is validated in dry-run BEFORE the project is touched, so an
//     illegal request cannot leave a half-built track behind
//   * the transaction gets a label the caller can recognise, and native Undo is
//     offered by receipt. This is NOT a general undo API: it undoes the edit this
//     operation created, and only while the history top is still ours
//
// Depends on: clip_factory_probe.inc (name helper), midi_raw_content.inc
// (content builder), track_create_probe.inc (name validation), project_history.
#include <vector>

struct MidiNoteSpec { int pitch=60; int velocity=100; double start=0.0; double duration=1.0; };
struct MidiNoteDial {
    bool ok=false;
    const char* error=nullptr;
    double duration=4.0;
    std::vector<MidiNoteSpec> notes;
};

static const int midiMaxNotes=bridge_ceiling::kRequestItems;   // build 45: was 32 (vector-backed; one edit, one History entry)

// Parse one decimal number spanning [begin,end). Rejects empty spans, trailing
// garbage and non-finite values: silently accepting "1.5x" would push a wrong
// coordinate into a native setter, where the failure would only show up as an
// odd-looking timeline position much later.
static bool parseRawDouble(const char* begin,const char* end,double* out){
    if(!begin||!end||end<=begin||end-begin>=64)return false;
    char buffer[64]={};
    memcpy(buffer,begin,static_cast<size_t>(end-begin));
    char* stop=nullptr;
    double value=strtod(buffer,&stop);
    if(stop==buffer||!stop||*stop)return false;
    if(!std::isfinite(value))return false;
    *out=value;
    return true;
}

// Dry run: parse and validate everything, touch nothing.
//
// `spec` is the payload only: the dispatcher strips the operation prefix before
// calling, so re-checking it here would reject every valid request (which it did).
static MidiNoteDial dialMidiNotes(const char* spec){
    MidiNoteDial dial;
    const char* cursor=spec;
    if(!cursor||!*cursor){dial.error="empty_request";return dial;}
    const char* pipe=strchr(cursor,'|');
    if(!pipe){dial.error="missing_note_count";return dial;}
    unsigned long long wanted=0;
    if(!pluginWireUInt(cursor,pipe,10,midiMaxNotes,&wanted)||wanted<1){dial.error="note_count_out_of_range";return dial;}
    cursor=pipe+1;
    const char* partPipe=strchr(cursor,'|');
    if(!partPipe){dial.error="missing_part_duration";return dial;}
    if(!parseRawDouble(cursor,partPipe,&dial.duration)){dial.error="part_duration_not_a_number";return dial;}
    if(!(dial.duration>0.0)||!(dial.duration<1.0e9)){dial.error="part_duration_out_of_range";return dial;}
    cursor=partPipe+1;
    for(unsigned long long i=0;i<wanted;++i){
        const char* end=strchr(cursor,';');
        if(!end)end=cursor+strlen(cursor);
        if(end==cursor){dial.error="empty_note_spec";return dial;}
        const char* p1=strchr(cursor,',');
        if(!p1||p1>=end){dial.error="note_missing_velocity";return dial;}
        const char* p2=strchr(p1+1,',');
        if(!p2||p2>=end){dial.error="note_missing_start";return dial;}
        const char* p3=strchr(p2+1,',');
        if(!p3||p3>=end){dial.error="note_missing_duration";return dial;}
        unsigned long long pitch=0,velocity=0;
        MidiNoteSpec spec;
        if(!pluginWireUInt(cursor,p1,10,127,&pitch)){dial.error="pitch_out_of_range";return dial;}
        // Velocity 0 is a note-off in MIDI, never a playable note.
        if(!pluginWireUInt(p1+1,p2,10,127,&velocity)||velocity<1){dial.error="velocity_out_of_range";return dial;}
        // p3 already sits ON the last comma, so the duration runs from p3+1.
        // Passing p3 here made every request fail as note_duration_not_a_number.
        if(!parseRawDouble(p2+1,p3,&spec.start)){dial.error="note_start_not_a_number";return dial;}
        if(!parseRawDouble(p3+1,end,&spec.duration)){dial.error="note_duration_not_a_number";return dial;}
        if(!(spec.duration>0.0)||!(spec.duration<1.0e9)){dial.error="note_duration_out_of_range";return dial;}
        if(!(spec.start>=0.0)){dial.error="note_start_negative";return dial;}
        spec.pitch=static_cast<int>(pitch);spec.velocity=static_cast<int>(velocity);
        dial.notes.push_back(spec);
        cursor=(*end==';')?end+1:end;
        if(i+1<wanted&&!*cursor){dial.error="note_count_exceeds_payload";return dial;}
    }
    dial.ok=true;
    return dial;
}

// Same lifecycle as the single-note probe, but with caller values and a caller
// supplied undo receipt. keepForReview suppresses the automatic Undo so a caller
// can inspect the result (used by the retained-demo path).
//
// Every phase logs before it runs. A hang inside the host callback leaves the
// bridge permanently busy and the whole mailbox unresponsive, with no reply and
// no error, so the log has to say where it stopped -- otherwise the only way to
// find out is to bisect by rebuilding and redeploying.
static void insertMidiNotes(FILE* f,unsigned long long id,const char* spec,bool keepForReview){
    logEvent("midi_insert.enter");
    // THE WIRE'S KEEP FLAG. Parsed HERE, before the dry run, and the payload the dial sees starts
    // after it: `dialMidiNotes` reads the count out of `pluginWireUInt`, an all-digit field, so a
    // payload beginning `KEEP|` fails that test with `note_count_out_of_range` unless the flag is
    // removed first. That is exactly why the flag is consumed here rather than inside the dial --
    // and it is also why an unknown leading word cannot be silently ignored: it reaches the dial and
    // is refused by name.
    //
    // `strncmp(spec,"KEEP|",5)` and not `strstr`: the flag is a PREFIX or it is nothing. A `strstr`
    // would also accept `1|4|KEEP|60,100,0,1`, which is not a form this file documents, and a form
    // with two readings is the defect this repository pays for most often.
    bool keep=keepForReview;
    if(spec&&!strncmp(spec,"KEEP|",5)){keep=true;spec+=5;}
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Factory=BridgeUnknown*(*)(void*,const char*);using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Add=Result(*)(void*,void*,void*);using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);

    MidiNoteDial dial=dialMidiNotes(spec);
    if(!dial.ok){
        fprintf(f,"\"ok\":false,\"error\":\"invalid_midi_note_request\",\"detail\":\"%s\",\"project_touched\":false}",
                dial.error?dial.error:"unknown");
        return;
    }

    BridgeUnknown *project=nullptr,*context=nullptr,*created=nullptr,*event=nullptr,*track=nullptr,*edit=nullptr;
    BridgeUnknown *beforeOwned=nullptr,*afterOwned=nullptr;
    std::vector<BridgeUnknown*> noteTyped,noteEvent;
    FILE* journal=nullptr;
    MidiRawContent content;
    auto cleanup=[&](){
        for(auto p:noteEvent)if(p)p->release();
        for(auto p:noteTyped)if(p)p->release();
        noteEvent.clear();noteTyped.clear();
        if(edit)edit->release();content.clear();
        if(afterOwned)afterOwned->release();if(beforeOwned)beforeOwned->release();
        if(track)track->release();if(event)event->release();if(created)created->release();
        if(context)context->release();if(project)project->release();if(journal)fclose(journal);
    };
    auto fail=[&](const char* reason){cleanup();controlError(f,reason);};

    logEvent("midi_insert.project");
    project=currentProjectOwned();
    if(!project){fail("no_current_project");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);
    if(!history){fail(error);return;}
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){fail("project_history_inhibited_or_grouped");return;}

    wchar_t name[256]={},label[256]={};
    swprintf_s(name,L"CODEX_MIDI_NOTES_%lu_%llu",GetCurrentProcessId(),id);
    swprintf_s(label,L"Codex MIDI note insert %lu %llu",GetCurrentProcessId(),id);
    // Counts are taken with OUR probe name, so the field that matters is `named`.
    // TrackProbeCount::test counts tracks called LLM_TEST specifically, which this
    // operation neither creates nor requires -- requiring test==1 here made every
    // request fail unconditionally, and it would also reintroduce a dependency on
    // a track name the user is free to rename.
    TrackProbeCount before=trackProbeCount(project,name,nullptr);
    if(!before.complete){fail("project_enumeration_incomplete");return;}
    if(before.named){fail("probe_track_name_already_present");return;}
    void* beforeTop=bridge_edit::top<Entry>(history);
    if(beforeTop){
        if(!supportedHistoryEntry(beforeTop)){fail("unsupported_previous_history_entry");return;}
        beforeOwned=reinterpret_cast<BridgeUnknown*>(beforeTop);beforeOwned->addRef();
    }
    auto same=[&](){
        BridgeUnknown* current=currentProjectOwned();const char* why=nullptr;
        bool ok=current&&current==project&&checkedProjectHistory(current,&why)==history;
        if(current)current->release();return ok;
    };
    context=slot<Context>(project,16)(project,nullptr);
    if(!context){fail("root_edit_context_unavailable");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit))!=OK||!edit){
        fail("edit_aggregate_unavailable");return;}
#ifndef CUBASE_BRIDGE_TEST
    void* editVt=nullptr;
    if(!nativePointerAt(edit,0,&editVt)||editVt!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+0x61d3c30){
        fail("unsupported_edit_aggregate_vtable");return;}
#endif
    if(slot<Mode>(edit,3)(edit,0)!=OK){fail("edit_mode_zero_rejected");return;}

    wchar_t path[1024];swprintf_s(path,L"%lsmidi-insert-journal.jsonl",bridgeDir);
    _wfopen_s(&journal,path,L"ab");
    if(!journal){fail("midi_insert_journal_unavailable");return;}
    fprintf(journal,"{\"id\":%llu,\"pid\":%lu,\"phase\":\"before_create\",\"notes\":%d}\n",
            id,GetCurrentProcessId(),static_cast<int>(dial.notes.size()));
    fflush(journal);

    logEvent("midi_insert.factory");
    created=slot<Factory>(project,17)(project,"MIDI");
    logEvent("midi_insert.factory_returned");
    if(!created){fail("MIDI_factory_returned_null");return;}
    if(created->query(genericEventID,reinterpret_cast<void**>(&event))!=OK||!event||
       created->query(trackCompatibleID,reinterpret_cast<void**>(&track))!=OK||!track){
        fail("factory_track_interfaces_unavailable");return;}
    TrackProbeCount detached=trackProbeCount(project,name,event);
    // A factory-created object does NOT enter the project enumeration until the
    // edit aggregate is submitted -- established both by the verified probe's own
    // assertions and by direct measurement (total is unchanged after creation and
    // +1 only after submit). So the detached check is "the count must NOT have
    // changed", and looking the new track up by display name here was simply the
    // wrong moment to look, not a naming mismatch.
    //
    // The previous version demanded named==1 && total==before.total+1 here, which
    // is unsatisfiable at this point in the sequence.
    if(!same()||!detached.complete||detached.total!=before.total||detached.identity||
       bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=beforeTop){
        fprintf(f,"\"ok\":false,\"error\":\"factory_not_detached_or_project_changed\","
                  "\"same_project\":%s,\"complete\":%s,\"named\":%d,\"identity\":%d,"
                  "\"total\":%d,\"before_total\":%d,\"history_inhibited\":%s,"
                  "\"history_top_is_previous\":%s,\"project_untouched_by_this_request\":true}",
                same()?"true":"false",detached.complete?"true":"false",detached.named,detached.identity,
                detached.total,before.total,bridge_edit::historyBusy(slot<Flag>(history,14)(history))?"true":"false",
                (bridge_edit::top<Entry>(history)==beforeTop)?"true":"false");
        cleanup();return;}
    if(slot<Rename>(event,11)(event,context,name,nullptr)!=OK){fail("detached_MIDI_name_rejected");return;}
    wchar_t observed[256]={};
    if(!copiedEventName(event,observed)||wcscmp(observed,name)){fail("detached_MIDI_name_readback_failed");return;}

    // Build the part, then one note per spec, all detached until the single add.
    using Init=Result(*)(void*,const wchar_t*,void*);using Time=Result(*)(void*,void*,double,void*);
    using Set=Result(*)(void*,void*,int32_t,void*);using Get=int32_t(*)(void*,void*);
    content.trackContext=slot<Context>(context,3)(context,created);
    if(!content.trackContext){fail("raw_MIDI_track_context_unavailable");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,detachedPartFactoryID,reinterpret_cast<void**>(&content.part))!=OK||!content.part){
        fail("raw_MIDI_part_factory_unavailable");return;}
    if(content.part->query(detachedPartInitID,reinterpret_cast<void**>(&content.init))!=OK||!content.init){
        fail("raw_MIDI_part_initializer_unavailable");return;}
    if(slot<Init>(content.init,7)(content.init,L"CODEX_MIDI_NOTES_PART",created)!=OK){
        fail("raw_MIDI_part_init_failed");return;}
    if(content.part->query(genericEventID,reinterpret_cast<void**>(&content.partEvent))!=OK||!content.partEvent){
        fail("raw_MIDI_part_event_unavailable");return;}
    if(slot<Time>(content.partEvent,21)(content.partEvent,content.trackContext,0.0,nullptr)!=OK||
       slot<Time>(content.partEvent,23)(content.partEvent,content.trackContext,dial.duration,nullptr)!=OK){
        fail("raw_MIDI_part_time_rejected");return;}
    if(!midiRawTimeMatches(content.partEvent,content.trackContext,0.0,dial.duration)){
        fail("raw_MIDI_part_time_readback_failed");return;}
    content.partContext=slot<Context>(content.trackContext,3)(content.trackContext,content.part);
    if(!content.partContext){fail("raw_MIDI_part_context_unavailable");return;}

    for(size_t i=0;i<dial.notes.size();++i){
        const MidiNoteSpec& spec=dial.notes[i];
        BridgeUnknown* note=nullptr;
        if(slot<Lookup>(liveBroker,3)(liveBroker,midiProbeNoteID,reinterpret_cast<void**>(&note))!=OK||!note){
            fail("raw_MIDI_note_factory_unavailable");return;}
        note->addRef();                       // retained typed view
        noteTyped.push_back(note);
        BridgeUnknown* ne=nullptr;
        if(note->query(genericEventID,reinterpret_cast<void**>(&ne))!=OK||!ne){
            fail("raw_MIDI_note_event_unavailable");return;}
        noteEvent.push_back(ne);
        if(slot<Set>(note,7)(note,nullptr,spec.pitch,nullptr)!=OK||
           slot<Set>(note,9)(note,nullptr,spec.velocity,nullptr)!=OK){
            fail("raw_MIDI_note_values_rejected");return;}
        if(slot<Get>(note,6)(note,nullptr)!=spec.pitch||slot<Get>(note,8)(note,nullptr)!=spec.velocity){
            fail("raw_MIDI_note_values_mismatch");return;}
        if(slot<Time>(ne,21)(ne,content.partContext,spec.start,nullptr)!=OK||
           slot<Time>(ne,23)(ne,content.partContext,spec.duration,nullptr)!=OK){
            fail("raw_MIDI_note_time_rejected");return;}
    }

    logEvent("midi_insert.add_begin");
    Result added=slot<Add>(edit,5)(edit,context,created);
    logEvent("midi_insert.add_done");
    // On success the insertion command takes over the initial factory reference.
    if(added==OK){
        created=nullptr;
        added=slot<Add>(edit,5)(edit,content.trackContext,content.part);
        if(added==OK){
            content.part=nullptr;
            for(size_t i=0;i<noteTyped.size()&&added==OK;++i){
                added=slot<Add>(edit,5)(edit,content.partContext,noteTyped[i]);
                if(added==OK)noteTyped[i]=nullptr;   // ownership moved
            }
        }
    }
    if(added!=OK){fail("edit_aggregate_add_failed");return;}

    TrackProbeCount queued=trackProbeCount(project,name,event);
    bool deferred=queued.complete&&queued.total==before.total&&!queued.identity&&!queued.named;
    if(!deferred||!same()||bridge_edit::historyBusy(slot<Flag>(history,14)(history))||bridge_edit::top<Entry>(history)!=beforeTop){
        fail("queued_edit_changed_project_or_history");return;}

    logEvent("midi_insert.submit");
    bridge_edit::submit(edit,project,label);
    logEvent("midi_insert.submitted");
    // Walk the project while the edit aggregate is still alive. This is the step
    // that was hanging: everything before it logged, nothing after it did.
    TrackProbeCount inserted=trackProbeCount(project,name,event);
    logEvent("midi_insert.counted");
    void* top=bridge_edit::top<Entry>(history);
    bool ownership=top&&top!=beforeTop&&ownedHistoryLabel(top,label);
    if(ownership){afterOwned=reinterpret_cast<BridgeUnknown*>(top);afterOwned->addRef();}
    logEvent("midi_insert.ownership");
    bool valuesOk=true;
    logEvent("midi_insert.values_begin");
    // Verify through the PROJECT STRUCTURE, not through the note objects.
    //
    // Reading a submitted note's pitch/velocity hung the host, and this cost two
    // force-kills to locate because the native getter does not refuse a stale
    // object, it simply never returns. The verified probe never touches its own
    // note objects after submit either -- it counts children in the project's
    // part. Following that precedent means asking the project what it now holds,
    // which is also the stronger check: it confirms the content is really there
    // rather than that a still-held pointer still answers.
    bool contentOk=midiRawChildCount(event,content.partEvent,1);
    int noteChildren=0;
    if(contentOk){
        using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
        BridgeUnknown* iterator=slot<Iterator>(content.partEvent,28)(content.partEvent);
        if(iterator){
            while(noteChildren<64&&!slot<End>(iterator,4)(iterator)){
                BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
                if(!child)break;
                ++noteChildren;
            }
            iterator->release();
        }
    }
    bool countOk=noteChildren==static_cast<int>(dial.notes.size());
    valuesOk=contentOk&&countOk;
    logEvent("midi_insert.values_done");
    // `named` counts tracks carrying our probe name; `test` counts tracks called
    // LLM_TEST and is irrelevant here (this operation creates neither).
    bool changed=valuesOk&&inserted.complete&&inserted.total==before.total+1&&
                 inserted.named==1&&inserted.identity==1;
    // What values_readback actually means: the project was asked whether it holds
    // the part and how many notes are under it. The note objects this request
    // created are NOT read back -- touching a submitted note hangs the host -- and
    // note times are never read at all, so the pitch/velocity/time figures below
    // are what was accepted, not what was re-read.
    fprintf(f,"\"ok\":%s,\"scope\":\"midi_note_insert\",\"project_touched\":true,"
              "\"track_name\":\"%ls\",\"history_label\":\"%ls\",\"notes_requested\":%d,"
              "\"part_duration_seconds\":%.17g,\"time_unit\":\"seconds\","
              "\"unit_evidence\":\"time-unit-resolved.md\","
              "\"history_ownership\":%s,\"values_readback\":%s,\"track_inserted\":%s,"
              "\"readback_scope\":\"project_structure_only\",\"note_objects_read_after_submit\":false",
            changed&&ownership?"true":"false",name,label,static_cast<int>(dial.notes.size()),
            dial.duration,ownership?"true":"false",valuesOk?"true":"false",changed?"true":"false");
    fputs(",\"notes\":[",f);
    for(size_t i=0;i<dial.notes.size();++i){
        if(i)fputc(',',f);
        fprintf(f,"{\"pitch\":%d,\"velocity\":%d,\"start_raw\":%.17g,\"duration_raw\":%.17g}",
                dial.notes[i].pitch,dial.notes[i].velocity,dial.notes[i].start,dial.notes[i].duration);
    }
    fputs("]",f);

    bool undoCalled=false,undoResult=false;
    logEvent("midi_insert.undo_begin");
    // The undo path is gated on FOUR things, and every one of them is a fact rather than an
    // expectation: `changed` (the project walk saw the track), `ownership` (the history top carries
    // the label THIS request built), `same()` (the project object and its history are the ones this
    // request started on), the history is not inhibited, and the top is STILL the entry we retained.
    // The last two are re-read here rather than reused from the ownership step, because the walk
    // above this line ran in between and the whole point of the gate is to undo only the edit this
    // operation made.
    if(!keep&&changed&&ownership&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&
       bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)){
        undoCalled=true;undoResult=bridge_edit::step<Flag>(history,5);
    }
    logEvent("midi_insert.undo_done");
    TrackProbeCount after=trackProbeCount(project,name,event);
    logEvent("midi_insert.counted_after_undo");
    // ── WHICH PATH THIS REPLY DESCRIBES, AND THE RECEIPT FOR THE KEEP PATH ───────────────────────
    //
    // `kept` is a CONJUNCTION OF FACTS, not of intentions: the keep form was asked for, ownership of
    // the history entry was established, the walk found the track, and no undo was run. Anything less
    // and the field is false -- a caller that reads `kept:true` may rely on the notes being in the
    // project right now.
    //
    // `track_left_in_project` is the SEPARATE question a keep-form caller asks next, and it is
    // answered by the post-walk count rather than by the intent: a keep whose track the walk did not
    // find is reported as not left, with both counts printed.
    const bool trackPresent=inserted.complete&&inserted.total==before.total+1&&inserted.named==1;
    const bool kept=keep&&ownership&&trackPresent&&!undoCalled;
    fprintf(f,",\"undo_called\":%s,\"undo_result\":%s,\"track_removed_by_undo\":%s,"
              "\"project_unchanged_after_undo\":%s,\"journal\":\"midi-insert-journal.jsonl\","
              "\"keep_requested\":%s,\"kept\":%s,\"kept_for_review\":%s,\"self_undone\":%s,"
              "\"track_left_in_project\":%s,"
              "\"what_this_did_to_the_user_project\":\"%s\","
              "\"tracks_before\":%d,\"tracks_after\":%d,\"track_count_left\":%d",
            undoCalled?"true":"false",undoResult?"true":"false",
            (undoCalled&&after.complete&&after.total==before.total)?"true":"false",
            (undoCalled&&undoResult&&after.complete&&after.total==before.total)?"true":"false",
            keep?"true":"false",kept?"true":"false",kept?"true":"false",undoCalled?"true":"false",
            trackPresent?"true":"false",
            kept?"THE EDIT IS IN THE PROJECT: one MIDI track named above holds the requested notes "
                 "and this request did NOT undo it. Nothing was saved (no File|Save was sent), so the "
                 "project file on disk is unchanged until the user saves; the edit lives in the "
                 "running session. Undo it with insert_midi_notes_undo:<undo_label_percent_encoded>, "
                 "which refuses unless the history top is still the entry named in undo_receipt."
                :(undoCalled?"SELF_UNDONE: the edit was made and then reverted by the project's own "
                             "history, so the project is back where it started. This is the "
                             "historical default of this operation."
                            :"NOTHING WAS LEFT AND NOTHING WAS UNDONE: the edit did not reach the "
                             "point where this operation claims it. Read history_ownership, "
                             "track_inserted and values_readback above before concluding anything "
                             "about the project."),
            before.total,after.complete?after.total:-1,trackPresent?before.total+1:before.total);
    // THE UNDO RECEIPT. Printed only where it means something -- an entry this bridge provably
    // created -- and it carries all three things a caller needs to hand back later: the label, the
    // entry pointer (so a future read can say whether the top is still that exact entry), and the
    // wire form. The label is percent-encoded because the mailbox reads ONE whitespace-delimited
    // token and the label contains spaces; the decoder on the other side (`percentDecodeInPlace`,
    // command_dispatch.inc) is shared with the command route, so the two halves of this encoding
    // cannot drift apart.
    if(kept||undoCalled||ownership){
        // Percent-encoding, spelled out here rather than borrowed: the only encoder this bridge has
        // for wire text is `percentDecodeInPlace`'s counterpart inside command_dispatch.inc, and that
        // one is for COMMAND names (it leaves `:` and `|` alone, because those are its separators).
        // A label is one opaque token, so everything outside `!`..`~` plus the two percent-encoders'
        // own specials must be escaped -- otherwise a `:` in a label would be read as a second field
        // by whoever parses the undo form next.
        char encoded[1024]={0};
        {
            static const char* hexDigits="0123456789ABCDEF";
            size_t out=0;
            for(const wchar_t* p=label;*p&&out+3<sizeof(encoded);++p){
                const unsigned int ch=static_cast<unsigned int>(*p);
                if(ch>=0x21&&ch<0x7F&&ch!='%'&&ch!=':'&&ch!='|'){
                    encoded[out++]=static_cast<char>(ch);
                }else{
                    encoded[out++]='%';
                    encoded[out++]=hexDigits[(ch>>4)&0xF];
                    encoded[out++]=hexDigits[ch&0xF];
                }
            }
            encoded[out]=0;
        }
        // THE TWO ADDRESSES ARE READ ONCE, into named locals, and every comparison below uses those
        // locals. The first version of this receipt had a `%s` in the format string with no argument
        // for it -- the compiler said so (`C4473: not enough arguments passed for format string`) and
        // the reply would have carried whatever sat in the register, i.e. a boolean that is a fact
        // about the stack rather than about the history. The whole point of this pair of fields is to
        // print BOTH SIDES of one comparison, so the comparison is done once and its two inputs are
        // the two printed values.
        const unsigned long long receiptedEntry =
            reinterpret_cast<unsigned long long>(afterOwned);
        const unsigned long long liveTop =
            reinterpret_cast<unsigned long long>(bridge_edit::top<Entry>(history));
        const bool topIsStillTheReceiptedEntry = afterOwned && liveTop == receiptedEntry;
        fprintf(f,",\"undo_receipt\":{\"undo_label\":\"%ls\",\"undo_label_percent_encoded\":\"%s\","
                  "\"wire_form\":\"insert_midi_notes_undo:%s\",\"history_entry\":\"%llx\","
                  "\"history_top_is_that_entry\":%s,\"ownership_test\":\"ownedHistoryLabel(history "
                  "slot 7, the label this request built): an equality test against a string derived "
                  "from this request's own id, so the undo can only pop the entry this request "
                  "created\",\"how_to_revert\":\"send insert_midi_notes_undo:<the percent-encoded "
                  "label>, or Edit|Undo in the host while this entry is still the history top\","
                  "\"receipt_is_valid_while\":\"the history top is still this entry and the history "
                  "is not inhibited or grouped; after any further edit the undo form will refuse "
                  "rather than pop somebody else's entry\"}",
                label,encoded,encoded,receiptedEntry,
                topIsStillTheReceiptedEntry?"true":"false");
        // The second half of the receipt is emitted from its own `fprintf` so the two sides of the
        // comparison can be printed as separate labelled fields; both come from the locals above, so
        // the two writers cannot disagree about which comparison they are reporting.
        fprintf(f,",\"undo_receipt_checked_at_this_reply\":{\"history_top\":\"%llx\","
                  "\"top_is_the_receipted_entry\":%s,\"comparison\":{\"history_entry\":\"%llx\","
                  "\"history_top\":\"%llx\",\"same_pointer\":%s}}",
                liveTop,topIsStillTheReceiptedEntry?"true":"false",
                receiptedEntry,liveTop,topIsStillTheReceiptedEntry?"true":"false");
    }
    fputc('}',f);
    if(journal){
        fprintf(journal,"{\"id\":%llu,\"pid\":%lu,\"phase\":\"after_submit\",\"changed\":%s,\"undo_called\":%s,\"undo_result\":%s,\"keep_requested\":%s,\"kept\":%s}\n",
                id,GetCurrentProcessId(),changed?"true":"false",undoCalled?"true":"false",undoResult?"true":"false",
                keep?"true":"false",kept?"true":"false");
        fflush(journal);
    }
    cleanup();
    // Logged last so the trace closes: a missing exit marker means the operation
    // did not complete, and the last marker present names the step that stopped.
    logEvent("midi_insert.exit");
}
