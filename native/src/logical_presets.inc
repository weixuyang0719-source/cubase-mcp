#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "bridge-edit-ambient.hpp"
// Domain 19 (logical_editing): Logical Editor, Project Logical Editor, conditions and presets,
// quantise, groove.
//
// THE DOMAIN HAS TWO HALVES AND THEY ARE NOT EQUALLY HARD.
//
//   1. THE PRESETS NEED NO DIALOG AT ALL. The live catalogue holds 243 factory presets, each of
//      which is its own command: 113 under `Process Logical Preset` (the MIDI Logical Editor) and
//      130 under `Process Project Logical Editor`. They act on the current selection and return,
//      with no window. This half is reachable through ordinary command dispatch; what was missing
//      was a census of the NAMES and a confirmation read. The names live in the host's own command
//      catalogue and nowhere else, so this file never carries one: it resolves a caller's name
//      against the catalogue at call time and refuses anything the catalogue does not contain.
//
//   2. THE EDITORS ARE DIALOGS. `Edit|Project Logical Editor`, `MIDI|Logical Editor` and
//      `Quantize Category|Quantize Setup` are the three commands the command deny list refuses
//      specifically because they open a window, and they are openable under
//      `open_host_dialog:<command>:<lease_seconds>` (host_dialog.inc), which arms a watchdog that
//      dismisses the window if the caller does not. NOTHING IN THIS FILE DRIVES THOSE WINDOWS.
//      Writing conditions into a preset needs the editor's document model, which nothing in this
//      tree has, so authoring a preset from scratch is out of scope and is not faked here.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   logical_preset_census[:pattern=<pct>][:max=1..300][:states=0]
//                                     READ ONLY: the real preset names, their enabled state and
//                                     whether the command deny list would refuse them
//   process_logical_preset:<pct-encoded preset name>
//                                     MUTATING: state check, then dispatch, then a pre-dispatch
//                                     witness; the effect is confirmed by logical_preset_confirm
//   logical_preset_confirm            READ ONLY: the post-dispatch witness and the verdict
//
// A NAME IS NEVER INVENTED AND NEVER GUESSED. `process_logical_preset` matches the decoded name
// against the live catalogue with `strcmp` and refuses unless exactly one entry matches, so a typo
// answers `preset_name_not_in_the_live_catalogue` instead of dispatching a neighbour.
//
// THE CONFIRMATION IS A SECOND OPERATION AND THAT IS A SAFETY PROPERTY, NOT AN OMISSION. A
// dispatch runs on `pendingDispatchThread` (command_dispatch.inc) inside the command service's
// nested message loop, while this handler runs on the mailbox thread -- which is the host's UI
// thread (`SetTimer(nullptr,0,250,bridgeTick)`). Waiting here would freeze the UI thread the host
// may need in order to finish the very command being waited for, and reading the project while the
// worker is still editing it would be a data race on a live project. So `logical_preset_confirm`
// reads the witness ONLY once the dispatch slot is clear, and otherwise says so and reads nothing.
//
// UNDO IS REPORTED AS MEASURED. A preset that edits the project pushes an entry on Cubase's own
// history, and `cubase_history_undo_verified` is true only when this file observed that entry move.
// When it did not move, the reply says `no_observable_change_does_not_prove_no_effect` rather than
// claiming either success or failure: a preset that edits inside an existing history entry moves
// nothing this bridge can see.

// The two catalogue categories that hold presets. These are CATEGORY names, read back from the live
// catalogue before use (logicalPresetCatalogOpen), and they are the only catalogue-derived strings in
// this file. Every preset name comes from the catalogue at call time.
static const char* const logicalPresetCategory[2]={
    "Process Logical Preset",
    "Process Project Logical Editor"
};
static const char* const logicalPresetEditor[2]={
    "midi_logical_editor",
    "project_logical_editor"
};
static const int logicalPresetCategoryCount=2;
static const size_t logicalPresetNameCap=192;      // the command buffer parseCommandPayload uses
static const int logicalPresetCensusDefaultMax=256;
static const int logicalPresetCensusMinMax=1;
static const int logicalPresetCensusMaxMax=300;
static const int logicalPresetCensusPatternCap=255;
static const int logicalPresetObjectCountCap=512;  // the same ceiling inspect_project_objects uses

// What this tool dispatched, so a later read-only call can confirm it. One slot on purpose: two
// queued presets could not be told apart afterwards, which is the same reason armPendingDispatch
// holds one.
struct LogicalPresetWitness {
    int historyKnown;
    const char* historyError;
    int undoEntryPresent;
    unsigned long long undoEntry;
    int inhibited;
    int objectCountKnown;
    int objectCount;
};
struct LogicalPresetRun {
    bool valid;
    unsigned long long request;
    int which;
    char name[192];
    int rawStateBefore;
    LogicalPresetWitness before;
};
static LogicalPresetRun logicalPresetRunState={};

static char logicalPresetLower(char value){
    return (value>='A'&&value<='Z')?(char)(value+32):value;
}
static bool logicalPresetContains(const char* haystack,const char* needle){
    if(!needle||!*needle)return true;
    if(!haystack)return false;
    const size_t length=strlen(needle);
    for(const char* at=haystack;*at;++at){
        size_t i=0;
        while(i<length&&at[i]&&logicalPresetLower(at[i])==logicalPresetLower(needle[i]))++i;
        if(i==length)return true;
    }
    return false;
}
static bool logicalPresetService(BridgeUnknown** out){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    *out=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(out));
    if(r!=OK||!*out){if(*out){(*out)->release();*out=nullptr;}return false;}
    return true;
}
// The category INDICES, because a member is read by (categoryIndex,memberIndex) while a state is
// read by (categoryName,commandName). Both are needed, so both are resolved once, here.
struct LogicalPresetCatalog {
    int categoryCount;
    int index[2];
    int memberCount[2];
};
static bool logicalPresetCatalogOpen(void* service,LogicalPresetCatalog* catalog){
    using Count=int32_t(*)(void*);
    using Category=Result(*)(void*,int32_t,const char**);
    using MemberCount=int32_t(*)(void*,int32_t);
    catalog->categoryCount=(int)slot<Count>(service,9)(service);
    if(catalog->categoryCount<0||catalog->categoryCount>512)return false;
    for(int k=0;k<logicalPresetCategoryCount;++k){catalog->index[k]=-1;catalog->memberCount[k]=0;}
    for(int32_t i=0;i<catalog->categoryCount;++i){
        const char* name=nullptr;
        if(slot<Category>(service,10)(service,i,&name)!=OK||!name)continue;
        for(int k=0;k<logicalPresetCategoryCount;++k){
            if(catalog->index[k]>=0||strcmp(name,logicalPresetCategory[k]))continue;
            catalog->index[k]=i;
            const int32_t members=slot<MemberCount>(service,13)(service,i);
            catalog->memberCount[k]=(members>0&&members<=10000)?(int)members:0;
        }
    }
    return catalog->index[0]>=0||catalog->index[1]>=0;
}
static const char* logicalPresetMember(void* service,int categoryIndex,int memberIndex){
    using Command=Result(*)(void*,int32_t,int32_t,const char**);
    const char* name=nullptr;
    if(slot<Command>(service,14)(service,categoryIndex,memberIndex,&name)!=OK)return nullptr;
    return name;
}
// A category the host named but whose member count it would not give is a category this file cannot
// search. Without this test that case would fall through to `matches==0` and be reported as "the
// catalogue does not contain that name" -- a claim about the name when the truth is a claim about
// the reading. The two need different fixes, so they get different errors.
static bool logicalPresetCatalogueSearchable(const LogicalPresetCatalog& catalog){
    for(int k=0;k<logicalPresetCategoryCount;++k){
        if(catalog.index[k]>=0&&catalog.memberCount[k]>0)return true;
    }
    return false;
}
static int logicalPresetState(void* service,const char* category,const char* name){
    using State=Result(*)(void*,const char*,const char*);
    return (int)slot<State>(service,8)(service,category,name);
}
// Exactly one match, or a refusal. A search that returned the FIRST hit could not tell one match
// from two, and `set_tempo` in tempo_write.inc refuses on the same grounds.
struct LogicalPresetHit {int which;int categoryIndex;int memberIndex;};
static int logicalPresetResolve(void* service,const LogicalPresetCatalog& catalog,const char* name,
                                LogicalPresetHit* hit){
    int matches=0;
    for(int k=0;k<logicalPresetCategoryCount;++k){
        if(catalog.index[k]<0)continue;
        for(int j=0;j<catalog.memberCount[k];++j){
            const char* candidate=logicalPresetMember(service,catalog.index[k],j);
            if(!candidate||strcmp(candidate,name))continue;
            if(matches==0){hit->which=k;hit->categoryIndex=catalog.index[k];hit->memberIndex=j;}
            ++matches;
        }
    }
    return matches;
}
// Percent-decode into a buffer of our own. The name carries spaces and a `%` or two, both of which
// the mailbox cannot transmit literally. The three refusals are separate codes because "you sent
// nothing", "your name is longer than any catalogue name can be" and "the decode produced the empty
// string" need different fixes and would otherwise all read as a missing argument.
static const int logicalPresetNameOk=0;
static const int logicalPresetNameMissing=1;
static const int logicalPresetNameTooLong=2;
static const int logicalPresetNameEmptyAfterDecode=3;
static int logicalPresetDecodeName(const char* argument,char* out,size_t outSize){
    out[0]=0;
    if(!argument||!*argument)return logicalPresetNameMissing;
    const size_t length=strlen(argument);
    if(length>=outSize)return logicalPresetNameTooLong;
    memcpy(out,argument,length+1);
    percentDecodeInPlace(out);
    return out[0]?logicalPresetNameOk:logicalPresetNameEmptyAfterDecode;
}
// The census argument. Each section is INDEPENDENTLY optional and may appear in any order, but an
// UNKNOWN section is refused instead of ignored. That is the opposite of the `strstr` grammar
// inspect_object_parameters uses, and deliberately so: there, an unrecognised value is refused by
// name further down; here there is nothing further down, so `maxx=5` would silently take the
// default and the caller would read a full listing as a filtered one. A pattern may not contain `:`
// because `:` separates the sections.
static bool logicalPresetCensusArgument(const char* argument,char* pattern,size_t patternSize,
                                        int* maxOut,int* statesOut){
    pattern[0]=0;
    *maxOut=logicalPresetCensusDefaultMax;
    *statesOut=1;
    if(!argument||!*argument)return true;
    const char* cursor=argument;
    for(;;){
        const char* colon=strchr(cursor,':');
        const size_t length=colon?(size_t)(colon-cursor):strlen(cursor);
        if(length==0)return false;
        if(length>=8&&!strncmp(cursor,"pattern=",8)){
            if(pattern[0])return false;               // one pattern, not two
            if(length-8>=patternSize)return false;
            memcpy(pattern,cursor+8,length-8);
            pattern[length-8]=0;
            percentDecodeInPlace(pattern);
            if(!pattern[0])return false;
        }else if(length>=4&&!strncmp(cursor,"max=",4)){
            char text[16]={};
            int value=0,consumed=0;
            if(length-4==0||length-4>15)return false;
            memcpy(text,cursor+4,length-4);
            if(sscanf_s(text,"%d%n",&value,&consumed)!=1||text[consumed]!=0||
               value<logicalPresetCensusMinMax||value>logicalPresetCensusMaxMax){
                return false;
            }
            *maxOut=value;
        }else if(length==8&&!strncmp(cursor,"states=0",8)){
            *statesOut=0;
        }else{
            return false;
        }
        if(!colon)break;
        cursor=colon+1;
    }
    return true;
}

// The two independent witnesses. Both are cheap reads of state the host owns, and neither is
// derived from the dispatch that is being checked -- which is the whole point: the reply value of a
// dispatch is 0 for accepted and for failed alike (command_dispatch.inc).
//
//   * the project history's current UNDO ENTRY, resolved through checkedProjectHistory, which is
//     the same pinned layout inspect_project_history reads. A project edit pushes an entry, so the
//     entry's identity moves.
//   * the project's TOP-LEVEL OBJECT COUNT, walked with the three slots inspect_project_objects
//     uses, minus its per-child interface queries: a count needs no child identity.
//
// Each witness fails to an explicit "unknown" rather than to zero, because a witness that reports
// 0 when it could not read would make "no change" out of "no measurement".
static void logicalPresetWitnessNow(LogicalPresetWitness* out){
    memset(bridgeTrivialBytes(out),0,sizeof(*out));
    BridgeUnknown* project=currentProjectOwned();
    if(!project)return;
    const char* error=nullptr;
    void* history=checkedProjectHistory(project,&error);
    if(history){
        using Entry=void*(*)(void*);
        using Inhibited=bool(*)(void*);
        void* undo=bridge_edit::top<Entry>(history);
        out->historyKnown=1;
        out->undoEntryPresent=undo?1:0;
        out->undoEntry=(unsigned long long)(uintptr_t)undo;
        out->inhibited=bridge_edit::historyBusy(slot<Inhibited>(history,14)(history))?1:0;
    }else{
        out->historyError=error;
    }
    BridgeUnknown* event=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&event))==OK&&event){
        using Iterator=BridgeUnknown*(*)(void*);
        using End=bool(*)(void*);
        using Next=BridgeUnknown*(*)(void*);
        BridgeUnknown* iterator=slot<Iterator>(event,28)(event);
        if(iterator){
            int count=0;
            bool ended=false;
            while(count<logicalPresetObjectCountCap){
                if(slot<End>(iterator,4)(iterator)){ended=true;break;}
                if(!slot<Next>(iterator,3)(iterator))break;
                ++count;
            }
            // A walk that hit the cap is reported as unknown: a truncated count that changed for
            // the wrong reason would read as an edit.
            out->objectCountKnown=ended?1:0;
            out->objectCount=count;
            iterator->release();
        }
        event->release();
    }
    project->release();
}
static void logicalPresetEmitWitness(FILE* f,const char* field,const LogicalPresetWitness& witness){
    fprintf(f,",\"%s\":{\"history_known\":%s",field,witness.historyKnown?"true":"false");
    if(witness.historyKnown){
        fprintf(f,",\"undo_entry_present\":%s,\"undo_entry_identity\":\"%llx\",\"inhibited\":%s",
                witness.undoEntryPresent?"true":"false",witness.undoEntry,
                witness.inhibited?"true":"false");
    }else{
        fputs(",\"history_error\":",f);
        jsonString(f,witness.historyError?witness.historyError:"unavailable");
    }
    fprintf(f,",\"object_count_known\":%s",witness.objectCountKnown?"true":"false");
    if(witness.objectCountKnown)fprintf(f,",\"object_count\":%d",witness.objectCount);
    fputc('}',f);
}

// READ ONLY. The names are read out of the host's command catalogue at call time and matched with
// `strcmp`, so this listing cannot drift from the catalogue the way a compiled-in table would.
static void inspectLogicalPresetCensus(FILE* f,const char* argument){
    char pattern[logicalPresetCensusPatternCap+1]={};
    int maxEntries=0,readStates=1;
    if(!logicalPresetCensusArgument(argument,pattern,sizeof(pattern),&maxEntries,&readStates)){
        controlError(f,"invalid_census_payload");return;
    }
    BridgeUnknown* service=nullptr;
    if(!logicalPresetService(&service)){controlError(f,"command_service_unavailable");return;}
    LogicalPresetCatalog catalog={};
    if(!logicalPresetCatalogOpen(service,&catalog)){
        service->release();
        fprintf(f,"\"ok\":false,\"error\":\"preset_categories_not_in_the_live_catalogue\","
                  "\"category_count\":%d,\"how_to_fix\":\"the host's command catalogue does not "
                  "contain the two preset categories; run list_native_commands and read the category "
                  "names rather than assuming these two\"}",catalog.categoryCount);
        return;
    }
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"scope\":\"the_host_command_catalogue_at_call_time\",\"name_source\":"
          "\"list_native_commands_categories\",\"categories\":[",f);
    for(int k=0;k<logicalPresetCategoryCount;++k){
        if(k)fputc(',',f);
        fputs("{\"editor\":",f);jsonString(f,logicalPresetEditor[k]);
        fputs(",\"category\":",f);jsonString(f,logicalPresetCategory[k]);
        fprintf(f,",\"present\":%s,\"member_count\":%d}",catalog.index[k]>=0?"true":"false",
                catalog.memberCount[k]);
    }
    fputs("],\"presets\":[",f);
    int matched=0,emitted=0,statesRead=0,inCatalogue=0;
    for(int k=0;k<logicalPresetCategoryCount;++k){
        if(catalog.index[k]<0)continue;
        for(int j=0;j<catalog.memberCount[k];++j){
            const char* name=logicalPresetMember(service,catalog.index[k],j);
            if(!name)continue;
            ++inCatalogue;
            if(!logicalPresetContains(name,pattern))continue;
            ++matched;
            if(emitted>=maxEntries)continue;
            const bool denied=commandIsDenied(logicalPresetCategory[k],name);
            const bool modalAllowed=commandIsModalAllowed(logicalPresetCategory[k],name);
            int state=-1;
            if(readStates){state=logicalPresetState(service,logicalPresetCategory[k],name);++statesRead;}
            if(emitted)fputc(',',f);
            fputs("{\"index\":",f);fprintf(f,"%d",emitted);
            fputs(",\"editor\":",f);jsonString(f,logicalPresetEditor[k]);
            fputs(",\"category\":",f);jsonString(f,logicalPresetCategory[k]);
            fputs(",\"name\":",f);jsonString(f,name);
            fprintf(f,",\"catalogue_member_index\":%d,\"raw_tresult\":%d,\"enabled\":",j,state);
            if(state==0||state==1)fputs(state==0?"true":"false",f);else fputs("null",f);
            fprintf(f,",\"state_read\":%s,\"dispatchable\":%s,\"deny_list_refuses\":%s",
                    readStates?"true":"false",denied?"false":"true",denied?"true":"false");
            if(denied){
                fputs(",\"refusal_class\":",f);
                jsonString(f,modalAllowed?"modal_risk_open_host_dialog"
                                         :"destructive_or_unverified_risk");
            }
            fputc('}',f);
            ++emitted;
        }
    }
    fprintf(f,"],\"totals\":{\"entries_in_the_two_categories\":%d,\"matched\":%d,\"emitted\":%d,"
              "\"truncated\":%s,\"max\":%d,\"states_read\":%d,\"searchable\":%s,\"state_kind\":"
              "\"enabled_check_not_toggle_or_playback_state\",\"enabled_means\":"
              "\"this command is currently invocable given the present focus and selection; it is "
              "not a static property of the command\",\"state_read_is_not_an_existence_oracle\":true,"
              "\"existence_comes_from\":\"the catalogue list itself; measured on this host, the state "
              "call answers 1 for a name that cannot exist, for a category that cannot exist and for "
              "an empty name, exactly as it answers 1 for a real but disabled command - so a 1 in "
              "the enabled column is only meaningful because every name here was read OUT of the "
              "catalogue and never supplied by the caller\"}}",
            inCatalogue,matched,emitted,matched>emitted?"true":"false",maxEntries,statesRead,
            logicalPresetCatalogueSearchable(catalog)?"true":"false");
    service->release();
}

// MUTATING. One preset, by its exact catalogue name.
static void processLogicalPreset(FILE* f,unsigned long long requestId,const char* argument){
    char name[logicalPresetNameCap]={};
    const int decoded=logicalPresetDecodeName(argument,name,sizeof(name));
    if(decoded!=logicalPresetNameOk){
        controlError(f,decoded==logicalPresetNameTooLong?"preset_name_too_long"
                       :(decoded==logicalPresetNameEmptyAfterDecode?"preset_name_empty_after_decode"
                                                                   :"missing_preset_name"));
        return;
    }
    BridgeUnknown* service=nullptr;
    if(!logicalPresetService(&service)){controlError(f,"command_service_unavailable");return;}
    LogicalPresetCatalog catalog={};
    if(!logicalPresetCatalogOpen(service,&catalog)){
        service->release();
        fprintf(f,"\"ok\":false,\"error\":\"preset_categories_not_in_the_live_catalogue\","
                  "\"category_count\":%d,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",catalog.categoryCount);
        return;
    }
    LogicalPresetHit hit={-1,-1,-1};
    const int matches=logicalPresetResolve(service,catalog,name,&hit);
    if(matches!=1&&!logicalPresetCatalogueSearchable(catalog)){
        service->release();
        fprintf(f,"\"ok\":false,\"error\":\"preset_catalogue_members_unreadable\","
                  "\"category_count\":%d,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true,\"catalogue_resolved\":false,"
                  "\"why_not_a_missing_name\":\"the host named a preset category but reported no "
                  "readable members, so this call could not search; reporting that as an unknown "
                  "name would blame the name for a failed reading\"}",catalog.categoryCount);
        return;
    }
    if(matches!=1){
        service->release();
        // `catalogue_resolved` is false on purpose: a caller that cannot tell "the catalogue has no
        // such name" from "the dispatch was refused" will keep retrying a name that does not exist.
        fprintf(f,"\"ok\":false,\"error\":\"preset_name_not_in_the_live_catalogue\",\"matches\":%d,"
                  "\"name\":",matches);
        jsonString(f,name);
        fputs(",\"catalogue_resolved\":false,\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true,\"how_to_fix\":\"list the real names with "
              "logical_preset_census; this operation never guesses or corrects a name\"}",f);
        return;
    }
    const char* category=logicalPresetCategory[hit.which];
    // THE DENY LIST IS CONSULTED BEFORE THE STATE, because 15 of the 130 project presets open an
    // EDITOR WINDOW and refusing those is the point of the category-wide `Open ` rule. The three
    // commands in commandModalAllowed may be opened on purpose, under a lease, and this operation
    // does not do that on the caller's behalf.
    if(commandIsDenied(category,name)){
        const bool modalAllowed=commandIsModalAllowed(category,name);
        service->release();
        fputs("\"ok\":false,\"error\":",f);
        jsonString(f,modalAllowed?"preset_opens_a_window_use_open_host_dialog"
                                 :"preset_refused_by_the_command_deny_list");
        fputs(",\"name\":",f);jsonString(f,name);
        fputs(",\"category\":",f);jsonString(f,category);
        fprintf(f,",\"catalogue_resolved\":true,\"matches\":%d,\"deny_list_refuses\":true,"
                  "\"dispatched\":false,\"project_untouched_by_this_request\":true,"
                  "\"refusal_class\":",matches);
        jsonString(f,modalAllowed?"modal_risk_open_host_dialog":"destructive_or_unverified_risk");
        if(modalAllowed){
            fputs(",\"alternative\":\"open_host_dialog with this category and name percent-encoded, "
                  "with a lease between 5 and 600 seconds\"}",f);
        }else{
            // Named as a false positive of the deny list rather than hidden: `Open All Visible
            // Folders` starts with `Open ` and opens nothing, but the rule is category-wide.
            fputs(",\"note\":\"the deny rule for this category matches every name beginning with "
                  "\\\"Open \\\", and one of them (`Open All Visible Folders`) opens no window; the "
                  "refusal is reported rather than bypassed\"}",f);
        }
        return;
    }
    // THE STATE CHECK, BEFORE ANYTHING IS QUEUED. armPendingDispatch repeats it, so a command that
    // became disabled in between is still refused; this read is what lets the refusal carry the
    // value, and it is what makes "checked state, then dispatched" true of the wire and not only of
    // the intent.
    const int rawStateBefore=logicalPresetState(service,category,name);
    service->release();
    if(rawStateBefore!=0){
        fputs("\"ok\":false,\"error\":\"preset_not_enabled\",\"name\":",f);jsonString(f,name);
        fputs(",\"category\":",f);jsonString(f,category);
        fprintf(f,",\"catalogue_resolved\":true,\"matches\":%d,\"raw_state_before\":%d,"
                  "\"state_checked_before_dispatch\":true,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true,\"state_kind\":"
                  "\"enabled_check_not_toggle_or_playback_state\",\"why_this_matters\":"
                  "\"enabled is the host's availability given the PRESENT focus and selection, so a "
                  "preset checked with nothing selected answers disabled for a reason that is not "
                  "about the preset; note also that the state call is not an existence oracle, so "
                  "this refusal is trustworthy only because the name was resolved against the "
                  "catalogue first\"}",matches,rawStateBefore);
        return;
    }
    LogicalPresetWitness before={};
    logicalPresetWitnessNow(&before);
    int rawStateAtArm=0;
    const int armed=armPendingDispatch(category,name,requestId,&rawStateAtArm);
    if(armed==armDispatchSlotBusy){
        fputs("\"ok\":false,\"error\":\"another_dispatch_is_pending\",\"name\":",f);jsonString(f,name);
        fprintf(f,",\"pending_request\":%llu,\"in_flight\":%s,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",
                pendingDispatchRequest,pendingDispatchInFlight?"true":"false");
        return;
    }
    if(armed==armDispatchCommandDisabled){
        fputs("\"ok\":false,\"error\":\"preset_became_disabled_between_the_read_and_the_dispatch\","
              "\"name\":",f);
        jsonString(f,name);
        fprintf(f,",\"raw_state_before\":%d,\"raw_state_at_arm\":%d,\"dispatched\":false,"
                  "\"project_untouched_by_this_request\":true}",rawStateBefore,rawStateAtArm);
        return;
    }
    if(armed!=armDispatchOk){
        controlError(f,"dispatch_thread_unavailable");
        return;
    }
    memset(bridgeTrivialBytes(&logicalPresetRunState),0,sizeof(logicalPresetRunState));
    logicalPresetRunState.valid=true;
    logicalPresetRunState.request=requestId;
    logicalPresetRunState.which=hit.which;
    memcpy(logicalPresetRunState.name,name,strlen(name)+1);
    logicalPresetRunState.rawStateBefore=rawStateAtArm;
    logicalPresetRunState.before=before;
    fputs("\"ok\":true,\"queued\":true,\"name\":",f);jsonString(f,name);
    fputs(",\"category\":",f);jsonString(f,category);
    fputs(",\"editor\":",f);jsonString(f,logicalPresetEditor[hit.which]);
    fprintf(f,",\"catalogue_resolved\":true,\"matches\":%d,\"raw_state_before\":%d,"
              "\"state_checked_before_dispatch\":true,\"dispatched\":true,"
              "\"execution_deferred_to_worker_thread\":true,\"dispatch_result_proves_nothing\":true,"
              "\"confirmation_required\":true,\"confirm_with\":\"logical_preset_confirm\","
              "\"effect_verified\":false,\"undo_kind\":\"not_yet_measured\","
              "\"cubase_history_undo_verified\":false,\"project_saved\":false",
            matches,rawStateAtArm);
    logicalPresetEmitWitness(f,"witness_before_dispatch",before);
    fputc('}',f);
}

// READ ONLY. The post-dispatch witness, and the verdict. It reads the project ONLY when the
// dispatch slot is clear, because reading the object graph while the worker thread is editing it is
// a data race on a live project -- and the reply says which of the two happened.
static void inspectLogicalPresetConfirm(FILE* f){
    // `ok` is false when there is no run to report, because a caller that treats every ok:true as a
    // verdict would read "nothing was dispatched" as "the preset had no effect".
    if(!logicalPresetRunState.valid){
        fputs("\"ok\":false,\"read_only\":true,\"commands_dispatched_by_this_call\":false,"
              "\"run_recorded\":false,\"dispatch_slot_clear\":",f);
        fputs((!pendingDispatchArmed&&!pendingDispatchInFlight)?"true":"false",f);
        fputs(",\"error\":\"no_preset_dispatched_by_this_process\",\"how_to_fix\":\"call "
              "process_logical_preset first; this operation reports the witness for THAT run and "
              "does not dispatch anything itself\"}",f);
        return;
    }
    const bool clear=!pendingDispatchArmed&&!pendingDispatchInFlight;
    fputs("\"ok\":true,\"read_only\":true,\"commands_dispatched_by_this_call\":false,"
          "\"run_recorded\":true,\"name\":",f);jsonString(f,logicalPresetRunState.name);
    fputs(",\"category\":",f);jsonString(f,logicalPresetCategory[logicalPresetRunState.which]);
    fprintf(f,",\"request\":%llu,\"raw_state_before\":%d,\"dispatch_slot_clear\":%s",
            logicalPresetRunState.request,logicalPresetRunState.rawStateBefore,clear?"true":"false");
    logicalPresetEmitWitness(f,"witness_before_dispatch",logicalPresetRunState.before);
    if(!clear){
        // NOT A FAILURE, and not a measurement either. Named so a caller can retry rather than read
        // a missing verdict as a negative result.
        fprintf(f,",\"witness_read\":false,\"retry\":true,\"why_deferred\":\"the dispatch slot is "
                  "still held, so the worker may still be editing the project and this read would "
                  "race it\",\"slot_held_by_this_run\":%s}",
                pendingDispatchRequest==logicalPresetRunState.request?"true":"false");
        return;
    }
    LogicalPresetWitness after={};
    logicalPresetWitnessNow(&after);
    logicalPresetEmitWitness(f,"witness_after_dispatch",after);
    const bool historyMoved=logicalPresetRunState.before.historyKnown&&after.historyKnown&&
                            logicalPresetRunState.before.undoEntry!=after.undoEntry;
    const bool objectMoved=logicalPresetRunState.before.objectCountKnown&&after.objectCountKnown&&
                           logicalPresetRunState.before.objectCount!=after.objectCount;
    const char* witness="no_observable_change";
    if(historyMoved&&objectMoved)witness="history_entry_and_project_shape_changed";
    else if(historyMoved)witness="project_history_entry_changed";
    else if(objectMoved)witness="project_shape_changed_without_a_history_move";
    fprintf(f,",\"witness_read\":true,\"history_entry_moved\":%s,\"object_count_moved\":%s,"
              "\"effect_witness\":",historyMoved?"true":"false",objectMoved?"true":"false");
    jsonString(f,witness);
    fprintf(f,",\"effect_verified\":%s",(historyMoved||objectMoved)?"true":"false");
    fputs(",\"undo_kind\":",f);
    jsonString(f,historyMoved?"cubase_project_history_entry":"no_history_entry_observed");
    fprintf(f,",\"cubase_history_undo_verified\":%s",historyMoved?"true":"false");
    if(historyMoved){
        // The claim is attributed to the measurement that supports it, so a reader can audit it.
        fputs(",\"cubase_history_undo_verified_kind\":\"project_history_undo_entry_identity_moved\""
              ",\"undo_with\":\"dispatch_command:Edit|Undo\"",f);
    }else{
        fputs(",\"cubase_history_undo_verified_kind\":\"not_observed\","
              "\"no_observable_change_does_not_prove_no_effect\":\"a preset that edits inside an "
              "existing history entry, or that only changes data this bridge cannot read, moves "
              "neither witness; this reply reports what was measured and not what was hoped\"",f);
    }
    fputc('}',f);
}
