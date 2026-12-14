#include "bridge-edit-ambient.hpp"
// Existing submitted-note timing; include after midi_event_time_context_route.inc.
#include "midi_note_time_transaction.inc"
struct MidiNoteTimeRequest{MidiNoteReadArgument part;uintptr_t eventId=0;int index=-1;bool hasEvent=false,hasIndex=false,hasStart=false,hasDuration=false;double start=0,duration=0;const char* error=nullptr;};
static bool parseMidiNoteTimeRequest(const char* argument,MidiNoteTimeRequest& r){
    char selector[4096]={};size_t used=0;if(!argument||!*argument){r.error="missing_note_time_request";return false;}
    for(const char* cursor=argument;*cursor;){const char* end=strchr(cursor,':');size_t n=end?(size_t)(end-cursor):strlen(cursor);if(!n||n>=4096){r.error="invalid_request_section";return false;}
        char s[4096]={};memcpy(s,cursor,n);
        if(!strncmp(s,"part=",5)||!strncmp(s,"part_id=",8)||!strncmp(s,"part_path=",10)){if(used+n+2>=sizeof(selector)){r.error="selector_too_long";return false;}if(used)selector[used++]=':';memcpy(selector+used,s,n);used+=n;}
        else if(!strncmp(s,"event_id=",9)){if(r.hasEvent){r.error="duplicate_event_id";return false;}size_t k=n-9;if(!k||k>16){r.error="invalid_event_id";return false;}for(size_t i=9;i<n;++i){int h=s[i]>='0'&&s[i]<='9'?s[i]-'0':s[i]>='a'&&s[i]<='f'?s[i]-'a'+10:s[i]>='A'&&s[i]<='F'?s[i]-'A'+10:-1;if(h<0){r.error="invalid_event_id";return false;}r.eventId=(r.eventId<<4)|(uintptr_t)h;}r.hasEvent=true;if(!r.eventId){r.error="invalid_event_id";return false;}}
        else if(!strncmp(s,"index=",6)){if(r.hasIndex){r.error="duplicate_index";return false;}char* tail=nullptr;long v=strtol(s+6,&tail,10);if(tail==s+6||*tail||v<0||v>=midiNoteReadCap){r.error="invalid_child_index";return false;}r.index=(int)v;r.hasIndex=true;}
        else if(!strncmp(s,"start=",6)||!strncmp(s,"duration=",9)){bool start=s[0]=='s';bool& seen=start?r.hasStart:r.hasDuration;if(seen){r.error="duplicate_time_field";return false;}const char* value=s+(start?6:9);char* tail=nullptr;double v=strtod(value,&tail);if(tail==value||*tail||!std::isfinite(v)||v<0||v>1000000||(!start&&v<=0)){r.error="invalid_time_seconds";return false;}seen=true;if(start)r.start=v;else r.duration=v;}
        else{r.error="unknown_note_time_section";return false;}
        if(!end)break;cursor=end+1;if(!*cursor){r.error="empty_trailing_section";return false;}
    }
    if(!midiNoteReadArgument(selector,&r.part)){r.error=r.part.error;return false;}
    if(!(r.part.hasPart||r.part.hasPartId||r.part.hasPartPath)){r.error="explicit_part_selector_required";return false;}
    if(!(r.hasEvent||r.hasIndex)){r.error="explicit_event_id_or_child_index_required";return false;}
    if(!(r.hasStart||r.hasDuration)){r.error="start_or_duration_required";return false;}return true;
}
// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool midiNoteTimeResolveUnguarded(BridgeUnknown* project,const MidiNoteReadArgument& options,MidiCensusFind& find,
        std::vector<MidiPartTargetCandidate>* observedParts);
static bool midiNoteTimeResolve(BridgeUnknown* project,const MidiNoteReadArgument& options,MidiCensusFind& find,
        std::vector<MidiPartTargetCandidate>* observedParts=nullptr){bool r=false;auto body=[&]{r=midiNoteTimeResolveUnguarded(project,options,find,observedParts);};if(!nativeGuardedWindow(body,"midiNoteTimeResolve")){return false;}return r;}
static bool midiNoteTimeResolveUnguarded(BridgeUnknown* project,const MidiNoteReadArgument& options,MidiCensusFind& find,
        std::vector<MidiPartTargetCandidate>* observedParts){
    NativeRegionCacheScope regions;   // build 48: read-only stretch (VirtualQuery answers reused; ~30-170 us each otherwise)
    if(observedParts){
        observedParts->clear();
        observedParts->reserve(4096);   // build 44: initial only; the walk grows it (R25)
    }
    BridgeUnknown* root=nullptr;if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){if(root)root->release();return false;}
    using Context=BridgeUnknown*(*)(void*,void*);BridgeUnknown* context=slot<Context>(project,16)(project,nullptr);
    wchar_t name[1024]={};bool utf8=!options.hasPart||MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,options.part,-1,name,1024)>0;
    if(utf8){MidiPartTargetSelector s;s.name=options.hasPart?name:nullptr;s.objectId=options.partId;s.pathLength=options.partPathLength;s.observedParts=observedParts;for(int i=0;i<s.pathLength;++i)s.path[i]=options.partPath[i];findMidiCensusEventSelected(root,context,s,find);}
    if(context)context->release();root->release();return utf8&&find.matched;
}
// build 54: cached read window under SEH (nativeGuardedWindow): a fault is a clean refusal, never a crash
static bool midiNoteTimeSnapshotUnguarded(BridgeUnknown* project,uintptr_t partId,MidiNoteRead& out);
static bool midiNoteTimeSnapshot(BridgeUnknown* project,uintptr_t partId,MidiNoteRead& out){bool r=false;auto body=[&]{r=midiNoteTimeSnapshotUnguarded(project,partId,out);};if(!nativeGuardedWindow(body,"midiNoteTimeSnapshot")){return false;}return r;}
static bool midiNoteTimeSnapshotUnguarded(BridgeUnknown* project,uintptr_t partId,MidiNoteRead& out){
    NativeRegionCacheScope regions;   // build 48: one read stretch for the whole Part read
    MidiNoteReadArgument options;options.partId=partId;options.hasPartId=true;MidiCensusFind find;
    bool found=midiNoteTimeResolve(project,options,find);if(found){auto image=midiCensusImage();midiNoteReadChildren(find.partContext,find.event,image,const_cast<unsigned char*>(image.base)+0x5f3bcc8,const_cast<unsigned char*>(image.base)+0x5f3bdd0,&out);}
    releaseMidiCensusFind(find);if(!found||out.truncated||out.timeUnreadable)return false;
    try{std::unordered_set<uintptr_t> seen;seen.reserve(size_t(out.count));   // build 45: hashed duplicate check (was O(n^2))
    for(int i=0;i<out.count;++i){const auto& r=out.rows[i];if(!r.timeRead||!std::isfinite(r.start)||!std::isfinite(r.duration)||(r.vtableMatchesNoteClass&&!r.valuesRead)||(r.isController&&!r.controllerValuesRead))return false;if(!seen.insert(r.eventId).second)return false;}return true;}catch(...){return false;}
}
static const MidiNoteRow* midiNoteTimeRow(const MidiNoteRead& r,uintptr_t id){int i=r.rowIndex.find(id,r.count,[&](int k){return r.rows[k].eventId;},r.rows.generation());return i<0?nullptr:&r.rows[i];}   // build 45: cached, verified lookup
static bool midiNoteTimeEqual(const MidiNoteRead& before,const MidiNoteRead& after,uintptr_t target=0,const MidiNoteTimeRequest* change=nullptr){
    if(before.count!=after.count||before.notes!=after.notes||before.otherChildren!=after.otherChildren)return false;
    for(int i=0;i<before.count;++i){const auto& a=before.rows[i];const auto* b=midiNoteTimeRow(after,a.eventId);if(!b||a.vtableRaw!=b->vtableRaw||a.valuesRead!=b->valuesRead||a.isController!=b->isController||a.controllerValuesRead!=b->controllerValuesRead||a.pitch!=b->pitch||a.velocity!=b->velocity||a.velocityNormalized!=b->velocityNormalized||a.controller!=b->controller||a.controllerValue!=b->controllerValue||a.controllerNormalized!=b->controllerNormalized)return false;
        double start=change&&a.eventId==target&&change->hasStart?change->start:a.start;double duration=change&&a.eventId==target&&change->hasDuration?change->duration:a.duration;
        bool targetStart=change&&a.eventId==target&&change->hasStart;bool targetDuration=change&&a.eventId==target&&change->hasDuration;
        // Build 50 (live build 46: a start-only move rolled back over 0.010000000000000009 -> 0.010000000000000064): the moved
        // Note keeps its musical length in ticks; its seconds duration is recomputed by the host from the new start, so it
        // is compared with the same 1e-9 s tolerance as the requested fields (far below half a tick at any tempo).
        const bool movedTarget=targetStart&&!targetDuration;
        // R80 (build 51): across a tempo change the seconds duration of a moved Note legitimately changes; the host keeps
        // its TICK length. With both stored lengths read, the moved Note is verified by its native length (bit-exact) and
        // its seconds duration is not compared. Without them the build-50 1e-9 s rule stays.
        const bool tickLength=movedTarget&&a.nativeRead&&b->nativeRead;
        if(tickLength&& compat_pins::compare(&a.nativeLength,&b->nativeLength,sizeof(double)))return false;
        if((targetStart?fabs(start-b->start)>1e-9:start!=b->start)||(!tickLength&&((targetDuration||movedTarget)?fabs(duration-b->duration)>1e-9:duration!=b->duration)))return false;
    }return true;
}
static MidiNoteRead midiNoteTimeBefore,midiNoteTimeQueued,midiNoteTimeAfter;
// Cross-request receipt fields are identity-only tokens: never dereference/release
// them. Each request freshly acquires its current project/history/top.
struct MidiNoteTimeReceipt{uintptr_t projectToken=0,entryToken=0,previousToken=0,historyToken=0,partId=0,eventId=0;wchar_t label[256]={};MidiNoteRead before,after;bool valid=false;};
static MidiNoteTimeReceipt midiNoteTimeReceipt;
static unsigned long long midiNoteTimeLabelSerial=0;
static void clearMidiNoteTimeReceipt(){midiLegacyClear(0);
    auto& r=midiNoteTimeReceipt;
    r.entryToken=r.previousToken=r.projectToken=r.historyToken=0;r.valid=false;
    r.partId=r.eventId=0;r.label[0]=0;
}
static void emitMidiNoteTimeRow(FILE* f,const MidiNoteRow* r){if(!r){fputs("null",f);return;}fprintf(f,"{\"event_id\":\"%llx\",\"pitch\":%d,\"velocity\":%d,\"start_seconds\":%.17g,\"duration_seconds\":%.17g}",(unsigned long long)r->eventId,r->pitch,r->velocity,r->start,r->duration);}
static void editMidiNoteTime(FILE* f,unsigned long long requestId,const char* argument){
    using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
    MidiNoteTimeRequest req;if(!parseMidiNoteTimeRequest(argument,req)){controlError(f,req.error);return;}
    auto host=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));if(!midiNoteRawLayout(host)||!midiNoteTimeBinary(host)){controlError(f,"unsupported_note_time_binary");return;}
    BridgeUnknown* project=currentProjectOwned();BridgeUnknown* edit=nullptr;BridgeUnknown* note=nullptr;BridgeUnknown* prior=nullptr;MidiCensusFind find;
    bool submitted=false,precommit=false;auto cleanup=[&](){if(note)note->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(project)project->release();};
    auto fail=[&](const char* why){fprintf(f,"\"ok\":false,\"error\":");jsonString(f,why);fprintf(f,",\"submitted\":%s,\"precommit_unchanged\":%s,\"effect_verified\":false,\"project_touched\":%s}",submitted?"true":"false",precommit?"true":"false",submitted?"true":"null");cleanup();};
    if(!project){fail("no_current_project");return;}const char* error=nullptr;void* history=checkedProjectHistory(project,&error);if(!history){fail(error);return;}if(bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail("history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    void* beforeTop=bridge_edit::top<Entry>(history);if(beforeTop){if(!supportedHistoryEntry(beforeTop)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)beforeTop;prior->addRef();}
    auto same=[&](){auto p=currentProjectOwned();const char* e=nullptr;bool ok=p&&p==project&&checkedProjectHistory(p,&e)==history;if(p)p->release();return ok;};
    if(!midiNoteTimeResolve(project,req.part,find)){fail(find.targetError?find.targetError:"part_resolution_failed");return;}uintptr_t partId=(uintptr_t)find.event;
    midiNoteReadReset(midiNoteTimeBefore);if(!(midiNoteTimeSnapshot(project,partId,midiNoteTimeBefore)&&midiLegacyCapture(0,0,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeBefore))){fail("before_snapshot_incomplete");return;}
    const MidiNoteRow* target=nullptr;int chosen=-1;for(int i=0;i<midiNoteTimeBefore.count;++i){auto& row=midiNoteTimeBefore.rows[i];if((!req.hasEvent||row.eventId==req.eventId)&&(!req.hasIndex||i==req.index)){target=&row;chosen=i;break;}}
    if(!target){fail("selected_event_not_in_fresh_part");return;}if(!target->vtableMatchesNoteClass||!target->valuesRead){fail("selected_event_is_not_a_stored_note");return;}uintptr_t eventId=target->eventId;
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);BridgeUnknown* it=slot<Iterator>(find.event,28)(find.event);int walked=0;
    if(it){while(walked++<midiNoteReadCap&&!slot<End>(it,4)(it)){auto child=slot<Next>(it,3)(it);if((uintptr_t)child==eventId){if(child)child->query(genericEventID,reinterpret_cast<void**>(&note));break;}}it->release();}
    if(!note||(uintptr_t)note!=eventId){fail("selected_note_generic_identity_changed");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,reinterpret_cast<void**>(&edit))!=OK||!edit){fail("edit_aggregate_unavailable");return;}
    void* editVt=nullptr;if(!nativePointerAt(edit,0,&editVt)||editVt!=host+0x61d3c30){fail("unsupported_edit_aggregate");return;}
    if(slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,host)){fail("edit_mode_zero_rejected");return;}
    auto staged=stageMidiExistingNoteTime(note,find.partContext,edit,host,req.hasStart,req.start,req.hasDuration,req.duration);
    midiNoteReadReset(midiNoteTimeQueued);precommit=(midiNoteTimeSnapshot(project,partId,midiNoteTimeQueued)&&midiLegacyCapture(0,1,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued)&&midiLegacyQueuedEqual(0))&&midiNoteTimeEqual(midiNoteTimeBefore,midiNoteTimeQueued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==beforeTop;
    if(staged.error||!precommit){fail(staged.error?staged.error:"queued_commands_changed_fields_before_submit");return;}
    if(midiNoteTimeLabelSerial==~0ULL){fail("note_time_label_serial_exhausted");return;}
    wchar_t label[256]={};swprintf_s(label,L"Codex existing note timing %lu %llu %llu",GetCurrentProcessId(),requestId,++midiNoteTimeLabelSerial);
    logEvent("midi_note_time.submit");bridge_edit::submit(edit,project,label);submitted=true;logEvent("midi_note_time.submitted");
    void* top=bridge_edit::top<Entry>(history);bool ownership=same()&&top&&top!=beforeTop&&ownedHistoryLabel(top,label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    midiNoteReadReset(midiNoteTimeAfter);bool afterRead=(midiNoteTimeSnapshot(project,partId,midiNoteTimeAfter)&&midiLegacyCapture(0,2,project,partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeAfter));bool effect=afterRead&&midiNoteTimeEqual(midiNoteTimeBefore,midiNoteTimeAfter,eventId,&req)&&midiLegacyPayloadExpected(0,eventId,0);const bool takeOk=takeRec&&!ownership&&effect,takeNone=takeRec&&!ownership&&!effect&&afterRead&&midiNoteTimeEqual(midiNoteTimeBefore,midiNoteTimeAfter);
    if(ownership&&afterRead){clearMidiNoteTimeReceipt();auto& r=midiNoteTimeReceipt;r.projectToken=(uintptr_t)project;r.entryToken=(uintptr_t)top;r.previousToken=(uintptr_t)prior;r.historyToken=(uintptr_t)history;r.partId=partId;r.eventId=eventId;wcscpy_s(r.label,label);r.before=midiNoteTimeBefore;r.after=midiNoteTimeAfter;r.valid=true;midiLegacyStore(0);}
    fprintf(f,"\"ok\":%s,\"submitted\":true,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"project_touched\":true,\"undo_available\":%s,\"child_index_before\":%d,\"before\":",(ownership||takeOk)&&effect?"true":"false",ownership?"true":"false",effect?"true":"false",afterRead?"true":"false",ownership&&afterRead?"true":"false",chosen);emitMidiNoteTimeRow(f,target);fputs(",\"after\":",f);emitMidiNoteTimeRow(f,afterRead?midiNoteTimeRow(midiNoteTimeAfter,eventId):nullptr);emitMidiPartResolution(f,find);if(takeRec&&!ownership)bridge_edit::takeReplyFields(f,takeOk,takeNone,true,false);   /*R24: this family keeps no unknown receipt*/fputs(",\"scope\":\"one_existing_note_time; other_child_times_and_verified_note_cc_payload_unchanged\",\"unit\":\"seconds\"}",f);cleanup();
}
static void undoMidiNoteTime(FILE* f){
    using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto& r=midiNoteTimeReceipt;if(!r.valid){controlError(f,"no_owned_note_time_receipt");return;}
    auto project=currentProjectOwned();const char* error=nullptr;void* history=project?checkedProjectHistory(project,&error):nullptr;
    void* freshTop=history?bridge_edit::top<Entry>(history):nullptr;
    bool owned=project&&(uintptr_t)project==r.projectToken&&(uintptr_t)history==r.historyToken&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&(uintptr_t)freshTop==r.entryToken&&freshTop&&supportedHistoryEntry(freshTop)&&ownedHistoryLabel(freshTop,r.label);
    if(!owned){clearMidiNoteTimeReceipt();if(project)project->release();controlError(f,"owned_note_time_history_is_not_current_top");return;}
    midiNoteReadReset(midiNoteTimeQueued);if(!(midiNoteTimeSnapshot(project,r.partId,midiNoteTimeQueued)&&midiLegacyCapture(0,1,project,r.partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued))||!midiNoteTimeEqual(r.after,midiNoteTimeQueued)||!midiLegacyReceiptEqual(0,false)){clearMidiNoteTimeReceipt();project->release();controlError(f,"note_time_changed_since_owned_receipt");return;}
    bool invoked=bridge_edit::step<Flag>(history,5);midiNoteReadReset(midiNoteTimeQueued);bool read=(midiNoteTimeSnapshot(project,r.partId,midiNoteTimeQueued)&&midiLegacyCapture(0,1,project,r.partId,(const unsigned char*)GetModuleHandleW(nullptr),midiNoteTimeQueued));bool restored=invoked&&read&&midiNoteTimeEqual(r.before,midiNoteTimeQueued)&&(uintptr_t)bridge_edit::top<Entry>(history)==r.previousToken&&midiLegacyReceiptEqual(0,true);
    fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"native_undo_verified\":%s,\"restored_before_snapshot\":%s,\"after_undo\":",restored?"true":"false",invoked?"true":"false",restored?"true":"false",restored?"true":"false");emitMidiNoteTimeRow(f,read?midiNoteTimeRow(midiNoteTimeQueued,r.eventId):nullptr);fputs("}",f);project->release();if(restored)clearMidiNoteTimeReceipt();
}
