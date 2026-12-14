#include "bridge-edit-ambient.hpp"
// Typed value route over the already verified fresh resolver/snapshot/mode/history primitives.
// Include after frozen midi_note_time_edit.inc. Only this module's stage/expected-field policy differs.
#include "midi_event_value_stage.inc"
static double midiExpectedEncodedValue(int value){return value<=64?value*(1.0/128.0):(value-64)*(1.0/126.0)+.5;}
static bool midiEventValueEqual(const MidiNoteRead& before,const MidiNoteRead& after,uintptr_t target=0,const MidiEventValueChange* change=nullptr){
    if(before.count!=after.count||before.notes!=after.notes||before.otherChildren!=after.otherChildren)return false;
    for(int i=0;i<before.count;++i){auto a=before.rows[i];const auto* b=midiNoteTimeRow(after,a.eventId);if(!b)return false;
        if(change&&a.eventId==target){if(change->pitch)a.pitch=change->pitchValue;if(change->velocity){a.velocity=change->velocityValue;a.velocityNormalized=midiExpectedEncodedValue(change->velocityValue);}if(change->ccValue){a.controllerValue=change->ccValueValue;a.controllerNormalized=midiExpectedEncodedValue(change->ccValueValue);}}
        if(a.vtableRaw!=b->vtableRaw||a.valuesRead!=b->valuesRead||a.vtableMatchesNoteClass!=b->vtableMatchesNoteClass||a.isController!=b->isController||a.controllerValuesRead!=b->controllerValuesRead||a.pitch!=b->pitch||a.velocity!=b->velocity||a.velocityNormalized!=b->velocityNormalized||a.controller!=b->controller||a.controllerValue!=b->controllerValue||a.controllerNormalized!=b->controllerNormalized||a.start!=b->start||a.duration!=b->duration)return false;
    }return true;
}
static bool parseMidiEventValueRequest(const char* argument,MidiNoteTimeRequest& selector,MidiEventValueChange& change,const char** error){
    char selection[4096]={};size_t used=0;if(!argument||!*argument){*error="missing_existing_value_request";return false;}
    for(const char* cursor=argument;*cursor;){const char* end=strchr(cursor,':');size_t n=end?(size_t)(end-cursor):strlen(cursor);if(!n||n>=4096){*error="invalid_value_section";return false;}char section[4096]={};memcpy(section,cursor,n);
        bool* seen=nullptr;int* value=nullptr;const char* text=nullptr;
        if(!strncmp(section,"pitch=",6)){seen=&change.pitch;value=&change.pitchValue;text=section+6;}
        else if(!strncmp(section,"velocity=",9)){seen=&change.velocity;value=&change.velocityValue;text=section+9;}
        else if(!strncmp(section,"cc_value=",9)){seen=&change.ccValue;value=&change.ccValueValue;text=section+9;}
        if(seen){if(*seen){*error="duplicate_value_field";return false;}char* tail=nullptr;long v=strtol(text,&tail,10);if(tail==text||*tail||v<0||v>127){*error="value_out_of_range";return false;}*seen=true;*value=(int)v;}
        else if(!strncmp(section,"part=",5)||!strncmp(section,"part_id=",8)||!strncmp(section,"part_path=",10)||!strncmp(section,"event_id=",9)||!strncmp(section,"index=",6)){if(used+n+10>=sizeof(selection)){*error="selector_too_long";return false;}if(used)selection[used++]=':';memcpy(selection+used,section,n);used+=n;}
        else{*error="unknown_value_section";return false;}
        if(!end)break;cursor=end+1;if(!*cursor){*error="empty_trailing_section";return false;}
    }
    if(!(change.pitch||change.velocity||change.ccValue)||(change.ccValue&&(change.pitch||change.velocity))){*error="one_event_note_fields_or_cc_value_required";return false;}
    // Reuse the frozen Part/event selector parser; the dummy time satisfies its grammar only.
    memcpy(selection+used,":start=0",9);if(!parseMidiNoteTimeRequest(selection,selector)){*error=selector.error;return false;}return true;
}
static void emitMidiEventValueRow(FILE* f,const MidiNoteRow* r){
    if(!r){fputs("null",f);return;}fprintf(f,"{\"event_id\":\"%llx\",\"kind\":\"%s\",\"start_seconds\":%.17g,",(unsigned long long)r->eventId,r->isController?"controller":"note",r->start);
    if(r->isController)fprintf(f,"\"controller\":%d,\"value\":%d,\"normalized_value\":%.17g,\"duration_seconds\":null}",r->controller,r->controllerValue,r->controllerNormalized);
    else fprintf(f,"\"pitch\":%d,\"velocity\":%d,\"normalized_velocity\":%.17g,\"duration_seconds\":%.17g}",r->pitch,r->velocity,r->velocityNormalized,r->duration);
}
// Cross-request receipt is identity-only; no cached native interface is owned or dereferenced.
struct MidiEventValueReceiptTokens {uintptr_t projectToken=0,historyToken=0,topToken=0,previousToken=0,partId=0,eventId=0;wchar_t label[256]={};MidiNoteRead before,after;bool valid=false;};
static MidiEventValueReceiptTokens midiEventValueReceipt;
static unsigned long long midiEventValueLabelSerial=0;
static void midiEventValueHistoryLabel(wchar_t* output,size_t capacity,unsigned long long id){swprintf_s(output,capacity,L"Codex existing MIDI values %lu %llu %llu",GetCurrentProcessId(),id,++midiEventValueLabelSerial);}
static void clearMidiEventReceipt(MidiEventValueReceiptTokens& r){r.projectToken=r.historyToken=r.topToken=r.previousToken=r.partId=r.eventId=0;r.label[0]=0;r.valid=false;}
static void clearMidiEventValueReceipt(){midiLegacyClear(1);clearMidiEventReceipt(midiEventValueReceipt);}
static void storeMidiEventValueReceipt(MidiEventValueReceiptTokens& r,BridgeUnknown* currentProject,void* currentHistory,void* currentTop,void* previousTop,uintptr_t partId,uintptr_t eventId,const wchar_t* label,const MidiNoteRead& before,const MidiNoteRead& after){
    clearMidiEventReceipt(r);r.projectToken=(uintptr_t)currentProject;r.historyToken=(uintptr_t)currentHistory;r.topToken=(uintptr_t)currentTop;r.previousToken=(uintptr_t)previousTop;r.partId=partId;r.eventId=eventId;wcscpy_s(r.label,label);r.before=before;r.after=after;r.valid=true;
}
static bool midiValueCurrentHistoryLabel(void* freshTop,const wchar_t* wanted){return freshTop&&supportedHistoryEntry(freshTop)&&ownedHistoryLabel(freshTop,wanted);}
using MidiValueFreshLabelCheck=bool(*)(void*,const wchar_t*);
static bool midiEventValueReceiptMatchesCurrent(const MidiEventValueReceiptTokens& r,BridgeUnknown* currentProject,void* currentHistory,void* currentTop,bool inhibited,MidiValueFreshLabelCheck checkLabel){
    // Always invoke label reader on FRESH top. Old tokens are integer comparisons only (ABA guard).
    return r.valid&&currentProject&&currentHistory&&currentTop&&!inhibited&&r.projectToken==(uintptr_t)currentProject&&r.historyToken==(uintptr_t)currentHistory&&r.topToken==(uintptr_t)currentTop&&r.label[0]&&checkLabel&&checkLabel(currentTop,r.label);
}
// Hooks invalidate metadata only; natural manual Close/Quit no longer depends on cleanup being called.
// Small shared transaction channel: target resolver/readback/mode helpers are reused, stage policy is typed.
static void runMidiEventValueTransaction(FILE* f,unsigned long long id,const MidiNoteTimeRequest& selector,const MidiEventValueChange& change){
    using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
    auto host=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));BridgeUnknown* project=currentProjectOwned();BridgeUnknown* edit=nullptr;BridgeUnknown* event=nullptr;BridgeUnknown* prior=nullptr;MidiCensusFind find;bool submitted=false,precommit=false;
    auto cleanup=[&](){if(event)event->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(project)project->release();};
    auto fail=[&](const char* why){fputs("\"ok\":false,\"error\":",f);jsonString(f,why);fprintf(f,",\"submitted\":%s,\"precommit_unchanged\":%s,\"effect_verified\":false}",submitted?"true":"false",precommit?"true":"false");cleanup();};
    if(midiEventValueReceipt.valid&&(!project||(uintptr_t)project!=midiEventValueReceipt.projectToken))clearMidiEventValueReceipt();
    if(!project){fail("no_current_project");return;}if(!midiEventValueBinary(host)){fail("unsupported_typed_value_binary");return;}
    const char* error=nullptr;void* history=checkedProjectHistory(project,&error);if(!history){fail(error);return;}if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));   /*build 51 (live build 49: CC value refused during a take): the controller edit's take path*/void* previous=bridge_edit::top<Entry>(history);if(midiEventValueReceipt.valid&&((uintptr_t)history!=midiEventValueReceipt.historyToken||(uintptr_t)previous!=midiEventValueReceipt.topToken))clearMidiEventValueReceipt();if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
    auto same=[&](){auto p=currentProjectOwned();const char* e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
    if(!midiNoteTimeResolve(project,selector.part,find)){fail(find.targetError?find.targetError:"part_resolution_failed");return;}uintptr_t partId=(uintptr_t)find.event;
    midiNoteReadReset(midiNoteTimeBefore);if(!(midiNoteTimeSnapshot(project,partId,midiNoteTimeBefore)&&midiLegacyCapture(1,0,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeBefore))){fail("before_snapshot_incomplete");return;}
    const MidiNoteRow* target=nullptr;int chosen=-1;for(int i=0;i<midiNoteTimeBefore.count;++i){const auto& row=midiNoteTimeBefore.rows[i];if((!selector.hasEvent||row.eventId==selector.eventId)&&(!selector.hasIndex||i==selector.index)){target=&row;chosen=i;break;}}
    if(!target){fail("selected_event_not_in_fresh_part");return;}if((change.ccValue&&(!target->isController||!target->controllerValuesRead))||(!change.ccValue&&(!target->vtableMatchesNoteClass||!target->valuesRead))){fail("typed_value_change_role_mismatch");return;}uintptr_t eventId=target->eventId;
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);BridgeUnknown* it=slot<Iterator>(find.event,28)(find.event);int walked=0;if(it){while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);if((uintptr_t)child==eventId){if(child)child->query(genericEventID,reinterpret_cast<void**>(&event));break;}}it->release();}
    if(!event||(uintptr_t)event!=eventId){fail("existing_event_identity_changed");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit))!=OK||!edit){fail("edit_aggregate_unavailable");return;}void* vt=nullptr;if(!nativePointerAt(edit,0,&vt)||vt!=host+0x61d3c30||!midiNoteTimeBinary(host)){fail("unsupported_edit_aggregate");return;}
    if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("edit_mode_zero_rejected");return;}
    auto stage=stageMidiExistingEventValue(event,find.partContext,edit,host,change);
    midiNoteReadReset(midiNoteTimeQueued);precommit=(midiNoteTimeSnapshot(project,partId,midiNoteTimeQueued)&&midiLegacyCapture(1,1,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued)&&midiLegacyQueuedEqual(1))&&midiEventValueEqual(midiNoteTimeBefore,midiNoteTimeQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous;
    if(stage.error||!precommit){fail(stage.error?stage.error:"queued_value_commands_changed_precommit_fields");return;}
    wchar_t label[256]={};midiEventValueHistoryLabel(label,256,id);logEvent("midi_event_value.submit");bridge_edit::submit(edit,project,label);submitted=true;logEvent("midi_event_value.submitted");
    void* top=bridge_edit::top<Entry>(history);bool ownership=same()&&top&&top!=previous&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));midiNoteReadReset(midiNoteTimeAfter);bool read=(midiNoteTimeSnapshot(project,partId,midiNoteTimeAfter)&&midiLegacyCapture(1,2,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeAfter));bool effect=read&&midiEventValueEqual(midiNoteTimeBefore,midiNoteTimeAfter,eventId,&change)&&midiLegacyPayloadExpected(1,eventId,(change.pitch?MidiLegacyWord:0)|((change.velocity||change.ccValue)?MidiLegacyNorm:0),change.pitchValue,midiExpectedEncodedValue(change.velocity?change.velocityValue:change.ccValueValue));
    const bool takeOk=takeRec&&!ownership&&effect,takeNone=takeRec&&!ownership&&!effect&&read&&midiEventValueEqual(midiNoteTimeBefore,midiNoteTimeAfter);
    if(ownership&&read){storeMidiEventValueReceipt(midiEventValueReceipt,project,history,top,previous,partId,eventId,label,midiNoteTimeBefore,midiNoteTimeAfter);midiLegacyStore(1);}
    fprintf(f,"\"ok\":%s,\"submitted\":true,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"existing_object_typed_qi\":%s,\"typed_context_mcontext\":%s,\"child_index_before\":%d,\"before\":",(ownership||takeOk)&&effect?"true":"false",ownership?"true":"false",effect?"true":"false",read?"true":"false",ownership&&read?"true":"false",stage.typed_qi?"true":"false",stage.context_mcontext?"true":"false",chosen);emitMidiEventValueRow(f,target);fputs(",\"after\":",f);emitMidiEventValueRow(f,read?midiNoteTimeRow(midiNoteTimeAfter,eventId):nullptr);emitMidiPartResolution(f,find);if(takeRec&&!ownership)bridge_edit::takeReplyFields(f,takeOk,takeNone,true,false);   /*build 51: as the controller edit; this family keeps no unknown receipt*/fputs(",\"scope\":\"selected_existing_note_pitch_velocity_or_cc_value; positions_note_durations_and_other_verified_payloads_unchanged\",\"cc_number_channel_curve_written\":false}",f);cleanup();
}
static void editMidiEventValues(FILE* f,unsigned long long id,const char* argument){if(midiEventValueReceipt.valid){auto current=currentProjectOwned();if(!current||(uintptr_t)current!=midiEventValueReceipt.projectToken)clearMidiEventValueReceipt();if(current)current->release();}MidiNoteTimeRequest selector;MidiEventValueChange change;const char* error=nullptr;if(!parseMidiEventValueRequest(argument,selector,change,&error)){controlError(f,error);return;}runMidiEventValueTransaction(f,id,selector,change);}
static void undoMidiEventValues(FILE* f){
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto& r=midiEventValueReceipt;if(!r.valid){controlError(f,"no_owned_event_value_receipt");return;}auto project=currentProjectOwned();const char* error=nullptr;void* history=project?checkedProjectHistory(project,&error):nullptr;
    void* freshTop=history?bridge_edit::top<Entry>(history):nullptr;bool owned=midiEventValueReceiptMatchesCurrent(r,project,history,freshTop,history?bridge_edit::historyBusy(slot<Flag>(history,14)(history)):true,midiValueCurrentHistoryLabel);if(!owned){clearMidiEventValueReceipt();if(project)project->release();controlError(f,"owned_value_history_is_not_current_top");return;}
    midiNoteReadReset(midiNoteTimeQueued);if(!(midiNoteTimeSnapshot(project,r.partId,midiNoteTimeQueued)&&midiLegacyCapture(1,1,project,r.partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued))||!midiEventValueEqual(r.after,midiNoteTimeQueued)||!midiLegacyReceiptEqual(1,false)){clearMidiEventValueReceipt();project->release();controlError(f,"event_values_changed_since_owned_receipt");return;}
    bool invoked=bridge_edit::step<Flag>(history,5);midiNoteReadReset(midiNoteTimeQueued);bool read=(midiNoteTimeSnapshot(project,r.partId,midiNoteTimeQueued)&&midiLegacyCapture(1,1,project,r.partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued));bool restored=invoked&&read&&midiEventValueEqual(r.before,midiNoteTimeQueued)&&(uintptr_t)bridge_edit::top<Entry>(history)==r.previousToken&&midiLegacyReceiptEqual(1,true);
    fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"native_undo_verified\":%s,\"restored_before_snapshot\":%s,\"after_undo\":",restored?"true":"false",invoked?"true":"false",restored?"true":"false",restored?"true":"false");emitMidiEventValueRow(f,read?midiNoteTimeRow(midiNoteTimeQueued,r.eventId):nullptr);fputs("}",f);project->release();if(restored){clearMidiEventReceipt(r);midiLegacyClear(1);}
}
