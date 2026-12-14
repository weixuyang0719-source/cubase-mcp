#include "bridge-edit-ambient.hpp"
// General MIDI note insertion: N notes with caller-supplied pitch, velocity and
// raw time coordinates, in ONE mode0 transaction with our own history label.
// Routing lives in crud_bridge.inc and multi_bridge.inc; the dispatcher strips the operation
// prefix before calling, so the payload never contains it.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   insert_midi_cc:<count>|<partDuration>|p,v,start,dur;...
//                                      MUTATING: creates one MIDI track, one part and
//                                      <count> notes, then offers native Undo by receipt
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

struct MidiCCSpec { int controller=1; int value=64; double start=0.0; double duration=1.0;
    // `dump` is an OPTION ON THIS RUN, not a field of the event: it makes the handler report the LIVE
    // object's bytes while the two values are still in it. It is carried on the spec (rather than as a
    // fifth wire field) because the wire grammar for this operation is shared with the note path down
    // to the comma count, and adding a field would fork it. One flag for the whole request is enough,
    // and the first note's flag is the one that counts.
    bool dump=false; };
struct MidiCCDial {
    bool ok=false;
    const char* error=nullptr;
    double duration=4.0;
    // THE RUN-LEVEL COPY of the flag. The handler asks the DIAL, not the first spec, so the report does
    // not depend on the loop index reaching zero first -- and so a future change to the parse order
    // cannot silently turn the dump off.
    bool dump=false;
    std::vector<MidiCCSpec> notes;
};

// parseRawDouble, pluginWireUInt, trackProbeCount, checkedProjectHistory and the edit-aggregate
// helpers are NOT redefined here. This file began as a copy of `midi_note_insert.inc`, and a copy that
// keeps the original's helpers collides with them: both land in ONE translation unit, so the build
// stopped on `MidiNoteDial` being redefined and `parseRawDouble` having two bodies. What stays here is
// only what differs -- the event class, its two fields, and the wire grammar.
//
// The bound is its own constant, for the same reason: `midiMaxNotes` is defined by the note file, and
// re-declaring it here (or reusing its name for a different meaning) is how the copy broke the build.
static const int midiMaxCC=bridge_ceiling::kRequestItems;   // build 45: was 32

// Dry run: parse and validate everything, touch nothing.
//
// `spec` is the payload only: the dispatcher strips the operation prefix before
// calling, so re-checking it here would reject every valid request (which it did).
static MidiCCDial dialMidiCC(const char* spec){
    MidiCCDial dial;
    const char* cursor=spec;
    // ── `dump=1|` IS A PREFIX ON THIS OPERATION'S PAYLOAD, AND IT HAS TO BE ───────────────────────
    //
    // MEASURED, and it cost one request: `insert_midi_cc:KEEP|1|4|dump=1,1,101,0,1` answered
    // `note_count_out_of_range`, and then the same payload without `KEEP|` ALSO answered
    // `note_count_out_of_range` -- because the count field is parsed by `pluginWireUInt` and neither
    // flag belongs in it. The `KEEP|` form the NOTE half gained does NOT exist on this operation: the
    // two share a wire grammar down to the comma count, and a flag invented for one of them lands in
    // the other's count field.
    //
    // So the flag is consumed HERE, before the count, exactly as `KEEP|` is consumed in
    // `midi_note_insert.inc`, and for the same reason: `dump=1|` shares no character class with a
    // decimal count, so the two cannot be confused under any reading.
    if(cursor&&!strncmp(cursor,"dump=1|",7)){dial.dump=true;cursor+=7;}
    if(!cursor||!*cursor){dial.error="empty_request";return dial;}
    const char* pipe=strchr(cursor,'|');
    if(!pipe){dial.error="missing_note_count";return dial;}
    unsigned long long wanted=0;
    if(!pluginWireUInt(cursor,pipe,10,midiMaxCC,&wanted)||wanted<1){dial.error="note_count_out_of_range";return dial;}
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
        unsigned long long controller=0,value=0;
        MidiCCSpec spec;
        // `dump=1` as the FIRST character of the note list turns on the live-bytes report. It shares no
        // character class with a controller number (all digits), so it cannot be confused with one.
        if(i==0&&!strncmp(cursor,"dump=1,",7)){spec.dump=true;cursor+=7;
            if(!*cursor){dial.error="dump_flag_with_no_spec_after_it";return dial;}
            p1=strchr(cursor,',');if(!p1||p1>=end){dial.error="note_missing_velocity";return dial;}
            p2=strchr(p1+1,',');if(!p2||p2>=end){dial.error="note_missing_start";return dial;}
            p3=strchr(p2+1,',');if(!p3||p3>=end){dial.error="note_missing_duration";return dial;}}
        // Both fields are 7-bit on the wire. The CONTROLLER number is 0..127; the VALUE is 0..127 as
        // well (a controller value is a 7-bit quantity, and 0 is legal -- it is not a note-off here, so
        // unlike velocity there is no lower bound to enforce).
        if(!pluginWireUInt(cursor,p1,10,127,&controller)){dial.error="controller_out_of_range";return dial;}
        if(!pluginWireUInt(p1+1,p2,10,127,&value)){dial.error="controller_value_out_of_range";return dial;}
        // p3 already sits ON the last comma, so the duration runs from p3+1.
        // Passing p3 here made every request fail as note_duration_not_a_number.
        if(!parseRawDouble(p2+1,p3,&spec.start)){dial.error="cc_start_not_a_number";return dial;}
        if(!parseRawDouble(p3+1,end,&spec.duration)){dial.error="cc_duration_not_a_number";return dial;}
        if(!(spec.duration>0.0)||!(spec.duration<1.0e9)){dial.error="cc_duration_out_of_range";return dial;}
        if(!(spec.start>=0.0)){dial.error="cc_start_negative";return dial;}
        spec.controller=static_cast<int>(controller);spec.value=static_cast<int>(value);
        if(spec.dump)dial.dump=true;
        dial.notes.push_back(spec);
        cursor=(*end==';')?end+1:end;
        if(i+1<wanted&&!*cursor){dial.error="cc_count_exceeds_payload";return dial;}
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
// ── THE LIVE-OBJECT DUMP, EMITTED FROM THE REPLY'S OWN BODY ──────────────────────────────────────
//
// WHY IT MOVED. The first version of this block emitted `,\"live_object_dump\":{...}` from INSIDE the
// value loop, i.e. BEFORE the handler had written any of the reply -- so the reply began with the
// operation's own `{`, then the dump's `,`, and only then the real fields:
//
//     {"id":...,"protocol":1,,"live_object_dump":{...
//
// which is a DOUBLE COMMA and unparseable. The client reported `Expecting property name enclosed in
// double quotes: line 1 column 66` -- the fifth malformed reply of this session, and the second one
// found by PARSING THE CAPTURED BYTES rather than by reading the code. The dump is now emitted from
// inside the reply, after the fields that precede it, which is where a field belongs.
static void emitMidiCCLiveDump(FILE* f,BridgeUnknown* note,int controller,int value){
    if(!note)return;
    MidiCensusImage image=midiCensusImage();
    const unsigned char* base=reinterpret_cast<const unsigned char*>(note);
    static const char* hexDigits="0123456789abcdef";
    unsigned long long slotRva[2]={0,0};
    bool slotIsCode[2]={false,false};
    for(int which=0;which<2;++which){
        const int index=which?9:8;
        void* vt=nullptr;
        if(!nativePointerAt(note,0,&vt)||!vt)break;
        const unsigned char* entry=reinterpret_cast<const unsigned char*>(vt)+
                                    static_cast<size_t>(index)*8;
        if(!readableNative(entry,8))break;
        void* target=nullptr;
        memcpy(&target,entry,8);
        if(!target)break;
        MEMORY_BASIC_INFORMATION info{};
        if(VirtualQuery(target,&info,sizeof(info))!=sizeof(info))break;
        if(reinterpret_cast<unsigned long long>(info.AllocationBase)!=
           reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr)))break;
        if(!(info.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|
                           PAGE_EXECUTE_WRITECOPY)))break;
        slotIsCode[which]=true;
        slotRva[which]=reinterpret_cast<unsigned long long>(target)-
                      reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr));
    }
    fprintf(f,",\"live_object_dump\":{\"why\":\"read while the two fields hold the values the operation "
              "just wrote and verified, on the object the operation owns -- NOT on an object the broker "
              "hands back, whose accessors measured 0\","
              "\"controller_written\":%d,\"value_written\":%d,\"view\":\"%llx\",\"bytes_per_row\":16,",
            controller,value,reinterpret_cast<unsigned long long>(base));
    const unsigned char* regions[2]={base,nullptr};
    const char* names[2]={"object","subobject_at_plus_28"};
    long spans[2]={0xC0,0x80};
    if(readableNative(base+0x28,sizeof(void*))){
        void* inner=nullptr;
        memcpy(&inner,base+0x28,sizeof(inner));
        if(readableNative(inner,0x80))regions[1]=reinterpret_cast<const unsigned char*>(inner);
    }
    fputs("\"regions\":[",f);
    int emitted=0;
    for(int region=0;region<2;++region){
        if(!regions[region])continue;
        if(emitted)fputc(',',f);
        ++emitted;
        fprintf(f,"{\"name\":\"%s\",\"base\":\"%llx\",\"rows\":[",names[region],
                reinterpret_cast<unsigned long long>(regions[region]));
        int rows=0;
        for(long span=0;span<spans[region];span+=16){
            const unsigned char* row=regions[region]+span;
            if(!readableNative(row,16))break;
            if(rows)fputc(',',f);
            fprintf(f,"{\"at\":%ld,\"hex\":\"",span);
            for(int i=0;i<16;++i){
                fputc(hexDigits[(row[i]>>4)&0xF],f);fputc(hexDigits[row[i]&0xF],f);
            }
            fputs("\",\"ascii\":\"",f);
            for(int i=0;i<16;++i){
                const unsigned char byte=row[i];
                if(byte>=0x20&&byte<0x7F&&byte!='"'&&byte!='\\')fputc(byte,f);
                else fprintf(f,"\\u%04x",static_cast<unsigned>(byte));
            }
            fputs("\"}",f);
            ++rows;
        }
        fprintf(f,"],\"rows_read\":%d}",rows);
    }
    fprintf(f,"],\"regions_read\":%d,",emitted);
    fprintf(f,"\"slot_8_rva\":\"%llx\",\"slot_9_rva\":\"%llx\","
              "\"slot_8_is_host_code\":%s,\"slot_9_is_host_code\":%s,\"view_vtable_rva\":",
            slotRva[0],slotRva[1],slotIsCode[0]?"true":"false",slotIsCode[1]?"true":"false");
    {
        void* vt=nullptr;
        unsigned long long rva=0;
        if(nativePointerAt(note,0,&vt)&&vt&&midiCensusInImage(image,vt)){
            rva=reinterpret_cast<unsigned long long>(vt)-
                reinterpret_cast<unsigned long long>(image.base);
        }
        fprintf(f,"\"%llx\"",rva);
    }
    fputc('}',f);
}

static void insertMidiCC(FILE* f,unsigned long long id,const char* spec,bool keepForReview){
    logEvent("midi_insert.enter");
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Factory=BridgeUnknown*(*)(void*,const char*);using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Add=Result(*)(void*,void*,void*);using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);

    MidiCCDial dial=dialMidiCC(spec);
    BridgeUnknown* liveDumpNote=nullptr;   // set when `dump=1|` asked for the live bytes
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
    swprintf_s(name,L"CODEX_MIDI_CC_%lu_%llu",GetCurrentProcessId(),id);
    swprintf_s(label,L"Codex MIDI CC insert %lu %llu",GetCurrentProcessId(),id);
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

    wchar_t path[1024];swprintf_s(path,L"%lsmidi-cc-insert-journal.jsonl",bridgeDir);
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
    if(slot<Init>(content.init,7)(content.init,L"CODEX_MIDI_CC_PART",created)!=OK){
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
        const MidiCCSpec& spec=dial.notes[i];
        BridgeUnknown* note=nullptr;
        // THE EVENT CLASS IS ADDRESSED BY ITS 16-BYTE INTERFACE UID, not by the private broker id the
        // note path uses. The UID came from the anchor's NEIGHBOURHOOD: `midiProbeNoteID` is one entry of
        // a contiguous interface-UID array in `.rdata`, `inspect_broker_uid` resolved nine consecutive
        // entries while rejecting eight adjacent non-UID values, and a static join then named this one
        // `MMidiController` (`28d5fdfd-ac39-2147-8ae5-61e2fcf7ff81`). The note path needs its constant
        // because it already existed; this route needs no per-class constant, which is why it
        // generalises to the other five event classes by changing this one array.
        static const unsigned char controllerViewUID[16]=
            {0x28,0xd5,0xfd,0xfd,0xac,0x39,0x21,0x47,0x8a,0xe5,0x61,0xe2,0xfc,0xf7,0xff,0x81};
        if(slot<Lookup>(liveBroker,3)(liveBroker,controllerViewUID,reinterpret_cast<void**>(&note))!=OK||!note){
            fail("raw_MIDI_controller_view_unavailable");return;}
        note->addRef();                       // retained typed view
        noteTyped.push_back(note);
        BridgeUnknown* ne=nullptr;
        if(note->query(genericEventID,reinterpret_cast<void**>(&ne))!=OK||!ne){
            fail("raw_MIDI_controller_event_unavailable");return;}
        noteEvent.push_back(ne);
        // Slots 6/7 and 8/9 are the family's two value accessors: the note path uses 6/7 for pitch and
        // 8/9 for velocity, and a static join shows the controller's view vtable SHARES slots 6 and 7
        // with the note (0x1bb40f0 / 0x1bb3a20). So the same pair carries the controller's first field
        // here -- its controller number -- and 8/9 its second, the value. THAT MAPPING IS THE HYPOTHESIS
        // THIS OPERATION TESTS. Measured beforehand: a write to these slots lands and reads back exactly
        // (100/127/143 all round-tripped), so a mismatch afterwards means the MAPPING is wrong rather
        // than that the setter failed -- and the reply names which field disagreed.
        if(slot<Set>(note,7)(note,nullptr,spec.controller,nullptr)!=OK||
           slot<Set>(note,9)(note,nullptr,spec.value,nullptr)!=OK){
            fail("raw_MIDI_controller_values_rejected");return;}
        if(slot<Get>(note,6)(note,nullptr)!=spec.controller||slot<Get>(note,8)(note,nullptr)!=spec.value){
            fail("raw_MIDI_controller_values_mismatch");return;}
        // ── WHERE THE TWO VALUES ACTUALLY LIVE, READ AS BYTES, ON THIS OBJECT, AT THIS MOMENT ─────
        //
        // WHY HERE AND NOT SOMEWHERE ELSE. Three attempts to locate the CC value's storage failed for
        // one reason, and it is worth stating so nobody repeats them: every one of them read an object
        // the BROKER hands back, and those objects are freshly constructed -- their slot 6 and slot 8
        // answer 0 (`probe_event_value:<cc uid>:scan=1` measured exactly that, while the note view
        // answers its real pitch), and the load-bearing pointer the value setter dereferences
        // (`view+0x28`) is null until something constructs the numeric field.
        //
        // THIS OBJECT IS DIFFERENT IN THE ONE WAY THAT MATTERS: it is the controller view whose fields
        // were JUST SET through the operation's own accessors (6/7 = controller, 8/9 = value, both
        // verified by read-back two lines above), so whatever the setter writes is present NOW.
        //
        // WHAT IS DUMPED, and why both:
        //   * `object` -- `view+0x00 .. +0xC0`, because `obj+0x60/0x62/0x68` are the documented field
        //     offsets and a 16-byte UID/value needs room either side;
        //   * `subobject_at_plus_28` -- `*(view+0x28) .. +0x80`, because the documented value getter is
        //     `add rcx,0x28 ; call 0x429d200`, i.e. the VALUE may live in a sub-object that the setter
        //     lazily creates. Reading both is what turns "the field is not where the document says"
        //     into "the field is HERE", and the search for the written values (controller and value,
        //     both caller-chosen and both printed) is done by the caller, not by this probe -- a probe
        //     that reports the offset it found would be reporting its own guess.
        // THE LIVE OBJECT IS REMEMBERED, NOT WRITTEN HERE.
        // The dump used to be emitted from this point, which is INSIDE the value loop and
        // therefore BEFORE the reply object had been opened -- so the reply began
        // `{"id":...,"protocol":1,,"live_object_dump":{`, a double comma the client could only
        // report as a parse failure at column 66. It is emitted from inside the reply now
        // (`emitMidiCCLiveDump`), and this line only records which object to read.
        if(dial.dump)liveDumpNote=note;
        if(slot<Time>(ne,21)(ne,content.partContext,spec.start,nullptr)!=OK||
           slot<Time>(ne,23)(ne,content.partContext,spec.duration,nullptr)!=OK){
            fail("raw_MIDI_controller_time_rejected");return;}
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
    // ---------------------------------------------------------------- THE POST-SUBMIT READBACK
    //
    // WHY THIS EXISTS, and why the broker door cannot do it. The values above are read back on the
    // DETACHED object the broker's UID lookup returned, and that object is NOT the event that was
    // submitted: measured on domain 5, a fresh lookup after a successful `insert_midi_cc` reports
    // `read_before` 0/0, i.e. **every lookup returns a NEW instance**. So no second request can ever
    // show a committed value, and "6/7 is the controller number, 8/9 is the value" stayed `[候选]`
    // for exactly that reason.
    //
    // The only objects that carry the committed value are the part's OWN children, and this loop
    // already walks them (`slot 28` = iterator, `slot 4` = end, `slot 3` = next -- all three are used
    // by `midiRawChildCount` and by the verified note path). What it did with them was COUNT them.
    //
    // IT READS BYTES AND CALLS NOTHING ON THE CHILD, and that is a safety decision with a recorded
    // cost: the block below in the original file says "reading a submitted note's pitch/velocity hung
    // the host, and this cost two force-kills to locate because the native getter does not refuse a
    // stale object, it simply never returns". A byte read cannot hang -- `readableNative` gates it on
    // VirtualQuery -- and it is a STRONGER proof than a getter, because it shows the stored bytes
    // rather than what an accessor chooses to return through its own conversion.
    //
    // THE KNOWN ANSWER IS SEARCHED FOR, NOT ASSUMED. The request already knows the controller number
    // and the value it asked for, so the window is searched for them and every offset where they occur
    // is reported. That is deliberately robust to the one genuine ambiguity about these children:
    // whether the iterator hands back the object base or the `+0x40` sub-object. Under the view
    // reading the controller sits at child+0x22; under the object reading, at child+0x62. Either way
    // the search finds it and says WHERE, so the run proves the edit landed AND settles the base
    // rather than presupposing it.
    unsigned char childWindow[4][0xB0];
    unsigned long long childPointer[4]={};
    unsigned long long childVtable[4]={};
    unsigned long long childViewSlot[4]={};
    bool childWindowOk[4]={};
    int childControllerHits[4]={};
    int childValueHits[4]={};
    long childControllerOffsets[4][8]={};
    long childValueOffsets[4][8]={};
    int childCaptured=0;
    if(contentOk){
        using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
        BridgeUnknown* iterator=slot<Iterator>(content.partEvent,28)(content.partEvent);
        if(iterator){
            while(noteChildren<64&&!slot<End>(iterator,4)(iterator)){
                BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
                if(!child)break;
                ++noteChildren;
                if(childCaptured<4&&readableNative(child,0xB0)){
                    memcpy(childWindow[childCaptured],(const void*)child/* host bytes, not an object copy */,0xB0);
                    childWindowOk[childCaptured]=true;
                    childPointer[childCaptured]=reinterpret_cast<unsigned long long>(child);
                    void* childVt=nullptr;
                    if(nativePointerAt(child,0,&childVt)){
                        childVtable[childCaptured]=reinterpret_cast<unsigned long long>(childVt);
                    }
                    void* viewSlot=nullptr;
                    // The `+0x40` qword is where the constructor installs the typed-view vtable
                    // (`mov [rcx+0x40],0x5e60d20`), so it is reported with a classification: under the
                    // object reading it must be a DATA pointer into the host image, and under the view
                    // reading it is object data and will say so.
                    if(nativePointerAt(child,0x40,&viewSlot)){
                        childViewSlot[childCaptured]=reinterpret_cast<unsigned long long>(viewSlot);
                    }
                    if(static_cast<size_t>(childCaptured)<dial.notes.size()){
                        childControllerHits[childCaptured]=objectDumpFindU16(
                            childWindow[childCaptured],0xB0,
                            static_cast<unsigned>(dial.notes[childCaptured].controller),
                            childControllerOffsets[childCaptured],8);
                        childValueHits[childCaptured]=objectDumpFindU32(
                            childWindow[childCaptured],0xB0,
                            static_cast<unsigned>(dial.notes[childCaptured].value),
                            childValueOffsets[childCaptured],8);
                    }
                    ++childCaptured;
                }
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
    // What values_readback actually means, CORRECTED: the project is asked whether it holds the part
    // and how many events are under it, AND the event objects the iterator returned are read as BYTES
    // (`event_object_readback` below). The two earlier claims here are now false and are recorded
    // rather than deleted: `readback_scope` said "project_structure_only" and
    // `note_objects_read_after_submit` said false. A reply field that still said false while the reply
    // carried child bytes would mis-describe the run, which is the shape this repository keeps paying
    // for. What is STILL true: no ACCESSOR is called on a submitted object (reading one hung the host,
    // see the block above), and note times are never read.
    fprintf(f,"\"ok\":%s,\"scope\":\"midi_note_insert\",\"project_touched\":true,"
              "\"track_name\":\"%ls\",\"history_label\":\"%ls\",\"notes_requested\":%d,"
              "\"part_duration_seconds\":%.17g,\"time_unit\":\"seconds\","
              "\"unit_evidence\":\"time-unit-resolved.md\","
              "\"history_ownership\":%s,\"values_readback\":%s,\"track_inserted\":%s,"
              "\"readback_scope\":\"project_structure_and_real_child_bytes\","
              "\"note_objects_read_after_submit\":%s,"
              "\"note_objects_read_by\":\"raw byte read through the child pointers the part iterator "
              "returned; NO slot of the child is called, because reading a submitted event through its "
              "native getter hung the host and cost two force-kills\"",
            changed&&ownership?"true":"false",name,label,static_cast<int>(dial.notes.size()),
            dial.duration,ownership?"true":"false",valuesOk?"true":"false",changed?"true":"false",
            childCaptured>0?"true":"false");
    fputs(",\"notes\":[",f);
    for(size_t i=0;i<dial.notes.size();++i){
        if(i)fputc(',',f);
        // The field names follow the STRUCT, not the note file's copy of them: this file was copied from
        // midi_note_insert.inc and the journal writer still said `pitch`/`velocity` after the struct
        // became controller/value, which the compiler reports as "not a member" three hundred lines from
        // the rename. Copying a file renames nothing.
        fprintf(f,"{\"controller\":%d,\"value\":%d,\"start_raw\":%.17g,\"duration_raw\":%.17g}",
                dial.notes[i].controller,dial.notes[i].value,dial.notes[i].start,dial.notes[i].duration);
    }
    fputs("]",f);

    // ---------------------------------------------------------------- the readback, emitted
    //
    // The classification here uses the SAME helpers `dump_object_bytes` uses (object_bytes.inc), so
    // "the qword at child+0x40 is a DATA pointer into the host image" means the same thing in both
    // replies. Two copies of a classifier would eventually disagree, and the disagreement would look
    // like a fact about the host.
    {
        MidiCensusImage childImage=midiCensusImage();
        fprintf(f,",\"event_object_readback\":{\"children_captured\":%d,\"window_bytes\":176,"
                   "\"window_label_means\":\"offset from the CHILD pointer the part iterator "
                   "returned, in hex\",\"no_accessor_was_called\":true,"
                   "\"why_bytes_instead_of_the_accessor\":\"reading a submitted event through its "
                   "native getter hung the host twice (measured; the getter does not refuse a stale "
                   "object, it never returns), and a byte read is the stronger proof anyway because "
                   "it shows the stored bytes rather than what a conversion chooses to return\","
                   "\"known_answer_search\":\"the requested controller number and value are searched "
                   "for across the window and every offset they occur at is reported, because whether "
                   "the iterator returns the object base or the +0x40 sub-object is genuinely "
                   "ambiguous: 0x22 under the view reading, 0x62 under the object reading\","
                   "\"children\":[",childCaptured);
        for(int i=0;i<childCaptured;++i){
            if(i)fputc(',',f);
            char slotName[9]={};
            unsigned long long slotRva=0;
            const char* slotClass=objectDumpSectionClass(childImage,childViewSlot[i],slotName,&slotRva);
            fprintf(f,"{\"index\":%d,\"pointer\":\"%llx\",\"expected\":{\"controller\":%d,"
                       "\"value\":%d},",
                    i,childPointer[i],
                    i<static_cast<int>(dial.notes.size())?dial.notes[i].controller:0,
                    i<static_cast<int>(dial.notes.size())?dial.notes[i].value:0);
            fputs("\"vtable_at_plus0\":",f);
            emitObjectDumpQword(f,childImage,0,childVtable[i]);
            fprintf(f,",\"typed_view_pointer_at_plus40\":\"%llx\",\"typed_view_class\":",childViewSlot[i]);
            if(slotClass){
                fprintf(f,"\"%s\",\"typed_view_rva\":\"%llx\",\"typed_view_section\":\"%s\"",
                        slotClass,slotRva,slotName);
            }else{
                fputs("\"not_an_image_pointer\"",f);
            }
            fprintf(f,",\"controller_found_at_count\":%d,\"controller_found_at\":[",childControllerHits[i]);
            for(int k=0;k<childControllerHits[i]&&k<8;++k){
                if(k)fputc(',',f);
                fprintf(f,"\"0x%lx\"",childControllerOffsets[i][k]);
            }
            fprintf(f,"],\"value_found_at_count\":%d,\"value_found_at\":[",childValueHits[i]);
            for(int k=0;k<childValueHits[i]&&k<8;++k){
                if(k)fputc(',',f);
                fprintf(f,"\"0x%lx\"",childValueOffsets[i][k]);
            }
            // NO TRAILING COMMA HERE, and that is a fix rather than style. `emitObjectByteWindow`
            // and `emitObjectDumpQwords` each begin with their own `,`, so writing `],` and then
            // calling them produced `],,"rows_label_means"` -- a DOUBLE COMMA, and the client
            // reported it as `Expecting property name enclosed in double quotes: line 1 column 1996`
            // rather than as a refusal. It is the same defect the P0 lane found in
            // `marker_commands.inc:1145` (a format string ending in `,` followed by an `fputs`
            // beginning with one), and this lane has now produced it twice in one file.
            fputs("]", f);
            // The raw window and its classified qwords, so the search result can be checked against
            // the bytes that produced it instead of being taken on trust.
            if(childWindowOk[i]){
                emitObjectByteWindow(f,childWindow[i],0xB0,
                    "offset from the CHILD pointer, in hex");
                long counts[5]={};
                long classified=0;
                emitObjectDumpQwords(f,childImage,childWindow[i],0xB0,0,
                    "offset from the CHILD pointer, in hex",&classified,counts);
            }else{
                // THE OTHER HALF OF THE SAME FIX, and it is the one the `],` -> `]` edit above broke
                // if it stopped there. There is no emitter on this path, so the separator has to come
                // from here: with the comma gone from the line above, `]"rows":null` is invalid JSON
                // -- the SAME reply defect, moved from the readable path to the unreadable one. Two
                // branches, one separator, and each was written as if the other's convention applied.
                fputs(",\"rows\":null,\"qwords\":null,\"unreadable\":true",f);
            }
            // ── THE DUMP IS A REPLY FIELD, SO IT IS EMITTED FROM INSIDE THE REPLY ────────────────
            //
            // Its first version was emitted from the VALUE LOOP, i.e. before the reply object had been
            // opened by the `,` + `"event_object_readback"` block above, producing
            // `{"id":...,"protocol":1,,"live_object_dump":{...}` -- a double comma the client could only
            // report as a parse failure at column 66. The rule this lane has now broken five times, in
            // one sentence: **a writer that opens an object owns its leading comma, and a writer that
            // emits a field owns its own position -- neither may assume anything about a writer it
            // cannot see.**
            if(dial.dump){
                emitMidiCCLiveDump(f,liveDumpNote,
                                   dial.notes.empty()?0:dial.notes[0].controller,
                                   dial.notes.empty()?0:dial.notes[0].value);
            }
        }
        fputs("]}",f);
    }

    bool undoCalled=false,undoResult=false;
    logEvent("midi_insert.undo_begin");
    if(!keepForReview&&changed&&ownership&&same()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&
       bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)){
        undoCalled=true;undoResult=bridge_edit::step<Flag>(history,5);
    }
    logEvent("midi_insert.undo_done");
    TrackProbeCount after=trackProbeCount(project,name,event);
    logEvent("midi_insert.counted_after_undo");
    // NO CLOSING BRACE HERE. The reply object is closed ONCE, by the `}` at the end of this statement,
    // and the previous version closed it BEFORE these undo fields -- so they landed outside the object
    // and the client reported `Extra data: line 1 column 1818`. That is the same defect as the
    // `event_object_readback` comma: two writers, one brace, each assuming the other's convention.
    // One brace, one owner, and it is the one that also writes the undo fields.
    fprintf(f,",\"undo_called\":%s,\"undo_result\":%s,\"track_removed_by_undo\":%s,"
              "\"project_unchanged_after_undo\":%s,\"journal\":\"midi-cc-insert-journal.jsonl\"}",
            undoCalled?"true":"false",undoResult?"true":"false",
            (undoCalled&&after.complete&&after.total==before.total)?"true":"false",
            (undoCalled&&undoResult&&after.complete&&after.total==before.total)?"true":"false");
    if(journal){
        fprintf(journal,"{\"id\":%llu,\"pid\":%lu,\"phase\":\"after_submit\",\"changed\":%s,\"undo_called\":%s,\"undo_result\":%s}\n",
                id,GetCurrentProcessId(),changed?"true":"false",undoCalled?"true":"false",undoResult?"true":"false");
        fflush(journal);
    }
    cleanup();
    // Logged last so the trace closes: a missing exit marker means the operation
    // did not complete, and the last marker present names the step that stopped.
    logEvent("midi_insert.exit");
}
