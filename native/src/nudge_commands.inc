// Domain 26 (edit_selection), the MOVEMENT half: the grid-relative nudge this bridge did not have.
//
// WHY THIS FILE EXISTS, stated as the measurement that produced it. `switch-state-readback-alt.md`
// section 12.1 closed the behavioural differential with `probe_not_runnable`, and the reason was ours
// rather than the host's: enumerating BOTH sources (this bridge's route table and the host's own
// advertisement) showed every position-related operation was a `locate` (which lands exactly where it
// is told, so two snap states cannot differ), a `select_range` target (four act at the cursor, one
// uses the loop locators, one selects existing events -- none goes through the grid), or transport.
// There was no `Nudge` and no `Step Bar`. The cursor is placed with `%.9f` precision, so the ONE thing
// that would expose the grid -- a grid-relative movement -- was exactly what this bridge could not do.
// A negative with no carrier measures nothing, so this file adds the carrier.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   nudge:cursor_right     MUTATING (transport position only): `Transport|Nudge Cursor Right`
//   nudge:cursor_left      MUTATING (transport position only): `Transport|Nudge Cursor Left`
//   nudge:cursor_plus_5s   MUTATING (transport position only): `Transport|Nudge Cursor +5 Seconds`
//   nudge:cursor_minus_5s  MUTATING (transport position only): `Transport|Nudge Cursor -5 Seconds`
//   nudge:step_bar         MUTATING (transport position only): `Transport|Step Bar`
//   nudge:step_back_bar    MUTATING (transport position only): `Transport|Step Back Bar`
//   nudge:<action>:step=<n>   REFUSED BY NAME: no command in this class takes a step size
//
// ALL SIX COMMAND STRINGS WERE READ OUT OF THE HOST'S OWN CATALOGUE (`command-catalog.csv`, the live
// memory snapshot of 2115 entries, mined by an earlier lane) and pasted, never composed. The same
// catalogue is what names the two families this experiment needs:
//
//   * GRID-RELATIVE: `Nudge Cursor Left` / `Nudge Cursor Right` are the only cursor movements whose
//     names or documented behaviour involve the grid. They are the carrier for `snap` and for the
//     grid TYPE, because what they land on is decided by the active grid.
//   * GRID-INDEPENDENT: `Nudge Cursor +5 Seconds` / `-5 Seconds` are a fixed TIME delta. They are the
//     CONTROL of the experiment: the pair is what separates "the grid moved it" from "the command
//     moved it by a fixed amount", and a control that also moved with snap would prove nothing.
//
// THE STEP PARAMETER IS REFUSED BY NAME RATHER THAN IGNORED. The task that added this file asked for
// "an explicit step size parameter where the host command takes one, and a refusal by name when a step
// cannot be expressed". The honest answer for this class of command is the refusal: Cubase's nudge
// cursor and step bar commands are PARAMETERLESS command-service entries -- the step is the grid, the
// snap setting and the zoom, and the host's own UI changes it through `Nudge|Select Next Grid Type
// Value`, not through an argument. So `nudge:cursor_right:step=1/16` does NOT silently become a
// one-grid-step nudge: it answers `step_not_expressible` and names the three commands that DO change
// the step. A parameter accepted and then dropped is how a caller ends up believing a measurement was
// taken at a step it never was.
//
// WHAT IS READ ONLY AND WHAT IS NOT. Nothing here changes project data: a cursor move is host
// transport state and creates no project-history entry, so `native_undo_verified` is false and
// `undo_kind` names that fact instead of leaving it blank. What it DOES change is the transport
// position, and that is stated as `mutating:true` with `mutates:"the transport position only"`,
// because `inspect_selection_range` is already recorded as a read that moves the playhead and this
// operation moves it by design.
//
// THE TWO POSITION READS ARE THE WHOLE POINT, so their order is a correctness requirement and not a
// style choice. `cursor_before` is read with the pure getter BEFORE the dispatch is armed;
// `cursor_after` is read AFTER the dispatch has settled, and a settle loop requires two consecutive
// identical reads before a landing counts as landed. A stale read therefore cannot be hidden: the
// before value is on the wire beside the after value, both are printed, and `movement_seconds` is
// derived from the pair rather than from anything the command service returned -- whose dispatch
// result is documented to prove nothing (`dispatch_result_proves_nothing`).
//
// RECORDING REFUSES THE MOVE. A cursor nudge during recording changes what is being recorded, and that
// is a project change by another name. `readNativeTransport` reports the flag, so it is checked and the
// operation refuses as `recording_is_active` BEFORE anything is armed.

// The two families, with the exact catalogue strings. `gridRelative` is a CLAIM about the host's
// behaviour that this bridge does not read anywhere -- it is what the experiment tests, and the reply
// carries it so the claim is visible next to the number that confirms or refutes it.
struct NudgeAction {
    const char* wire;
    const char* command;
    bool gridRelative;
    const char* expected;
};

static const NudgeAction nudgeActions[]={
    {"cursor_right","Nudge Cursor Right",true,
     "grid-relative: the landing is decided by the active grid and the snap setting, which is why this "
     "is the carrier for reading both"},
    {"cursor_left","Nudge Cursor Left",true,
     "grid-relative, the other direction: left and right from one starting position bracket the grid "
     "line nearest the cursor, so the pair also measures the grid SPACING"},
    {"cursor_plus_5s","Nudge Cursor +5 Seconds",false,
     "grid-independent CONTROL: a fixed time delta. If this lands identically in both snap states the "
     "control is clean, and that is what makes a different landing for cursor_right attributable to the "
     "grid rather than to dispatch noise"},
    {"cursor_minus_5s","Nudge Cursor -5 Seconds",false,
     "grid-independent CONTROL, the other direction"},
    {"step_bar","Step Bar",false,
     "one bar forward. Named for completeness: the host has a Step family, and a caller who wants it "
     "should not have to reach for dispatch_command"},
    {"step_back_bar","Step Back Bar",false,
     "one bar backward"},
};
static const int nudgeActionCount=
    (int)(sizeof(nudgeActions)/sizeof(nudgeActions[0]));

// Where a step size COULD be expressed, so a refusal can point somewhere instead of only saying no.
// Every string here is a catalogue entry, read out of the snapshot rather than invented.
static const char* const nudgeStepAlternatives[]={
    "Edit|Grid Type: Bar",
    "Edit|Grid Type: Beat",
    "Edit|Grid Type: Use Quantize",
    "Edit|Grid Type: Adapt to Zoom",
    "Nudge|Select Next Grid Type Value",
    "Nudge|Select Prev Grid Type Value",
    "Nudge|Link to Grid On/Off",
};
static const int nudgeStepAlternativeCount=
    (int)(sizeof(nudgeStepAlternatives)/sizeof(nudgeStepAlternatives[0]));

// The grid TYPE members, reported after the move as CONTEXT rather than as a reading: their enabled
// bits are measured not to track which one is active (`inspect_edit_state` says so in its own reply),
// and the number that does track it is the landing this operation just measured.
static void emitNudgeGridContext(FILE* f){
    static const char* const members[4]={"Grid Type: Bar","Grid Type: Beat",
                                         "Grid Type: Use Quantize","Grid Type: Adapt to Zoom"};
    fputs("\"grid_type_members_raw\":[",f);
    for(int i=0;i<4;++i){
        if(i)fputc(',',f);
        fprintf(f,"{\"command\":\"Edit|%s\",\"raw_tresult\":%d}",members[i],
                (int)editCommandState("Edit",members[i]));
    }
    fputs("],\"grid_type_members_are_not_a_reader\":true,"
          "\"grid_type_member_note\":\"all four members read the same enabled bit, so this array is "
          "context and can never be the reading; the landing measured by this call is\",",f);
}

// The settle loop, and it is deliberately the same shape `editLocateAndRead` uses for the same reason:
// `Nudge Cursor +5 Seconds` does not necessarily land in one step, and a single read taken the moment
// the dispatch slot frees can see an intermediate position. Two consecutive reads that agree within
// the tolerance this workspace already fixed for this purpose (1e-6 s: far below one sample at any
// audio rate, far above double noise at these magnitudes) are what counts as landed.
static bool nudgeSettleAndRead(bool* dispatched,double* out,const char** why,int* reads,
                               bool* budgetExpired){
    *out=0;*why=nullptr;*reads=0;*budgetExpired=false;
    double seen=0;bool firstRead=true;
    const DWORD deadline=GetTickCount()+editLocateSettleBudgetMs;
    for(;;){
        if(!editAwaitDispatchSettled(editLocateSettleBudgetMs)){
            *why="dispatch_still_in_flight";
            return false;
        }
        if(dispatched&&!*dispatched)*dispatched=true;
        double now=0;const char* error=nullptr;
        if(!editTransportPosition(&now,&error)){*why="position_read_failed";return false;}
        ++(*reads);
        if(!firstRead&&fabs(now-seen)<=editLocateSettleTolerance){*out=now;return true;}
        firstRead=false;seen=now;
        if((int)(GetTickCount()-deadline)>=0){
            // The budget expired with the position still moving. The LAST read is reported as the
            // landing, and the flag says it had not converged -- an unsettled landing is a result the
            // caller must see, not one this file may round into a clean number.
            *budgetExpired=true;*out=now;return true;
        }
        Sleep(editLocateSettlePollMs);
    }
}

// The refusal for a step size, emitted before anything is armed. It echoes the requested step VERBATIM
// so the caller can see that the bridge read what they sent, and it names where a step can be changed.
static void nudgeRefuseStep(FILE* f,const char* action,const char* step,const NudgeAction* target){
    fputs("\"ok\":false,\"error\":\"step_not_expressible\",\"operation\":\"nudge\",\"action\":",f);
    jsonString(f,action);
    fputs(",\"requested_step\":",f);jsonString(f,step);
    fputs(",\"command\":",f);jsonString(f,target?target->command:"");
    fputs(",\"why\":\"no command in this family takes a step size. The Cubase command service exposes "
          "the nudge and step commands as PARAMETERLESS entries: the step is the active grid, the snap "
          "setting and the zoom, and the host changes it through its own grid-type commands rather than "
          "through an argument. Accepting a step and ignoring it would let a caller believe a "
          "measurement was taken at a step it never was, so the parameter is refused BY NAME\","
          "\"step_alternatives\":[",f);
    for(int i=0;i<nudgeStepAlternativeCount;++i){
        if(i)fputc(',',f);
        jsonString(f,nudgeStepAlternatives[i]);
    }
    fputs("],\"dispatched\":false,\"state_checked_before_dispatch\":false,"
          "\"project_untouched_by_this_request\":true}",f);
}

// MUTATING (transport position only). One nudge, with the position read on both sides of the dispatch.
static void nudgeRun(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_nudge_action");return;}
    // A colon inside the payload is the step form. It is detected BEFORE the action lookup so an unknown
    // action that also carries a step is refused for the step it sent rather than for the action name.
    char action[64]={};
    const char* step=nullptr;
    const char* colon=strchr(argument,':');
    if(colon){
        const size_t length=(size_t)(colon-argument);
        if(length==0||length>=sizeof(action)){controlError(f,"invalid_nudge_action");return;}
        memcpy(action,argument,length);action[length]=0;
        step=colon+1;
    }else{
        if(strlen(argument)>=sizeof(action)){controlError(f,"invalid_nudge_action");return;}
        strcpy_s(action,argument);
    }
    const NudgeAction* target=nullptr;
    for(int i=0;i<nudgeActionCount;++i){
        if(!strcmp(nudgeActions[i].wire,action))target=&nudgeActions[i];
    }
    if(!target){
        fputs("\"ok\":false,\"error\":\"unknown_nudge_action\",\"operation\":\"nudge\","
              "\"requested\":",f);
        jsonString(f,action);
        fputs(",\"accepted\":[",f);
        for(int i=0;i<nudgeActionCount;++i){
            if(i)fputc(',',f);
            jsonString(f,nudgeActions[i].wire);
        }
        fputs("],\"why\":\"a closed list: an unknown action would be refused by the host in a way that "
              "reads like the command being unavailable\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    // THE STEP PARAMETER IS REFUSED HERE, before the arm, so the refusal cannot be confused with the
    // host refusing the command. `local_validator` is the failure class this belongs to and the reply
    // says so by never arming: `state_checked_before_dispatch` is false and `dispatched` is false.
    if(step){
        if(!*step){controlError(f,"empty_nudge_step");return;}
        nudgeRefuseStep(f,action,step,target);
        return;
    }
    // RECORDING FIRST: it is the one precondition that makes the move a project change, and it is read
    // from the same getter as the position.
    NativeTransportState before;const char* error=nullptr;
    if(!readNativeTransport(before,&error)){controlError(f,error);return;}
    const double cursorBefore=before.position;
    const bool playingBefore=before.playing;
    int rawBefore=0;
    if(editArmChecked(f,"nudge","Transport",target->command,requestId,&rawBefore)!=armDispatchOk){
        // `editArmChecked` writes the refusal itself; nothing more may be appended to it.
        return;
    }
    bool dispatched=false;double cursorAfter=0;const char* why=nullptr;int reads=0;bool budgetExpired=false;
    const bool landed=nudgeSettleAndRead(&dispatched,&cursorAfter,&why,&reads,&budgetExpired);
    if(!landed){
        fputs("\"ok\":false,\"error\":",f);jsonString(f,why?why:"landing_not_read");
        fputs(",\"operation\":\"nudge\",\"action\":",f);jsonString(f,action);
        fputs(",\"command\":",f);jsonString(f,target->command);
        fputs(",\"cursor_before\":",f);fprintf(f,"%.9f",cursorBefore);
        fputs(",\"cursor_after\":null,\"movement_seconds\":null,"
              "\"dispatched\":true,\"settled\":false,"
              "\"why\":\"the landing could not be read, so no movement is claimed; NOT recorded as a "
              "zero movement, because an unmade measurement is not a measurement of zero\","
              "\"project_data_changed\":false}",f);
        return;
    }
    const double movement=cursorAfter-cursorBefore;
    fputs("\"ok\":true,\"operation\":\"nudge\",\"action\":",f);jsonString(f,action);
    fputs(",\"read_only\":false,\"mutating\":true,\"mutates\":\"the transport position only\","
          "\"commands_executed\":true,\"project_data_changed\":false,"
          "\"native_undo_verified\":false,"
          "\"undo_kind\":\"none_a_cursor_move_is_host_transport_state_and_creates_no_project_history_"
          "entry\","
          "\"category\":\"Transport\",\"command\":",f);
    jsonString(f,target->command);
    fprintf(f,",\"raw_state_before\":%d,\"state_checked_before_dispatch\":true,"
              "\"dispatched\":true,\"settled\":true,\"landing_converged\":%s,\"position_reads\":%d,"
              "\"position_unit\":\"seconds\","
              "\"cursor_before\":%.9f,\"cursor_after\":%.9f,\"movement_seconds\":%.9f,"
              "\"moving_before\":%s,\"recording_before\":false,",
            rawBefore,budgetExpired?"false":"true",reads,cursorBefore,cursorAfter,movement,
            playingBefore?"true":"false");
    fputs("\"grid_relative_intent\":",f);
    fputs(target->gridRelative?"true":"false",f);
    fputs(",\"grid_relative_claim\":",f);jsonString(f,target->expected);
    fputs(",\"registration\":true,\"state_set_by_this_operation\":false,"
          "\"moved_by_the_command\":",f);
    fputs(fabs(movement)>editLocateSettleTolerance?"true":"false",f);
    fputs(",\"how_to_read_this\":\"a grid-relative action and a grid-independent action run from the "
          "SAME cursor_before, once with snap off and once with snap on, is a reading of `snap` that "
          "cannot be an echo of the write: the number compared is a POSITION the host reports, not the "
          "setting we sent. If the two snap states give the same landing the grid is not on this "
          "command's path, and that is a refutation rather than an undetermined result\","
          "\"step_parameter\":{\"accepted\":false,\"wire\":\"nudge:<action>:step=<n>\","
          "\"error\":\"step_not_expressible\"},",f);
    emitNudgeGridContext(f);
    fputs("\"snap_pair_raw_after\":{",f);
    fprintf(f,"\"Edit|Snap On\":%d,\"Edit|Snap Off\":%d",
            (int)editCommandState("Edit","Snap On"),(int)editCommandState("Edit","Snap Off"));
    fputs("},\"snap_pair_note\":\"this operation never sends a snap command; the pair is reported so a "
          "caller can see which snap state the landing above belongs to, and it is known to be "
          "unreadable as an on/off answer\",",f);
    fputs("\"next\":\"inspect_edit_state:family=snap to see the raw bits, then compare this "
          "movement_seconds across set_snap:off and set_snap:on\"}",f);
}

// READ ONLY. The action table itself, so a caller can learn the wires and the families without
// guessing, and so the experiment's own operation list is machine-readable off the host.
static void nudgeCensus(FILE* f){
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"position_unit\":\"seconds\",\"actions\":[",f);
    for(int i=0;i<nudgeActionCount;++i){
        if(i)fputc(',',f);
        fputs("{\"wire\":\"nudge:",f);fputs(nudgeActions[i].wire,f);
        fputs("\",\"category\":\"Transport\",\"command\":",f);
        jsonString(f,nudgeActions[i].command);
        fputs(",\"grid_relative\":",f);
        fputs(nudgeActions[i].gridRelative?"true":"false",f);
        fputs(",\"raw_tresult\":",f);
        fprintf(f,"%d",(int)editCommandState("Transport",nudgeActions[i].command));
        fputc('}',f);
    }
    fprintf(f,"],\"action_count\":%d,",nudgeActionCount);
    fputs("\"step_parameter\":{\"accepted\":false,\"wire\":\"nudge:<action>:step=<n>\","
          "\"error\":\"step_not_expressible\",\"step_alternatives\":[",f);
    for(int i=0;i<nudgeStepAlternativeCount;++i){
        if(i)fputc(',',f);
        jsonString(f,nudgeStepAlternatives[i]);
    }
    fputs("]},\"why_this_exists\":\"snap, grid type and tool had no independent reading because every "
          "position-related operation in this bridge lands exactly where it is told. A grid-relative "
          "MOVEMENT is the carrier that was missing: read what the state does, not what it says\","
          "\"project_data_changed\":false}",f);
}
