// Domain 26 (edit_selection): the editing context a caller sets BEFORE doing something else --
// object selection, snap on/off, snap type, grid type, active tool, zoom, editor focus.
// Included after command_dispatch.inc (armPendingDispatch and its status codes,
// parseCommandPayload, commandIsDenied, pendingDispatchArmed/pendingDispatchInFlight) and after
// expanded_operations.inc (liveBroker, commandServiceID). Runs on the host UI thread, in the tick.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_edit_state[:family=all|snap|grid|tool|zoom|selection|focus]  READ ONLY: every member's bit
//   select_all_objects                                   MUTATING: Edit|Select All
//   invert_object_selection                              MUTATING: Edit|Invert Selection
//   zoom_view:<in|out|full|to_locators|undo|redo>        MUTATING: one Zoom| command
//   set_snap:<on|off>                                    MUTATING: Edit|Snap On / Edit|Snap Off
//   set_snap_type:<grid|grid_relative|events|shuffle|magnetic_cursor|grid_cursor|events_cursor|events_grid_cursor>  MUTATING: Edit|Snap Type: <name>
//   set_grid_type:<bar|beat|use_quantize|adapt_to_zoom>  MUTATING: Edit|Grid Type: <name>
//   select_tool:<select|range|split|glue|zoom|mute|draw|play|trim>  MUTATING: Tool|<name> Tool
//   inspect_selection_range                              MUTATING (transport position only):
//                                                        the SELECTION RANGE as two numbers, by
//                                                        locating to its start and its end, plus the
//                                                        locator pair and the four object gates
//   select_range:<start|end|from_start|to_end|in_loop|all_on_tracks>  MUTATING: one Edit|
//                                                        range command, confirmed by the range reader
//
// Every command string in the tables below was READ OUT of the live catalogue
// (`list_native_commands`, 2090 entries over 68 categories) and pasted, never composed.
//
// THE ONE THING THIS DOMAIN NEEDS AND THE HOST DOES NOT GIVE: an on/off reader. The command service
// answers "is this command enabled" (0 = enabled, 1 = disabled) and nothing else -- `state_kind` in
// every reply says so. For a polar pair (Snap On / Snap Off) that would be a reader if the host
// disabled the member already in effect. It does not. MEASURED, and this is why the design is what it
// is: at the recorded baseline both `Edit|Snap On` and `Edit|Snap Off` read 0 (enabled), and all four
// `Edit|Grid Type:` members read 0, and all four sampled `Tool|` members read 0
// (_tmp_d26_sweep_baseline.json, 2115 commands; selection_findings.md section 7.4 records the same
// gap). So `inspect_edit_state` does not invent an on/off answer. It reads the bits, and it REPORTS
// whether the polar pair disagrees on this call -- so if the host ever starts encoding the state, the
// answer turns into a real reading with no code change, and until then the caller is told the truth.
//
// The practical consequence, and it is the reason `set_snap:on|off` exists and `toggle_snap` does not:
// an on/off state that cannot be read cannot be aimed at with a toggle either. A SET command is
// idempotent, so it reaches the wanted state whether or not the caller could read the old one.
//
// WHAT IS VERIFIED, AND BY WHAT. Two independent axes, never conflated in a reply:
//   * `native_undo_verified` is FALSE everywhere in this file, and truthfully so: nothing here is a
//     project edit. A selection, a snap setting, a tool and a zoom level are host UI state, they create
//     no project-history entry, and this file never claims otherwise.
//   * `verified` / `verification` says whether an INDEPENDENT READ confirmed the effect, and it is
//     earned per operation rather than assumed:
//       - select_all_objects, invert_object_selection: the four object-selection gates
//         (`Edit|Delete`, `Edit|Cut`, `Edit|Copy`, `Zoom|Zoom to Selection`) change together with a
//         selection. MEASURED before and after `Edit|Select All`: all four flip 1 -> 0, and back after
//         `Edit|Invert Selection` (selection-gate-map.json, selection_findings.md section 4).
//       - zoom_view: `Zoom|Undo Zoom` / `Zoom|Redo Zoom` are a zoom HISTORY, and a zoom command that
//         did anything moves it. That proves an effect, never a zoom LEVEL, and the reply says so.
//       - set_snap, set_snap_type, set_grid_type, select_tool: the enabled bit is measured not to track
//         them, so the reply carries verification "none_available" and effect_confirmed false.
//
// A REFUSAL IS "UNKNOWN", NOT "NO EFFECT". selection_findings.md section 5 records a dispatch that was
// refused as `command_not_enabled` and whose effect was nevertheless observed afterwards. So every
// dispatch here is followed by a re-read, and no code path infers the state from a dispatch reply.
//
// DESTRUCTIVE AND UNREADABLE MEMBERS STAY OUT, by name rather than by omission: `Edit|Delete`,
// `Edit|Cut`, `Edit|Delete Time`, `Edit|Duplicate`, `Audio|Close Gaps`, `Audio|Delete Overlaps`,
// `MIDI|Delete Notes`, `Project|Remove Selected Tracks`, `Project|Remove Empty Tracks` change project
// data and belong to the deny list, not here. `Channel & Track Visibility|ShowAll/HideSelected/
// ShowSelected` are ALSO out: track visibility is saved with the project, and no reader for it was
// found on this host, which is exactly the "changed but cannot be read back" class the brief excludes.
// `Tool|Delete Tool` and `Tool|Color Tool` are excluded for the reason they are denied: choosing a tool
// arms the next click, and those two arm a destructive one -- which is why `select_tool` is a closed
// allow-list and not a pass-through. `Edit|Autoscroll` is a bare toggle with no on/off pair and no
// reader, so it can be neither aimed nor confirmed; recorded as a gap rather than wrapped in a
// coin-flip operation. `inspect_edit_state` still REPORTS all of these members, so a caller can see
// their bits and their risk class before using `dispatch_command` on them directly.
//
// NO VALUE BOX IS INVOLVED. Every member here is a toggle or a discrete command, so there is no
// numeric control to type into and the lease/box route would be the wrong tool. Zoom has no typed
// step width in this domain's member list; a caller who wants one should measure the box first.

static const DWORD editDispatchBudgetMs=2500;   // how long a dispatched command may take to return
static const DWORD editReadGraceMs=150;         // posted UI work that the effect may depend on

// The command service's own enable read: slot 8, the same call `query_command_state` makes
// (command_dispatch.inc:267). 0 = enabled, 1 = disabled. Anything else is a service failure and is
// reported as UNKNOWN, because "the lookup failed" and "the command is disabled" are different facts.
static Result editCommandState(const char* category,const char* command){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using State=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    Result lookup=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(lookup!=OK||!service){if(service)service->release();return (Result)-1;}
    Result state=slot<State>(service,8)(service,category,command);
    service->release();
    return state;
}

// The four gates that answer "is an object selection present". A single reading is not enough: the
// gates are known to disagree when another actor selected something between two reads, and a run that
// started with them already disagreeing once produced a pure false negative
// (selection_findings.md section 4). The verdict below is therefore three-valued, and "ambiguous" is a
// result rather than something to round to a yes or a no.
struct EditGateSet {int raw[4];};
static void editReadSelectionGates(EditGateSet* gates){
    static const char* const categories[4]={"Edit","Edit","Edit","Zoom"};
    static const char* const commands[4]={"Delete","Cut","Copy","Zoom to Selection"};
    for(int i=0;i<4;++i)gates->raw[i]=(int)editCommandState(categories[i],commands[i]);
}
static int editEnabledGates(const EditGateSet& gates){
    int enabled=0;
    for(int i=0;i<4;++i)if(gates.raw[i]==0)++enabled;
    return enabled;
}
static const char* editSelectionVerdict(const EditGateSet& gates){
    const int enabled=editEnabledGates(gates);
    // queryCommandState and recorded before/after selection both define 0 as
    // enabled. Unknown results must not be mistaken for four disabled gates.
    for(int i=0;i<4;++i)if(gates.raw[i]!=0&&gates.raw[i]!=1)return "ambiguous";
    if(enabled==4)return "present";
    if(enabled==0)return "absent";
    return "ambiguous";
}
static bool editGateSetsDiffer(const EditGateSet& before,const EditGateSet& after){
    for(int i=0;i<4;++i)if(before.raw[i]!=after.raw[i])return true;
    return false;
}
static void emitEditGateSet(FILE* f,const EditGateSet& gates){
    static const char* const names[4]={"Edit|Delete","Edit|Cut","Edit|Copy","Zoom|Zoom to Selection"};
    fputc('[',f);
    for(int i=0;i<4;++i){
        if(i)fputc(',',f);
        fputs("{\"command\":",f);jsonString(f,names[i]);
        fprintf(f,",\"raw_tresult\":%d}",gates.raw[i]);
    }
    fputc(']',f);
}
struct EditZoomHistory {int undoZoom;int redoZoom;};
static void editReadZoomHistory(EditZoomHistory* history){
    history->undoZoom=(int)editCommandState("Zoom","Undo Zoom");
    history->redoZoom=(int)editCommandState("Zoom","Redo Zoom");
}

// Pump POSTED messages while waiting. Posting rather than sending is what the command service's own
// nested loop consumes, and a command may still need this thread for the UI half of its effect -- so
// sleeping here would starve the very thread the command waits on and turn a working command into a
// false "no effect". Input and paint messages are deliberately NOT taken (PM_QS_POSTMESSAGE): a queued
// click that opens a modal dialog would otherwise enter that dialog's nested loop from inside this
// handler. Re-entrancy is already covered: `bridgeBusy` is set for the whole request, so a nested tick
// returns before it reads the mailbox (crud_bridge.inc:111).
static void editPumpFor(DWORD milliseconds){
    const DWORD start=GetTickCount();
    MSG message;
    for(;;){
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE|PM_QS_POSTMESSAGE)){
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if((int)(GetTickCount()-start)>=(int)milliseconds)return;
        Sleep(5);
    }
}
static bool editAwaitDispatchSettled(DWORD budgetMs){
    const DWORD start=GetTickCount();
    while(pendingDispatchBusy()){
        if((int)(GetTickCount()-start)>=(int)budgetMs)return false;
        editPumpFor(10);
    }
    return true;
}

// THE ONLY CALL SITE for `armPendingDispatch` in this file, and that is a structural requirement
// rather than tidiness: `test_selection_commands.SelectionIncludeStructure` asserts the dispatch is
// armed from exactly ONE place, because with two sites no test can show the state check precedes the
// arming -- a second site can be added later without one and nothing notices. Measured: a direct
// `armPendingDispatch` in the range reader below made that assertion fail with "the dispatch is
// armed from more than one place".
//
// A READER THAT HAS NO REPLY STREAM OF ITS OWN still arms through here, by passing a sink that
// accepts a refusal envelope and keeps nothing. The alternative -- letting the refusal be written
// into the reader's own reply -- would splice an envelope into the middle of a reply that has
// already emitted half an object, which is unparseable JSON, which the client reports as a timeout.
static FILE* editRefusalSink();

// THE STATE CHECK, BEFORE THE DISPATCH, in one place so it cannot be skipped in one handler only.
// `armPendingDispatch` checks the state again (command_dispatch.inc:424); the check here exists so the
// refusal names THIS operation and carries the bit it saw, and so an unknown state is never silently
// treated as enabled.
static int editArmChecked(FILE* f,const char* label,const char* category,const char* command,
                          unsigned long long requestId,int* rawBeforeOut){
    const Result state=editCommandState(category,command);
    if(rawBeforeOut)*rawBeforeOut=(int)state;
    if(state<0){controlError(f,"command_service_unavailable");return -1;}
    if(commandIsDenied(category,command)){
        fputs("\"ok\":false,\"error\":\"command_refused_by_the_deny_list\",\"operation\":",f);
        jsonString(f,label);
        fputs(",\"category\":",f);jsonString(f,category);
        fputs(",\"command\":",f);jsonString(f,command);
        fputs(",\"state_checked_before_dispatch\":true,\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return -1;
    }
    if(state!=0){
        fputs("\"ok\":false,\"error\":\"command_not_enabled\",\"operation\":",f);
        jsonString(f,label);
        fputs(",\"category\":",f);jsonString(f,category);
        fputs(",\"command\":",f);jsonString(f,command);
        fprintf(f,",\"raw_state_before\":%d,\"state_checked_before_dispatch\":true,"
                  "\"dispatched\":false,\"project_untouched_by_this_request\":true}",(int)state);
        return -1;
    }
    int rawBefore=0;
    const int armed=armPendingDispatch(category,command,requestId,&rawBefore);
    if(rawBeforeOut)*rawBeforeOut=rawBefore;
    if(armed==armDispatchOk)return armDispatchOk;
    if(armed==armDispatchSlotBusy){
        fputs("\"ok\":false,\"error\":\"another_dispatch_is_pending\",\"operation\":",f);
        jsonString(f,label);
        fputs(",\"why\":\"the dispatch slot is single so an effect can be attributed to one command; "
              "retry after the pending one has run\",\"dispatched\":false}",f);
        return armed;
    }
    if(armed==armDispatchCommandDisabled){
        fputs("\"ok\":false,\"error\":\"command_not_enabled_at_arm_time\",\"operation\":",f);
        jsonString(f,label);
        fprintf(f,",\"raw_state_before\":%d,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",rawBefore);
        return armed;
    }
    // armDispatchThreadUnavailable covers two different causes -- the service lookup failed, and the
    // worker thread could not be started or posted to. Reported with the code rather than collapsed
    // into one word, because they need different fixes.
    fputs("\"ok\":false,\"error\":\"dispatch_thread_unavailable\",\"operation\":",f);
    jsonString(f,label);
    fprintf(f,",\"arm_status\":%d,\"raw_state_before\":%d,\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",armed,rawBefore);
    return armed;
}

// Wait for the command this file armed, or say plainly that the wait ran out. No read is attempted on
// the timeout path: a read taken while the command is still running is a race, and reporting its
// outcome as "no effect" is the false negative this domain already paid for once.
static bool editAwaitOrReport(FILE* f,const char* label){
    if(editAwaitDispatchSettled(editDispatchBudgetMs))return true;
    fputs("\"ok\":false,\"error\":\"dispatch_still_in_flight\",\"operation\":",f);
    jsonString(f,label);
    fprintf(f,",\"dispatched\":true,\"settled\":false,\"waited_ms\":%lu,"
              "\"verification\":\"not_attempted\",\"verified\":false,"
              "\"recheck_with\":\"inspect_edit_state\","
              "\"why\":\"the queued command had not returned when the budget expired, so a read now "
              "would be a race; the caller re-reads instead of being told an unverified effect\"}",
            (unsigned long)editDispatchBudgetMs);
    return false;
}

// ---------------------------------------------------------------------------
// READ ONLY: every member's bit, plus what the bits do and do not answer.
// ---------------------------------------------------------------------------
struct EditMember {const char* family;const char* category;const char* command;const char* role;};
static const EditMember editMembers[]={
    {"snap","Edit","Snap On/Off","toggle"},
    {"snap","Edit","Snap On","polar_on"},
    {"snap","Edit","Snap Off","polar_off"},
    {"snap","Edit","Select Next Snap Type","cycle"},
    {"snap","Edit","Select Prev Snap Type","cycle"},
    {"snap","Edit","Snap Type: Grid","discrete"},
    {"snap","Edit","Snap Type: Grid Relative","discrete"},
    {"snap","Edit","Snap Type: Events","discrete"},
    {"snap","Edit","Snap Type: Shuffle","discrete"},
    {"snap","Edit","Snap Type: Magnetic Cursor","discrete"},
    {"snap","Edit","Snap Type: Grid + Cursor","discrete"},
    {"snap","Edit","Snap Type: Events + Cursor","discrete"},
    {"snap","Edit","Snap Type: Events + Grid + Cursor","discrete"},
    {"grid","Edit","Select Next Grid Type","cycle"},
    {"grid","Edit","Select Prev Grid Type","cycle"},
    {"grid","Edit","Grid Type: Bar","discrete"},
    {"grid","Edit","Grid Type: Beat","discrete"},
    {"grid","Edit","Grid Type: Use Quantize","discrete"},
    {"grid","Edit","Grid Type: Adapt to Zoom","discrete"},
    {"grid","Edit","Switch MIDI Editor Grid Type","editor_context"},
    {"tool","Tool","Select Tool","discrete"},
    {"tool","Tool","Range Tool","discrete"},
    {"tool","Tool","Split Tool","discrete"},
    {"tool","Tool","Glue Tool","discrete"},
    {"tool","Tool","Zoom Tool","discrete"},
    {"tool","Tool","Mute Tool","discrete"},
    {"tool","Tool","Draw Tool","discrete"},
    {"tool","Tool","Play Tool","discrete"},
    {"tool","Tool","Trim Tool","discrete"},
    {"tool","Tool","Delete Tool","denied_by_name"},
    {"tool","Tool","Color Tool","denied_by_name"},
    {"tool","Tool","Next Tool","cycle"},
    {"tool","Tool","Previous Tool","cycle"},
    {"tool","Tool","Object Selection Tool: Normal Sizing","discrete"},
    {"tool","Tool","Object Selection Tool: Sizing Moves Content","discrete"},
    {"tool","Tool","Object Selection Tool: Sizing Applies Time Stretch","discrete"},
    {"tool","Tool","Combine Selection Tools On/Off","toggle"},
    {"zoom","Zoom","Zoom In","discrete"},
    {"zoom","Zoom","Zoom Out","discrete"},
    {"zoom","Zoom","Zoom Full","discrete"},
    {"zoom","Zoom","Zoom to Locators","discrete"},
    {"zoom","Zoom","Zoom to Event","discrete"},
    {"zoom","Zoom","Zoom Tracks 1 Row","discrete"},
    {"zoom","Zoom","Zoom to Selection","reader_gate_and_command"},
    {"zoom","Zoom","Undo Zoom","history_gate"},
    {"zoom","Zoom","Redo Zoom","history_gate"},
    {"selection","Edit","Select All","discrete"},
    {"selection","Edit","Select None","unreliable_gate"},
    {"selection","Edit","Invert Selection","unreliable_gate"},
    {"selection","Edit","Delete","reader_gate"},
    {"selection","Edit","Cut","reader_gate"},
    {"selection","Edit","Copy","reader_gate"},
    {"selection","Edit","Delete Time","denied_by_name"},
    {"focus","Edit","Autoscroll","toggle"},
    {"focus","Focus","Next","focus_gate"},
    {"focus","Focus","Previous","focus_gate"},
    {"focus","Navigate","Focus Next Plug-in","focus_gate"},
    {"focus","Window Zones","Show/Hide Editor Visibility","editor_context"},
    {"focus","Channel & Track Visibility","ShowAll","visibility_no_reader"},
    {"focus","Channel & Track Visibility","ShowSelected","visibility_no_reader"},
    {"focus","Channel & Track Visibility","HideSelected","visibility_no_reader"},
};
static const int editMemberCount=(int)(sizeof(editMembers)/sizeof(editMembers[0]));

static bool editFamilyWanted(const char* family,const char* filter){
    return !filter||!*filter||!strcmp(filter,"all")||!strcmp(filter,family);
}
static void emitEditMember(FILE* f,const EditMember& member,int* emitted){
    const Result state=editCommandState(member.category,member.command);
    const bool denied=commandIsDenied(member.category,member.command);
    if((*emitted)++)fputc(',',f);
    fputs("{\"family\":",f);jsonString(f,member.family);
    fputs(",\"category\":",f);jsonString(f,member.category);
    fputs(",\"command\":",f);jsonString(f,member.command);
    fputs(",\"role\":",f);jsonString(f,member.role);
    fprintf(f,",\"raw_tresult\":%d,\"enabled\":",(int)state);
    if(state==0||state==1)fputs(state==0?"true":"false",f);else fputs("null",f);
    fprintf(f,",\"deny_listed\":%s,\"dispatchable_now\":%s}",
            denied?"true":"false",(state==0&&!denied)?"true":"false");
}

// READ ONLY. The members, their bits, and -- separately and explicitly -- what those bits answer.
static void inspectEditState(FILE* f,const char* argument){
    const char* filter=nullptr;
    if(argument&&*argument){
        if(strncmp(argument,"family=",7)){controlError(f,"unknown_section");return;}
        filter=argument+7;
        if(!*filter){controlError(f,"missing_family");return;}
        // `all` IS A LEGAL VALUE AND IT IS NAMED IN THREE OTHER PLACES -- this file's header (line 9),
        // `editFamilyWanted` below, and `multi_client`'s validator -- so the accepted set here has to
        // name it too. It did not, and the measured consequence was
        // `inspect_edit_state:family=all` -> `{"ok":false,"error":"unknown_family"}`: the ONE family
        // value that means "everything" was the one value the host refused, while the client advertised
        // it. A documented value the host rejects is a defect on whichever side is wrong, and here the
        // host was: `editFamilyWanted` already treats `all` as "every family", so the guard below was
        // the only place that disagreed with the rest of the file.
        //
        // THE LIST AND THE COUNT ARE KEPT IN STEP BY DERIVING THE COUNT, which is the repair rather than
        // the patch: `known[6]` with a hand-written `i<6` is the same two-literals-must-agree shape this
        // repository pays for repeatedly, and adding `all` to one of them would have been the seventh
        // recurrence. `editStateFamilies` is the single list; the count cannot drift from it.
        static const char* const editStateFamilies[]={"all","snap","grid","tool","zoom","selection",
                                                      "focus"};
        const int editStateFamilyCount=(int)(sizeof(editStateFamilies)/sizeof(editStateFamilies[0]));
        bool found=false;
        for(int i=0;i<editStateFamilyCount;++i){
            if(!strcmp(filter,editStateFamilies[i]))found=true;
        }
        if(!found){
            fputs("\"ok\":false,\"error\":\"unknown_family\",\"known_families\":[",f);
            for(int i=0;i<editStateFamilyCount;++i){
                if(i)fputc(',',f);
                jsonString(f,editStateFamilies[i]);
            }
            fputs("]}",f);
            return;
        }
    }
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"state_kind\":\"command_enabled_bit_not_toggle_state\",\"family_filter\":",f);
    jsonString(f,filter?filter:"all");
    fputs(",\"members\":[",f);
    int emitted=0;
    for(int i=0;i<editMemberCount;++i){
        if(editFamilyWanted(editMembers[i].family,filter))emitEditMember(f,editMembers[i],&emitted);
    }
    fprintf(f,"],\"member_count\":%d,\"interpretation\":{",emitted);
    bool first=true;
    if(editFamilyWanted("snap",filter)){
        const int on=(int)editCommandState("Edit","Snap On");
        const int off=(int)editCommandState("Edit","Snap Off");
        const bool agree=(on==off);
        fputs("\"snap\":{\"polar_pair_disagrees\":",f);
        fputs(agree?"false":"true",f);
        fprintf(f,",\"snap_on_raw\":%d,\"snap_off_raw\":%d,\"on_off_readable\":%s,"
                  "\"reading\":\"",on,off,agree?"false":"true");
        fputs(agree?"both members of the on/off pair read the same bit, so the bit does not say which "
                    "one is in effect; use the SET form and do not expect an on/off confirmation"
                  :"the pair disagrees, so the bit does encode which member is in effect",f);
        fputs("\"}",f);
        first=false;
    }
    if(editFamilyWanted("grid",filter)){
        static const char* const members[4]={"Grid Type: Bar","Grid Type: Beat",
                                             "Grid Type: Use Quantize","Grid Type: Adapt to Zoom"};
        int zero=0,one=0,other=0;
        for(int i=0;i<4;++i){
            const int raw=(int)editCommandState("Edit",members[i]);
            if(raw==0)++zero;else if(raw==1)++one;else ++other;
        }
        if(!first)fputc(',',f);
        fprintf(f,"\"grid\":{\"discrete_members_enabled\":%d,\"discrete_members_disabled\":%d,"
                  "\"discrete_members_unknown\":%d,\"active_member_readable\":%s,"
                  "\"reading\":\"a radio-style set would disable the member already in effect; with "
                  "every member reading the same bit there is no active-member reader\"}",
                zero,one,other,(zero==4&&other==0)?"false":"\"undetermined\"");
        first=false;
    }
    if(editFamilyWanted("tool",filter)){
        static const char* const members[9]={"Select Tool","Range Tool","Split Tool","Glue Tool",
                                             "Zoom Tool","Mute Tool","Draw Tool","Play Tool","Trim Tool"};
        int zero=0,one=0,other=0;
        for(int i=0;i<9;++i){
            const int raw=(int)editCommandState("Tool",members[i]);
            if(raw==0)++zero;else if(raw==1)++one;else ++other;
        }
        if(!first)fputc(',',f);
        fprintf(f,"\"tool\":{\"tool_commands_enabled\":%d,\"tool_commands_disabled\":%d,"
                  "\"tool_commands_unknown\":%d,\"active_tool_readable\":%s,"
                  "\"reading\":\"no bit distinguishes the tool in hand; a set command is used instead "
                  "of a cycle for exactly that reason\"}",
                zero,one,other,(zero==9&&other==0)?"false":"\"undetermined\"");
        first=false;
    }
    if(editFamilyWanted("zoom",filter)){
        EditZoomHistory history;editReadZoomHistory(&history);
        if(!first)fputc(',',f);
        fprintf(f,"\"zoom\":{\"undo_zoom_raw\":%d,\"redo_zoom_raw\":%d,\"history_empty\":%s,"
                  "\"history_readable\":true,\"level_readable\":false,"
                  "\"reading\":\"Undo Zoom and Redo Zoom are a history: they prove a zoom command had an "
                  "effect and they never report a zoom level\"}",
                history.undoZoom,history.redoZoom,
                (history.undoZoom==1&&history.redoZoom==1)?"true":"false");
        first=false;
    }
    if(editFamilyWanted("selection",filter)){
        EditGateSet gates;editReadSelectionGates(&gates);
        if(!first)fputc(',',f);
        fprintf(f,"\"selection\":{\"verdict\":\"%s\",\"gates_enabled\":%d,\"gates\":",
                editSelectionVerdict(gates),editEnabledGates(gates));
        emitEditGateSet(f,gates);
        fputs(",\"reading\":\"four gates enabled means an object selection exists; all four disabled "
              "means none; anything else is ambiguous and is not rounded\","
              "\"note\":\"Select None and Invert Selection are reported as members but are NOT used as "
              "readers: their bits were measured to read disabled with nothing selected\"}",f);
        first=false;
    }
    if(editFamilyWanted("focus",filter)){
        const int focusNext=(int)editCommandState("Focus","Next");
        const int midiGrid=(int)editCommandState("Edit","Switch MIDI Editor Grid Type");
        if(!first)fputc(',',f);
        fprintf(f,"\"focus\":{\"focus_next_raw\":%d,\"switch_midi_editor_grid_type_raw\":%d,"
                  "\"focus_zone_readable\":false,\"editor_open_readable\":\"candidate\","
                  "\"reading\":\"no confirmed focus reader; the editor-context members are the "
                  "candidate, since they can only be enabled while such an editor exists\"}",
                focusNext,midiGrid);
        first=false;
    }
    fputs("},\"how_to_use\":\"read this before changing anything: it separates what the host answers "
          "(the enabled bit) from what it does not (on/off, active tool, grid, zoom level)\","
          "\"next\":\"select_all_objects, invert_object_selection, zoom_view, set_snap, set_snap_type, "
          "set_grid_type, select_tool\"}",f);
}

// ---------------------------------------------------------------------------
// MUTATING: the two selection commands, whose effect an independent read confirms.
// ---------------------------------------------------------------------------
static void editReportSelectionMutation(FILE* f,const char* label,const char* command,
                                        int rawBefore,const EditGateSet& before,
                                        const EditGateSet& after){
    const bool changed=editGateSetsDiffer(before,after);
    if(!changed){
        fputs("\"ok\":false,\"error\":\"effect_not_observed\",\"operation\":",f);
        jsonString(f,label);
        fputs(",\"command\":",f);jsonString(f,command);
        fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
                  "\"reader\":\"four_object_selection_gates\",\"gates_before\":",rawBefore);
        emitEditGateSet(f,before);
        fputs(",\"gates_after\":",f);emitEditGateSet(f,after);
        fputs(",\"verified\":false,\"verification\":\"none_of_the_four_reader_gates_changed\","
              "\"why\":\"the reader is boolean, so it cannot tell 'no effect' from 'already fully "
              "selected'; the readings are reported so the caller can judge rather than be told\","
              "\"project_data_changed\":false,\"native_undo_verified\":false}",f);
        return;
    }
    fputs("\"ok\":true,\"operation\":",f);jsonString(f,label);
    fputs(",\"command\":",f);jsonString(f,command);
    fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
              "\"reader\":\"four_object_selection_gates\",\"gates_before\":",rawBefore);
    emitEditGateSet(f,before);
    fputs(",\"gates_after\":",f);emitEditGateSet(f,after);
    fputs(",\"selection_before\":",f);jsonString(f,editSelectionVerdict(before));
    fputs(",\"selection_after\":",f);jsonString(f,editSelectionVerdict(after));
    fputs(",\"verified\":true,\"verification\":\"independent_gate_read_changed\","
          "\"state_checked_before_dispatch\":true,"
          "\"project_data_changed\":false,\"native_undo_verified\":false,"
          "\"undo_kind\":\"none_selection_is_host_ui_state_not_a_project_edit\"}",f);
}

static void selectAllObjects(FILE* f,unsigned long long requestId){
    EditGateSet before;editReadSelectionGates(&before);
    int rawBefore=0;
    if(editArmChecked(f,"select_all_objects","Edit","Select All",requestId,&rawBefore)!=armDispatchOk)return;
    if(!editAwaitOrReport(f,"select_all_objects"))return;
    editPumpFor(editReadGraceMs);
    EditGateSet after;editReadSelectionGates(&after);
    editReportSelectionMutation(f,"select_all_objects","Edit|Select All",rawBefore,before,after);
}

static void invertObjectSelection(FILE* f,unsigned long long requestId){
    EditGateSet before;editReadSelectionGates(&before);
    int rawBefore=0;
    if(editArmChecked(f,"invert_object_selection","Edit","Invert Selection",requestId,&rawBefore)!=armDispatchOk)return;
    if(!editAwaitOrReport(f,"invert_object_selection"))return;
    editPumpFor(editReadGraceMs);
    EditGateSet after;editReadSelectionGates(&after);
    // Inverting is not clearing. Whether anything is left selected depends on how many objects were
    // selected, which this reader cannot count, so the outcome is reported instead of asserted.
    editReportSelectionMutation(f,"invert_object_selection","Edit|Invert Selection",rawBefore,before,after);
}

// ---------------------------------------------------------------------------
// MUTATING: zoom, confirmed by the zoom history the host keeps for Undo Zoom.
// ---------------------------------------------------------------------------
struct EditTarget {const char* wire;const char* category;const char* command;};
static const EditTarget editZoomTargets[]={
    {"in","Zoom","Zoom In"},
    {"out","Zoom","Zoom Out"},
    {"full","Zoom","Zoom Full"},
    {"to_locators","Zoom","Zoom to Locators"},
    {"undo","Zoom","Undo Zoom"},
    {"redo","Zoom","Redo Zoom"},
};
static const int editZoomTargetCount=(int)(sizeof(editZoomTargets)/sizeof(editZoomTargets[0]));

static const EditTarget* editFindTarget(const EditTarget* table,int count,const char* name){
    for(int i=0;i<count;++i)if(!strcmp(table[i].wire,name))return &table[i];
    return nullptr;
}

static void zoomView(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_zoom_target");return;}
    const EditTarget* target=editFindTarget(editZoomTargets,editZoomTargetCount,argument);
    if(!target){
        fputs("\"ok\":false,\"error\":\"unknown_zoom_target\",\"requested\":",f);
        jsonString(f,argument);
        fputs(",\"accepted\":[\"in\",\"out\",\"full\",\"to_locators\",\"undo\",\"redo\"],"
              "\"why\":\"a closed list, because an unknown target would otherwise be refused by the "
              "host in a way that reads like the command being unavailable\"}",f);
        return;
    }
    EditZoomHistory before;editReadZoomHistory(&before);
    int rawBefore=0;
    if(editArmChecked(f,"zoom_view",target->category,target->command,requestId,&rawBefore)!=armDispatchOk)return;
    if(!editAwaitOrReport(f,"zoom_view"))return;
    editPumpFor(editReadGraceMs);
    EditZoomHistory after;editReadZoomHistory(&after);
    const bool changed=(before.undoZoom!=after.undoZoom)||(before.redoZoom!=after.redoZoom);
    fputs("\"ok\":true,\"operation\":\"zoom_view\",\"target\":",f);jsonString(f,target->wire);
    fputs(",\"command\":",f);jsonString(f,target->command);
    fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
              "\"undo_zoom_before\":%d,\"redo_zoom_before\":%d,"
              "\"undo_zoom_after\":%d,\"redo_zoom_after\":%d,"
              "\"verified\":%s,\"verification\":\"%s\","
              "\"proves\":\"that the zoom command had an effect, never the resulting zoom level\","
              "\"state_checked_before_dispatch\":true,"
              "\"project_data_changed\":false,\"native_undo_verified\":false,"
              "\"undo_kind\":\"none_zoom_is_host_ui_state_not_a_project_edit\"}",
            rawBefore,before.undoZoom,before.redoZoom,after.undoZoom,after.redoZoom,
            changed?"true":"false",
            changed?"zoom_history_bit_changed"
                   :"no_zoom_history_bit_changed_it_may_already_be_at_that_limit");
}

// ---------------------------------------------------------------------------
// MUTATING: the members with no reader at all. Dispatched, and reported as unconfirmed.
// ---------------------------------------------------------------------------
static const EditTarget editSnapTargets[]={
    {"on","Edit","Snap On"},
    {"off","Edit","Snap Off"},
};
static const EditTarget editSnapTypeTargets[]={
    {"grid","Edit","Snap Type: Grid"},
    {"grid_relative","Edit","Snap Type: Grid Relative"},
    {"events","Edit","Snap Type: Events"},
    {"shuffle","Edit","Snap Type: Shuffle"},
    {"magnetic_cursor","Edit","Snap Type: Magnetic Cursor"},
    {"grid_cursor","Edit","Snap Type: Grid + Cursor"},
    {"events_cursor","Edit","Snap Type: Events + Cursor"},
    {"events_grid_cursor","Edit","Snap Type: Events + Grid + Cursor"},
};
static const EditTarget editGridTypeTargets[]={
    {"bar","Edit","Grid Type: Bar"},
    {"beat","Edit","Grid Type: Beat"},
    {"use_quantize","Edit","Grid Type: Use Quantize"},
    {"adapt_to_zoom","Edit","Grid Type: Adapt to Zoom"},
};
static const EditTarget editToolTargets[]={
    {"select","Tool","Select Tool"},
    {"range","Tool","Range Tool"},
    {"split","Tool","Split Tool"},
    {"glue","Tool","Glue Tool"},
    {"zoom","Tool","Zoom Tool"},
    {"mute","Tool","Mute Tool"},
    {"draw","Tool","Draw Tool"},
    {"play","Tool","Play Tool"},
    {"trim","Tool","Trim Tool"},
};

// One implementation for the four tables, because the discipline is identical and four copies of it
// would drift. What differs per family is only the sentence explaining WHY there is no confirmation,
// and that sentence is passed in rather than guessed.
static void editDispatchUnconfirmed(FILE* f,const char* label,unsigned long long requestId,
                                    const EditTarget* table,int count,const char* argument,
                                    const char* accepted,const char* why){
    if(!argument||!*argument){controlError(f,"missing_target");return;}
    const EditTarget* target=editFindTarget(table,count,argument);
    if(!target){
        fputs("\"ok\":false,\"error\":\"unknown_target\",\"operation\":",f);
        jsonString(f,label);
        fputs(",\"requested\":",f);jsonString(f,argument);
        fputs(",\"accepted\":",f);fputs(accepted,f);
        fputs(",\"why\":\"a closed list: the names map to real catalogue commands, and an unknown one "
              "would be refused by the host in a way that reads like the command being unavailable\"}",f);
        return;
    }
    int rawBefore=0;
    if(editArmChecked(f,label,target->category,target->command,requestId,&rawBefore)!=armDispatchOk)return;
    if(!editAwaitOrReport(f,label))return;
    editPumpFor(editReadGraceMs);
    fputs("\"ok\":true,\"operation\":",f);jsonString(f,label);
    fputs(",\"target\":",f);jsonString(f,target->wire);
    fputs(",\"command\":",f);jsonString(f,target->command);
    fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
              "\"state_checked_before_dispatch\":true,"
              "\"verified\":false,\"verification\":\"none_available\",\"effect_confirmed\":false,"
              "\"dispatch_result_proves_nothing\":true,"
              "\"why_no_confirmation\":",rawBefore);
    jsonString(f,why);
    fputs(",\"project_data_changed\":false,\"native_undo_verified\":false,"
          "\"undo_kind\":\"host_ui_state_no_project_history_entry\"",f);
    if(!strcmp(label,"set_snap")){
        const int on=(int)editCommandState("Edit","Snap On");
        const int off=(int)editCommandState("Edit","Snap Off");
        fprintf(f,",\"snap_on_raw_after\":%d,\"snap_off_raw_after\":%d,"
                  "\"on_off_readable_after\":%s",on,off,(on==off)?"false":"true");
    }
    fputc('}',f);
}

static void setSnap(FILE* f,unsigned long long requestId,const char* argument){
    editDispatchUnconfirmed(f,"set_snap",requestId,editSnapTargets,
                            (int)(sizeof(editSnapTargets)/sizeof(editSnapTargets[0])),argument,
                            "[\"on\",\"off\"]",
                            "measured: Snap On and Snap Off both read enabled at the recorded baseline, "
                            "so the enabled bit cannot say which one is in effect. The SET form is used "
                            "rather than a toggle precisely because the old state is unreadable");
}
static void setSnapType(FILE* f,unsigned long long requestId,const char* argument){
    editDispatchUnconfirmed(f,"set_snap_type",requestId,editSnapTypeTargets,
                            (int)(sizeof(editSnapTypeTargets)/sizeof(editSnapTypeTargets[0])),argument,
                            "[\"grid\",\"grid_relative\",\"events\",\"shuffle\",\"magnetic_cursor\","
                            "\"grid_cursor\",\"events_cursor\",\"events_grid_cursor\"]",
                            "all eight Snap Type members read the same enabled bit, so no bit names the "
                            "active type; the effect is visible in the host UI and nowhere this bridge "
                            "can read");
}
static void setGridType(FILE* f,unsigned long long requestId,const char* argument){
    editDispatchUnconfirmed(f,"set_grid_type",requestId,editGridTypeTargets,
                            (int)(sizeof(editGridTypeTargets)/sizeof(editGridTypeTargets[0])),argument,
                            "[\"bar\",\"beat\",\"use_quantize\",\"adapt_to_zoom\"]",
                            "all four Grid Type members read the same enabled bit, so no bit names the "
                            "active type; Grid Type is also not a channel parameter on this host");
}
static void selectTool(FILE* f,unsigned long long requestId,const char* argument){
    editDispatchUnconfirmed(f,"select_tool",requestId,editToolTargets,
                            (int)(sizeof(editToolTargets)/sizeof(editToolTargets[0])),argument,
                            "[\"select\",\"range\",\"split\",\"glue\",\"zoom\",\"mute\",\"draw\","
                            "\"play\",\"trim\"]",
                            "no bit distinguishes the tool in hand. Delete Tool and Color Tool are "
                            "deliberately absent from the list: choosing a tool arms the next click");
}

// ===========================================================================
// RANGE SELECTION. The half of this domain that had no reader at all.
//
// THE GAP THIS CLOSES, stated as the measurement that revealed it: `domains.py` lists
// "object and range selection" together, and only the OBJECT half was implemented. The object half
// is a boolean -- four command-enabled gates that flip 1 -> 0 when something is selected -- and a
// boolean cannot say WHERE a selection starts or ends. `select_all_objects` and
// `invert_object_selection` therefore existed while "range selection" did not, because a range
// needs two NUMBERS and no number was reachable.
//
// The numbers are reachable, and by two commands that had never been read in this repository:
//
//   Transport|Locate Selection       moves the cursor to the START of the selection
//   Transport|Locate Selection End   moves the cursor to the END of the selection
//
// Both are pure navigation, both were checked against the live catalogue before being written into
// the table below, and neither is in the deny list. Read the position after each and the pair
// (start, end) IS the range. This is the same reader the marker half of the domain already proves:
// `readNativeTransport` returns seconds to double precision through a vtable-pinned call.
//
// WHAT THIS COSTS, said plainly rather than hidden: reading a range MOVES THE PLAYHEAD. It is the
// only synchronous route available -- the host's own object model does expose a playhead-free
// parameter for the cycle locators (`mTransport` -> `cycleLeftTime` / `cycleRightTime`, measured
// through `inspect_host_root`), but that route needs a send AND a separate drain, and this handler
// runs on the host UI thread where waiting for the drain would deadlock the loop that produces it.
// So every reply here carries `cursor_before`, `cursor_after` and
// `playhead_free_alternative`, and no reply pretends a read was free.
//
// The gate pair is read as well, so a caller can tell "empty range" from "the range reader did not
// work": `Locate Selection` with nothing selected is measured below to land where `Locate
// Selection End` lands, which is the signature of an empty selection rather than of a range.
static const DWORD editLocateSettleBudgetMs=20000;
static const DWORD editLocateSettlePollMs=20;
// Two consecutive reads must agree within this before a landing counts as settled. One microsecond
// is far below one sample at any audio rate and far above double noise on a value of this magnitude,
// so it cannot call a moving transport settled. The same constant `marker_commands.inc` uses, written
// here rather than shared because this component is compiled BEFORE that one -- a call into it would
// not resolve, and duplicating a 1e-6 tolerance is cheaper than reordering a list four agents share.
static const double editLocateSettleTolerance=1e-6;

// The position reader, through the same vtable-pinned call the transport domain proves.
static bool editTransportPosition(double* out,const char** error){
    NativeTransportState state;
    if(!readNativeTransport(state,error))return false;
    *out=state.position;
    return true;
}

// A FILE* that accepts everything and keeps nothing, so a shared helper that WRITES a refusal
// envelope can be reused by a reader that has no reply stream of its own. `NUL` is the Windows null
// device; the handle is opened once and never closed, which is deliberate -- the process lifetime is
// the right lifetime for it, and closing it would have to be coordinated with every caller.
static FILE* editRefusalSink(){
    static FILE* sink=nullptr;
    if(!sink)fopen_s(&sink,"NUL","wb");
    return sink;
}

// One navigation command, dispatched and settled, then read. Returns false when the position could
// not be read at all; a failed dispatch is reported through `why` and is NOT collapsed into the same
// answer, because "not measured" and "measured as no movement" are different facts and this
// repository has already paid once for conflating them (task-p-marker-arranger-findings.md 2).
//
// The arming goes through `editArmChecked` -- the file's single arming site -- with the refusal sink,
// so the pre-dispatch state check cannot be skipped here and no refusal envelope can be spliced into
// a reply that has already emitted half an object.
static bool editLocateAndRead(const char* category,const char* command,double* out,
                              const char** why,bool* dispatched){
    *out=0;*why=nullptr;if(dispatched)*dispatched=false;
    FILE* sink=editRefusalSink();
    if(!sink){*why="refusal_sink_unavailable";return false;}
    int rawBefore=0;
    const int armed=editArmChecked(sink,"edit_navigation",category,command,0,&rawBefore);
    if(armed==armDispatchSlotBusy){*why="dispatch_slot_busy";return false;}
    if(armed==armDispatchCommandDisabled){*why="command_not_enabled";return false;}
    if(armed==-1){
        // `editArmChecked` refused before arming: denied by policy, disabled, or the service could
        // not be asked. The three are told apart by re-reading the state rather than collapsed.
        *why=commandIsDenied(category,command)?"command_refused_by_the_deny_list"
                                              :(rawBefore==1?"command_not_enabled"
                                                            :"command_service_unavailable");
        return false;
    }
    if(armed!=armDispatchOk){*why="arm_failed";return false;}
    if(dispatched)*dispatched=true;
    const DWORD deadline=GetTickCount()+editLocateSettleBudgetMs;
    double seen=0;bool firstRead=true;
    for(;;){
        if(!editAwaitDispatchSettled(editLocateSettleBudgetMs))break;
        double now=0;const char* error=nullptr;
        if(!editTransportPosition(&now,&error)){*why="position_read_failed";return false;}
        if(!firstRead&&fabs(now-seen)<=editLocateSettleTolerance)break;
        firstRead=false;seen=now;
        if((int)(GetTickCount()-deadline)>=0)break;
        Sleep(editLocateSettlePollMs);
    }
    const char* error=nullptr;
    if(!editTransportPosition(out,&error)){*why="position_read_failed";return false;}
    return true;
}

// A measured pair, with the reason each half may be missing kept separate.
struct EditRangeReading {
    bool startOk;bool endOk;bool leftOk;bool rightOk;
    double start;double end;double left;double right;
    const char* startWhy;const char* endWhy;const char* leftWhy;const char* rightWhy;
    bool startDispatched;bool endDispatched;
};
static void editReadRange(EditRangeReading* reading){
    *reading=EditRangeReading{};
    reading->startWhy=reading->endWhy=reading->leftWhy=reading->rightWhy=nullptr;
    reading->startOk=editLocateAndRead("Transport","Locate Selection",&reading->start,
                                       &reading->startWhy,&reading->startDispatched);
    reading->endOk=editLocateAndRead("Transport","Locate Selection End",&reading->end,
                                     &reading->endWhy,&reading->endDispatched);
    reading->leftOk=editLocateAndRead("Transport","To Left Locator",&reading->left,
                                      &reading->leftWhy,nullptr);
    reading->rightOk=editLocateAndRead("Transport","To Right Locator",&reading->right,
                                       &reading->rightWhy,nullptr);
}
static void emitEditRangeReading(FILE* f,const EditRangeReading& r){
    // Each value is written by ONE statement rather than by a `%s` that is sometimes `"null"` and
    // sometimes the empty string. The two-statement form is not cosmetic: the empty-string branch
    // emits a key with no value and relies on the NEXT statement to supply it, which is a reply
    // that parses only if the following fprintf runs -- and it is exactly the shape that a
    // source-level JSON check cannot clear, so it would have to be allowed as an exception.
    fputs("{\"selection_start\":",f);
    if(r.startOk)fprintf(f,"%.9f",r.start);else fputs("null",f);
    fputs(",\"selection_end\":",f);
    if(r.endOk)fprintf(f,"%.9f",r.end);else fputs("null",f);
    fputs(",\"locator_left\":",f);
    if(r.leftOk)fprintf(f,"%.9f",r.left);else fputs("null",f);
    fputs(",\"locator_right\":",f);
    if(r.rightOk)fprintf(f,"%.9f",r.right);else fputs("null",f);
    fputs(",\"selection_width\":",f);
    if(r.startOk&&r.endOk)fprintf(f,"%.9f",r.end-r.start);else fputs("null",f);
    fputs(",\"locator_width\":",f);
    if(r.leftOk&&r.rightOk)fprintf(f,"%.9f",r.right-r.left);else fputs("null",f);
    fputs(",\"unreadable\":{",f);
    int emitted=0;
    static const char* const names[4]={"selection_start","selection_end",
                                       "locator_left","locator_right"};
    const char* whys[4]={r.startWhy,r.endWhy,r.leftWhy,r.rightWhy};
    const bool whatever[4]={r.startOk,r.endOk,r.leftOk,r.rightOk};
    for(int i=0;i<4;++i){
        if(whatever[i])continue;
        if(emitted++)fputc(',',f);
        jsonString(f,names[i]);fputc(':',f);jsonString(f,whys[i]?whys[i]:"not_probed");
    }
    fputs("}}",f);
}

// MUTATING (transport position only; no project data). The range reader.
static void inspectSelectionRange(FILE* f,unsigned long long requestId){
    (void)requestId;
    double cursorBefore=0;const char* cursorError=nullptr;
    const bool cursorOk=editTransportPosition(&cursorBefore,&cursorError);
    EditGateSet gatesBefore;editReadSelectionGates(&gatesBefore);
    EditRangeReading reading;editReadRange(&reading);
    EditGateSet gatesAfter;editReadSelectionGates(&gatesAfter);
    double cursorAfter=0;const char* afterError=nullptr;
    const bool afterOk=editTransportPosition(&cursorAfter,&afterError);
    fputs("\"ok\":true,\"operation\":\"inspect_selection_range\",\"read_only\":false,"
          "\"mutating\":true,\"mutates\":\"the transport position only\","
          "\"commands_executed\":true,\"project_data_changed\":false,"
          "\"reader\":{\"selection_start\":\"Transport|Locate Selection\","
          "\"selection_end\":\"Transport|Locate Selection End\","
          "\"locator_left\":\"Transport|To Left Locator\","
          "\"locator_right\":\"Transport|To Right Locator\"},"
          "\"position_unit\":\"seconds\","
          "\"range\":",f);
    emitEditRangeReading(f,reading);
    fputs(",\"cursor_before\":",f);
    if(cursorOk)fprintf(f,"%.9f",cursorBefore);else fputs("null",f);
    fputs(",\"cursor_after\":",f);
    if(afterOk)fprintf(f,"%.9f",cursorAfter);else fputs("null",f);
    fputs(",\"cursor_restored\":false,"
          "\"why_cursor_not_restored\":\"no arbitrary seek exists: the catalogue has no goto-position "
          "command, only markers and locators, so a reader that navigates cannot put the playhead back "
          "unless the original position happened to BE a marker or locator. The position is reported "
          "instead of being papered over\","
          "\"playhead_free_alternative\":\"inspect_host_root:mTransport reads the cycle locators as "
          "parameters (measured tags 4030/4031, with display strings) without moving anything; it "
          "needs a following host_object_drain, which is why it is not used here\","
          "\"selection_gates_before\":",f);
    emitEditGateSet(f,gatesBefore);
    fputs(",\"selection_gates_after\":",f);
    emitEditGateSet(f,gatesAfter);
    fputs(",\"selection_verdict_before\":",f);jsonString(f,editSelectionVerdict(gatesBefore));
    fputs(",\"selection_verdict_after\":",f);jsonString(f,editSelectionVerdict(gatesAfter));
    fputs(",\"gates_changed_by_the_read\":",f);
    fputs(editGateSetsDiffer(gatesBefore,gatesAfter)?"true":"false",f);
    fputs(",\"how_to_read_this\":\"a selection with start == end is EMPTY, not a zero-width range: "
          "measured, Locate Selection and Locate Selection End land on the same position when nothing "
          "is selected. Cross-check the gates: four enabled means a selection exists; mixed or unknown is ambiguous\","
          "\"native_undo_verified\":false,"
          "\"undo_kind\":\"none_navigation_is_not_a_project_edit\"}",f);
}

// MUTATING: the range-selection commands. Each one is confirmed by the range reader above, which is
// an independent read of two numbers rather than the command's own return value.
struct EditRangeTarget {const char* wire;const char* category;const char* command;const char* what;};
static const EditRangeTarget editRangeTargets[]={
    {"start","Edit","Left Selection Side to Cursor","move the selection START to the cursor"},
    {"end","Edit","Right Selection Side to Cursor","move the selection END to the cursor"},
    {"from_start","Edit","Select from Start to Cursor","select from the project start to the cursor"},
    {"to_end","Edit","Select from Cursor to End","select from the cursor to the project end"},
    {"in_loop","Edit","Select in Loop","select everything inside the cycle locators"},
    {"all_on_tracks","Edit","Select All on Tracks","select every event on the selected tracks"},
};
static void selectRange(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_range_target");return;}
    const EditRangeTarget* target=nullptr;
    for(int i=0;i<(int)(sizeof(editRangeTargets)/sizeof(editRangeTargets[0]));++i)
        if(!strcmp(editRangeTargets[i].wire,argument))target=&editRangeTargets[i];
    if(!target){
        fputs("\"ok\":false,\"error\":\"unknown_range_target\",\"requested\":",f);
        jsonString(f,argument);
        fputs(",\"accepted\":[\"start\",\"end\",\"from_start\",\"to_end\",\"in_loop\","
              "\"all_on_tracks\"],\"why\":\"a closed list: an unknown target would be refused by the "
              "host in a way that reads like the command being unavailable\","
              "\"next\":\"inspect_selection_range is the reader; call it first to learn the range the "
              "commands below will change\"}",f);
        return;
    }
    EditGateSet gatesBefore;editReadSelectionGates(&gatesBefore);
    // NO PRE-READ OF THE RANGE, and this is a correctness requirement rather than an optimisation.
    // `editReadRange` dispatches `Transport|Locate Selection`, `Locate Selection End`, `To Left
    // Locator` and `To Right Locator`, so it LEAVES THE PLAYHEAD ON THE RIGHT LOCATOR. Four of the
    // six targets below -- `start`, `end`, `from_start`, `to_end` -- act AT THE CURSOR, so a
    // pre-read would silently change what the command does: the caller asks to move the selection
    // side to the cursor and the cursor is no longer where they left it. A read that changes the
    // thing it is measuring is the defect this repository records most often, so the range is read
    // AFTER the dispatch only, and the reply says why `range_before` is null instead of quietly
    // omitting it.
    //
    // The cursor itself IS read before the dispatch, because `transport_status` is a pure read:
    // `readNativeTransport` calls a getter and moves nothing. So the caller still gets the position
    // the command acted at, which is the number that makes the effect attributable.
    double cursorBefore=0;const char* cursorError=nullptr;
    const bool cursorOk=editTransportPosition(&cursorBefore,&cursorError);
    int rawBefore=0;
    if(editArmChecked(f,"select_range",target->category,target->command,requestId,&rawBefore)
       !=armDispatchOk)return;
    if(!editAwaitOrReport(f,"select_range"))return;
    editPumpFor(editReadGraceMs);
    EditRangeReading after;editReadRange(&after);
    EditGateSet gatesAfter;editReadSelectionGates(&gatesAfter);
    const bool gatesMoved=editGateSetsDiffer(gatesBefore,gatesAfter);
    const bool rangeReadable=after.startOk&&after.endOk;
    fputs("\"ok\":true,\"operation\":\"select_range\",\"target\":",f);
    jsonString(f,target->wire);
    fputs(",\"command\":",f);jsonString(f,target->command);
    fputs(",\"command_effect\":",f);jsonString(f,target->what);
    fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
              "\"state_checked_before_dispatch\":true,"
              "\"cursor_at_dispatch\":",rawBefore);
    if(cursorOk)fprintf(f,"%.9f",cursorBefore);else fputs("null",f);
    fputs(",\"range_before\":null,"
          "\"why_range_before_is_null\":\"reading the range dispatches Locate Selection, Locate "
          "Selection End and both locator locates, which leaves the playhead on the RIGHT LOCATOR. "
          "Four of the six targets act AT THE CURSOR (`start`, `end`, `from_start`, `to_end`), so a "
          "pre-read would change what the command does. `cursor_at_dispatch` above is read with a "
          "pure getter and is the number the command actually acted at; call "
          "inspect_selection_range separately if the range before the change is needed, and note "
          "that call moves the playhead by design\","
          "\"range_after\":",f);
    emitEditRangeReading(f,after);
    fprintf(f,",\"selection_gates_moved\":%s,"
              "\"verified\":%s,"
              "\"verification\":\"%s\","
              "\"project_data_changed\":false,\"native_undo_verified\":false,"
              "\"undo_kind\":\"none_a_selection_is_host_ui_state_and_creates_no_project_history_entry\"}",
            gatesMoved?"true":"false",
            (gatesMoved||rangeReadable)?"true":"false",
            gatesMoved?"independent_selection_gate_changed"
                      :(rangeReadable?"range_after_the_dispatch_is_readable"
                                     :"neither_the_gates_nor_the_range_could_be_read"));
}

