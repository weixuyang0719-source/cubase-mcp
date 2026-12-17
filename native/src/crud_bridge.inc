// Included after BridgeUnknown. Restricted command mailbox, executed by the initialization thread.
static const wchar_t* bridgeDir=desktop_mailbox::root();
static BridgeUnknown* liveBroker=nullptr;
static UINT_PTR bridgeTimer=0;
static DWORD bridgeThread=0;
static void trackRemoveConfirmationTick();
static unsigned long long lastRequest=0;
#include "pending_reply.h"
static BridgePendingReply pendingReply;
// Deploy 22: what the last handled request cost Cubase's UI thread (every handler runs on it).
//   handler_us   = QueryPerformanceCounter time spent inside the handler (writeSnapshot);
//   pumped_ticks = bridge timer ticks that fired during the handler (only when it pumps messages);
//   max_stall_us = longest stretch during the handler in which the UI thread processed no timer tick.
static char bridgeTimedOp[64]="";
static unsigned long long bridgeHandlerUs=0,bridgeMaxStallUs=0;
static unsigned bridgePumpedTicks=0;
static LARGE_INTEGER bridgeQpcFrequency{},bridgeLastTickQpc{};
static unsigned long long bridgeQpcMicros(const LARGE_INTEGER& from,const LARGE_INTEGER& to){
    if(!bridgeQpcFrequency.QuadPart)QueryPerformanceFrequency(&bridgeQpcFrequency);
    if(!bridgeQpcFrequency.QuadPart||to.QuadPart<from.QuadPart)return 0;
    return (unsigned long long)((to.QuadPart-from.QuadPart)*1000000.0/(double)bridgeQpcFrequency.QuadPart);
}
#include "native-handler-phases.hpp"
#include "volume-wal.hpp"
static void bridgeRememberOp(const char* op){
    size_t n=0;for(;op&&op[n]&&op[n]!=':'&&n+1<sizeof(bridgeTimedOp);++n){const char c=op[n];bridgeTimedOp[n]=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_')?c:'_';}
    bridgeTimedOp[n]=0;
}
// The log grew without bound (88 MB measured). Above 10 MB it is renamed to .1 (replacing an older .1).
static const unsigned long long bridgePublicationLogLimit=10ull*1024*1024;
static void bridgePublicationLog(const char* event,unsigned long long id,unsigned attempts,int error){
    wchar_t path[1024];swprintf_s(path,L"%lsbridge-publication.jsonl",bridgeDir);
    AcquireSRWLockExclusive(&bridgeLogLock);
    {WIN32_FILE_ATTRIBUTE_DATA info{};
     if(GetFileAttributesExW(path,GetFileExInfoStandard,&info)&&((((unsigned long long)info.nFileSizeHigh)<<32)|info.nFileSizeLow)>bridgePublicationLogLimit){
         wchar_t rotated[1040];swprintf_s(rotated,L"%ls.1",path);
         MoveFileExW(path,rotated,MOVEFILE_REPLACE_EXISTING);}}  // best effort: on failure the log keeps growing
    FILE* log=nullptr;_wfopen_s(&log,path,L"ab");
    if(log){
        fprintf(log,"{\"event\":\"%s\",\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"tick_ms\":%llu,\"attempts\":%u,\"error\":%d,\"archive_saved\":%s,\"archive_error\":%lu,\"archive_retention_complete\":%s,\"archive_pruned\":%u,\"op\":\"%s\",\"handler_us\":%llu,\"pumped_ticks\":%u,\"max_stall_us\":%llu%s%s}\n",
            event,id,GetCurrentProcessId(),GetCurrentThreadId(),GetTickCount64(),attempts,error,pendingReply.archive().saved?"true":"false",pendingReply.archive().error,pendingReply.archive().retentionComplete?"true":"false",pendingReply.archive().pruned,bridgeTimedOp,bridgeHandlerUs,bridgePumpedTicks,bridgeMaxStallUs,native_phases::active.field(id),volume_wal::writer.receipt(id));
        fclose(log);
    }
    ReleaseSRWLockExclusive(&bridgeLogLock);
}
static bool bridgeBusy=false;
static bool bridgeStopping=false;
static void stopBridge();
// The owner retains this flag until its callback really returns. A timeout is diagnostic only.
static DWORD bridgeBusySince=0;
static bool bridgeBusyWarning=false;
static bool bridgeLeaseTickActive=false;
static const UID mixerID={0x8a,0xcb,0x60,0x7f,0x78,0xb7,0xb5,0x4b,0x94,0x65,0xfb,0xb7,0xf9,0xcc,0xc8,0x27};
template<class F> static F slot(void* obj,int index){return reinterpret_cast<F>((*reinterpret_cast<void***>(obj))[index]);}
// A MALFORMED REPLY MUST NAME ITSELF. Every handler in this tree builds JSON with `fprintf`, so a
// missing/extra comma or a stray `%s` produces a reply the client can only describe as
//
//     no_reply: ... and it DID write a reply: the fresh reply is not valid JSON (Expecting property
//     name enclosed in double quotes: line 1 column 73319)
//
// which reads like a timeout and sends the reader after a wedged host. Three defects of exactly this
// shape cost three live runs in this session, and every one of them was found by a human reading an
// offset out of a client message. This check is the machine doing it instead: the reply is a FILE, so
// the bridge can read back what it is about to publish and scan it with a bracket/quote state machine.
//
// WHY NOT A REAL JSON PARSER. This is a plugin inside the user's DAW and it already links nothing but
// the CRT and Win32; a dependency for a diagnostic would be a worse trade than a 40-line scanner. The
// scanner cannot decide whether the JSON is VALID -- it decides whether the STRUCTURE is plausible:
// brackets and braces balance, no double comma, no comma immediately before a closer, and no
// unterminated string at the end. A `%s` that emitted nothing shows up as a double comma or a
// comma-before-closer, which is exactly the class that has bitten this file.
//
// IT NEVER BLOCKS THE REPLY. A diagnostic that refuses to answer when it suspects a fault would turn a
// cosmetic defect into a dead mailbox -- so the reply is published either way and the finding is
// LOGGED, with the offset and 48 bytes either side, which is everything the reader needs.
static bool bridgeReplyStructurePlausible(const char* text,size_t length,size_t* problemAt,
                                          const char** problem){
    *problemAt=0;*problem=nullptr;
    int depth=0;
    bool inString=false,escaped=false;
    char previousSignificant=0;
    for(size_t i=0;i<length;++i){
        const char c=text[i];
        if(inString){
            if(escaped){escaped=false;continue;}
            if(c=='\\'){escaped=true;continue;}
            if(c=='"')inString=false;
            continue;
        }
        if(c=='"'){
            // A VALUE POSITION IS THE ONLY PLACE A STRING MAY START, and a string right after another
            // string or after a closer is a missing comma -- the defect that produced
            // `..."key":{...}"next":...` in this session.
            if(previousSignificant=='}'||previousSignificant==']'||previousSignificant=='"'){
                *problemAt=i;*problem="string_starts_where_a_comma_belongs_between_two_values";
                return false;
            }
            inString=true;previousSignificant='"';
            continue;
        }
        if(c==',' ){
            if(previousSignificant==','){
                *problemAt=i;*problem="double_comma";return false;
            }
            if(previousSignificant=='{'||previousSignificant=='['||previousSignificant==':'){
                *problemAt=i;*problem="comma_where_a_value_belongs";return false;
            }
            previousSignificant=',';
            continue;
        }
        if(c=='{'||c=='['){++depth;previousSignificant=c;continue;}
        if(c=='}'||c==']'){
            --depth;
            if(depth<0){*problemAt=i;*problem="closer_without_an_opener";return false;}
            if(previousSignificant==','){*problemAt=i;*problem="comma_immediately_before_a_closer";return false;}
            previousSignificant=c;
            continue;
        }
        if(c==' '||c=='\t'||c=='\r'||c=='\n')continue;
        // A bare token: number, true/false/null.
        previousSignificant=c;
    }
    if(inString){*problemAt=length;*problem="unterminated_string_at_the_end_of_the_reply";return false;}
    if(depth!=0){*problemAt=length;*problem="unbalanced_brackets_or_braces_at_the_end_of_the_reply";return false;}
    return true;
}
static void bridgeReplySelfCheck(const wchar_t* path,const char* operation){
    FILE* file=nullptr;
    if(_wfopen_s(&file,path,L"rb")!=0||!file)return;
    static char buffer[262144];
    const size_t length=fread(buffer,1,sizeof(buffer)-1,file);
    // DID THIS CHECK SEE THE WHOLE REPLY? A reply larger than this buffer used to be judged
    // `unterminated_string_at_the_end_of_the_reply` at problemAt == 262143 -- the truncation was the
    // CHECK's, not the reply's. Measured 2026-10-24 on the running build: `inspect_host_menu` produced
    // a 327,615-byte reply that the CLIENT parsed successfully while this check logged a defect, and
    // 361 of the 413 defects ever recorded name either an unterminated string or unbalanced brackets
    // at that same offset, all of them menu-sized reads. Reporting the reader's own limit as a fault
    // in the writer is worse than not checking at all: it sends the next person to repair code that is
    // already correct. So a short read is reported as exactly what it is -- the reply was NOT checked
    // -- and only a reply this buffer could hold in full may be called malformed.
    const bool reply_exceeds_the_check=(length==sizeof(buffer)-1)&&(fgetc(file)!=EOF);
    fclose(file);
    buffer[length]=0;
    if(reply_exceeds_the_check){
        logEvent("bridge.reply_structure_unchecked_reply_larger_than_self_check_buffer",(int)length);
        return;
    }
    size_t problemAt=0;const char* problem=nullptr;
    if(bridgeReplyStructurePlausible(buffer,length,&problemAt,&problem)){
        logEvent("bridge.reply_structure_ok",(int)length);
        return;
    }
    // The finding is logged as ONE number and ONE name, plus the neighbourhood: `logEvent` carries an
    // int and a string, and the string is built here rather than at the call site so the two can never
    // describe different offsets.
    static char detail[256];
    const size_t begin=(problemAt>48)?(problemAt-48):0;
    size_t shown=0;
    for(size_t i=begin;i<length&&i<begin+96&&shown+5<sizeof(detail);++i){
        const unsigned char byte=static_cast<unsigned char>(buffer[i]);
        if(byte>=0x20&&byte<0x7F&&byte!='%'){
            detail[shown++]=static_cast<char>(byte);
        }else{
            static const char* hexDigits="0123456789abcdef";
            detail[shown++]='%';detail[shown++]=hexDigits[(byte>>4)&0xF];detail[shown++]=hexDigits[byte&0xF];
        }
    }
    detail[shown]=0;
    logEvent("bridge.reply_structure_defect",(int)problemAt);
    logEvent(problem,0);
    logEvent(operation?operation:"<no operation>",0);
    logEvent(detail,0);
}
static void jsonString(FILE* f,const char* s){
    fputc('"',f);if(s)for(size_t i=0;i<256&&s[i];++i){unsigned char c=(unsigned char)s[i];
        if(c=='"'||c=='\\'){fputc('\\',f);fputc(c,f);}else if(c<32||c>=127)fprintf(f,"\\u%04x",c);else fputc(c,f);
    }fputc('"',f);
}
// Names are internal byte identifiers; non-ASCII bytes use reversible U+00XX escapes.
static int treeBudget=0;
static void emitTree(FILE* f,void* obj,int depth){
    using Name=const char*(*)(void*);using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
    if(!obj||++treeBudget>512){fputs("null",f);return;}
    fputs("{\"identifier_bytes\":",f);jsonString(f,slot<Name>(obj,3)(obj));
    int32_t n=slot<Count>(obj,10)(obj);
    if(n<0||n>4096){fputs(",\"error\":\"invalid_child_count\"}",f);return;}
    fprintf(f,",\"child_count\":%d,\"children\":[",n);
    int emitted=0;
    if(depth>0)for(int32_t i=0;i<n&&treeBudget<512;++i){if(emitted++)fputc(',',f);emitTree(f,slot<Child>(obj,11)(obj,i),depth-1);}
    fprintf(f,"],\"truncated\":%s}",emitted<n?"true":"false");
}
#include "channel_parameters.inc"
#include "control_operations.inc"
#include "expanded_operations.inc"
#include "project_objects.inc"
#include "mapped_parameters.inc"
#include "command_states.inc"
#include "project_history.inc"
#include "nested_objects.inc"
#include "project_rename_probe.inc"
#include "track_create_probe.inc"
#include "plugins-v2/controller_readonly.inc"
#include "plugins-v2/inspect_insert_parameters.inc"
#include "plugins-automation/plugin_slots_readonly.inc"
// Size of the request operation buffer, as a string for fscanf_s's width field.
// One definition shared by the buffer declaration and the format string: they
// disagreed before (127 vs sizeof) and a width larger than the buffer is a
// buffer overflow, so they must not be maintained separately.
#define BRIDGE_OP_BUFFER 8192
#define BRIDGE_OP_WIDTH_STR "8191"
#include "mailbox_operation_read.h"
static void writeSnapshot(FILE* f,unsigned long long id,const char* op){
    fprintf(f,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,",id,GetCurrentProcessId(),GetCurrentThreadId());
    if(!strncmp(op,"inspect_midi_part_lock_state:",29)){inspectMidiPartLockState(f,op+29);return;}
    if(midiPartDeletePending()&&!midi_part_create_core::pendingAllows(op)&&!midi_part_delete_core::ownControl(op)){fputs("\"write_attempted\":false,\"mutation_submitted\":false,\"refusal_stage\":\"not_submitted\",",f);controlError(f,"owned_or_unknown_Part_delete_blocks_other_writes_use_owned_control");return;}
    if(midiPartCreatePending()&&!midi_part_create_core::pendingAllows(op)){fputs("\"write_attempted\":false,\"mutation_submitted\":false,\"refusal_stage\":\"not_submitted\",",f);controlError(f,"owned_or_unknown_empty_Part_receipt_blocks_other_mutations_use_receipt_control");return;}
    if(!strcmp(op,"status")){fputs("\"ok\":true,\"bridge_variant\":\"crud_candidate_v1\",\"diagnostic_operations\":[\"inspect_insert_parameters\",\"test_track_create_undo\",\"inspect_nested_project\",\"test_project_rename_undo\",\"inspect_project_history\",\"inspect_command_states\",\"inspect_mapped_parameters\",\"inspect_project\",\"inspect_project_objects\",\"list_native_commands\",\"inspect_mixer\",\"inspect_plugins\",\"probe_note_factory\"],\"broker_available\":true,\"read_only\":false,\"mutation_scope\":\"audio_track_volume_and_test_project_native_transactions\"}",f);return;}
    if(!strcmp(op,"test_track_create_undo")){testTrackCreateUndo(f,id);return;}
    if(!strcmp(op,"inspect_nested_project")){inspectNestedProjectObjects(f);return;}
    if(!strcmp(op,"test_project_rename_undo")){testProjectRenameUndo(f,id);return;}
    if(!strcmp(op,"inspect_project_history")){inspectProjectHistory(f);return;}
    if(!strcmp(op,"inspect_command_states")){inspectCommandStates(f);return;}
    if(!strcmp(op,"inspect_project_objects")){inspectProjectObjects(f);return;}
    if(!strcmp(op,"inspect_project")){inspectProjectPresence(f);return;}
    if(!strcmp(op,"probe_note_factory")){probeDetachedNote(f);return;}
    if(!strcmp(op,"list_native_commands")){listNativeCommands(f);return;}
    // THE MIDI-NOTE INSERT, BOTH HALVES. `insert_midi_notes:` is unchanged -- it still undoes itself --
    // and `insert_midi_notes:KEEP|...` is the same payload behind a flag, so the keep form needs no
    // route of its own (the handler consumes the flag before the dry run).
    //
    // `insert_midi_notes_undo:` IS THE RECEIPT'S OTHER END, and it lives HERE because this is where the
    // insert's own route lives. It was first written only in the generator's injected dispatch block,
    // which sits BELOW the unsupported-operation filter, so the host ADVERTISED the operation, the
    // insert reply PRINTED `insert_midi_notes_undo:<label>` as the undo receipt, and the host then
    // answered that exact wire with `unsupported_operation`. That is the eleventh recurrence of "routed
    // but not let through" and the most misleading version of it, because the form the host refused was
    // one the host itself had just handed out. Above this filter it cannot be refused by it.
    //
    // THE UNDO ROUTE IS TESTED FIRST, and the literal is 23 characters including its colon. Neither
    // literal is a prefix of the other (`insert_midi_notes:` is 18 characters and its 18th is `:`,
    // while `insert_midi_notes_undo:` has `_` there), but the order is stated anyway because the chain
    // is one long if/else and `test_dispatch_offsets.py` fails on a prefix collision -- the recorded
    // `set_tempo` / `set_tempo_via_box` shadowing.
    if(!strncmp(op,"insert_midi_notes_undo:",23)){undoMidiNotesInsert(f,op+23);return;}
    if(!strncmp(op,"insert_midi_notes:",18)){insertMidiNotes(f,id,op+18,false);return;}
    // Domain 5: the same insert chain with the event class addressed by interface UID. 15 is the
    // literal's length INCLUDING its colon; the handler then receives the bytes after it.
    if(!strncmp(op,"insert_midi_cc:",15)){insertMidiCC(f,id,op+15,false);return;}
    // AND it must appear in the conjunction below as well, or the filter refuses the operation before
    // the route above can run -- the shape this repository has already paid for twice ("routed but not
    // let through reads exactly like the host refusing it").
    if(strcmp(op,"inspect_insert_parameters")&&strcmp(op,"inspect_mapped_parameters")&&strcmp(op,"inspect_plugins")&&strcmp(op,"inspect_mixer")&&strcmp(op,"list_channels")&&strcmp(op,"describe_channels")&&strcmp(op,"volume_roundtrip")&&strcmp(op,"list_tracks")&&strcmp(op,"undo_tool_change")&&strncmp(op,"set_volume:",11)){fputs("\"ok\":false,\"error\":\"unsupported_operation\"}",f);return;}
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    BridgeUnknown* mixer=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,mixerID,reinterpret_cast<void**>(&mixer));
    if(r!=OK||!mixer){fprintf(f,"\"ok\":false,\"error\":\"mixer_service_unavailable\",\"result\":%d}",r);return;}
    using Find=void*(*)(void*,const char*,int32_t);
    void* root=slot<Find>(mixer,6)(mixer,"VST Mixer",0);
    if(!root){fputs("\"ok\":false,\"error\":\"mixer_root_unavailable\"}",f);mixer->release();return;}
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int32_t n=slot<Count>(root,10)(root);void* channels=nullptr;
    if(n>=0&&n<=512)for(int i=0;i<n;++i){void* c=slot<Child>(root,11)(root,i);if(!c)continue;
        const char* name=slot<Name>(c,3)(c);if(name&&!strcmp(name,"Channels")){channels=c;break;}}
    if(channels&&!strcmp(op,"inspect_insert_parameters")){inspectInsertParameters(f,channels);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_mapped_parameters")){inspectMappedParameters(f,channels);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_mixer")){inspectMixerParameters(f,channels);mixer->release();return;}
    if(channels&&!strcmp(op,"inspect_plugins")){pluginSlotsReadonly(f,channels);mixer->release();return;}
    if(channels&&(!strcmp(op,"list_tracks")||!strcmp(op,"undo_tool_change")||!strncmp(op,"set_volume:",11))){controlRequest(f,channels,id,op);mixer->release();return;}
    if(channels&&!strcmp(op,"describe_channels")){describeChannels(f,channels);mixer->release();return;}
    if(channels&&!strcmp(op,"volume_roundtrip")){volumeRoundtrip(f,channels,id);mixer->release();return;}
    if(channels){fputs("\"ok\":true,\"channel_tree\":",f);treeBudget=0;emitTree(f,channels,3);fputc('}',f);}
    else fputs("\"ok\":false,\"error\":\"channels_node_unavailable\"}",f);
    mixer->release();
}
static void CALLBACK bridgeTick(HWND,UINT,UINT_PTR,DWORD){
    static bool first=true;if(first){logEvent("bridge.first_tick");first=false;}
    if(!liveBroker||bridgeStopping||GetCurrentThreadId()!=bridgeThread)return;
    // A lease may need dismissal while a handler pumps messages. Prevent the lease itself
    // from recursively entering, then keep mailbox ownership with the original handler.
    if(!bridgeLeaseTickActive){
        bridgeLeaseTickActive=true;
        struct LeaseGuard{~LeaseGuard(){bridgeLeaseTickActive=false;}} leaseGuard;
        trackRemoveConfirmationTick();
        hostDialogLeaseTick();
    }
    if(bridgeBusy){
        // Deploy 22: a tick while busy means the handler is pumping messages; record the gap since the last one.
        {LARGE_INTEGER now{};QueryPerformanceCounter(&now);
         if(bridgeLastTickQpc.QuadPart){const auto gap=bridgeQpcMicros(bridgeLastTickQpc,now);++bridgePumpedTicks;if(gap>bridgeMaxStallUs)bridgeMaxStallUs=gap;}
         bridgeLastTickQpc=now;}
        DWORD held=GetTickCount()-bridgeBusySince;
        if(held>=10000&&!bridgeBusyWarning){
            bridgeBusyWarning=true;
            logEvent("bridge.busy_budget_exceeded",(int)held);
        }
        return;
    }
    wchar_t input[1024],output[1024],temp[1024];
    swprintf_s(input,L"%lsbridge-request.txt",bridgeDir);swprintf_s(output,L"%lsbridge-response.json",bridgeDir);swprintf_s(temp,L"%lsbridge-response.tmp",bridgeDir);
    // Preserve original bytes across UI ticks. This path never calls a handler.
    // Even successful recovery yields before accepting another mailbox request.
    if(pendingReply.pending()){
        const auto replyId=pendingReply.id();
        if(pendingReply.publish(temp,output)){
            logEvent("bridge.reply_publish_recovered",(int)pendingReply.attempts());
            bridgePublicationLog("published_recovered",replyId,pendingReply.attempts(),0);
        }
        return;
    }
    FILE* req=nullptr;_wfopen_s(&req,input,L"rb");if(!req)return;
    unsigned long long id=0;std::string operation;bool operationOverflow=false;const char*operationReadError=nullptr;int parsed=bridgeReadOperationDynamic<BRIDGE_OP_BUFFER>(req,id,operation,operationOverflow,operationReadError);fclose(req);const char*op=operation.c_str();
    if(parsed!=2){logEvent("bridge.parse_error",parsed);return;}
    if(parsed!=2||!id||id<=lastRequest)return;
    // Reserve before opening temp: an unexpected occupied publisher cannot be overwritten.
    if(!pendingReply.ready(id)){
        logEvent("bridge.reply_pending_conflict");
        bridgePublicationLog("pending_conflict",id,pendingReply.attempts(),0);return;
    }
    FILE* out=nullptr;_wfopen_s(&out,temp,L"w+b");
    if(!out){
        const auto error=GetLastError();pendingReply.discard();
        logEvent("bridge.reply_open_failed",(int)error);
        bridgePublicationLog("open_failed",id,0,(int)error);return;
    }
    lastRequest=id;bridgeBusy=true;bridgeBusySince=GetTickCount();bridgeBusyWarning=false;
    bridgeRememberOp(op);bridgeHandlerUs=0;bridgeMaxStallUs=0;bridgePumpedTicks=0;
    LARGE_INTEGER handlerStart{};QueryPerformanceCounter(&handlerStart);bridgeLastTickQpc=handlerStart;native_phases::active.start(id,handlerStart);
    struct RequestGuard{~RequestGuard(){bridgeBusy=false;if(bridgeStopping)stopBridge();}} requestGuard;
    {try{if(operationReadError)fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"ok\":false,\"error\":\"%s\",\"executed\":false}",id,GetCurrentProcessId(),GetCurrentThreadId(),operationReadError);else if(operationOverflow)fprintf(out,"{\"id\":%llu,\"pid\":%lu,\"thread\":%lu,\"protocol\":1,\"ok\":false,\"error\":\"operation_too_long_or_extra_token\",\"executed\":false}",id,GetCurrentProcessId(),GetCurrentThreadId());else writeSnapshot(out,id,op);}catch(...){
            fclose(out);pendingReply.discard();
            logEvent("bridge.reply_handler_exception");
            bridgePublicationLog("handler_exception_unknown_result",id,0,0);return;
        }
        {LARGE_INTEGER handlerEnd{};QueryPerformanceCounter(&handlerEnd);bridgeHandlerUs=bridgeQpcMicros(handlerStart,handlerEnd);native_phases::active.finish(handlerEnd);
         const auto tail=bridgeQpcMicros(bridgeLastTickQpc,handlerEnd);if(tail>bridgeMaxStallUs)bridgeMaxStallUs=tail;
         // Append the timing as the reply's last members, only when the handler closed a JSON object.
         int before=EOF;if(!ferror(out)&&!fflush(out)&&!fseek(out,-2,SEEK_END)&&(before=fgetc(out))!=EOF&&before!='{'&&fgetc(out)=='}'&&!fseek(out,-1,SEEK_END))
             fprintf(out,",\"main_thread_us\":%llu,\"ui_pumped_ticks\":%u,\"ui_max_stall_us\":%llu}",bridgeHandlerUs,bridgePumpedTicks,bridgeMaxStallUs);}
        const int writeError=ferror(out);const int closeError=fclose(out);
        if(writeError||closeError){
            pendingReply.discard();
            logEvent("bridge.reply_write_failed",writeError?writeError:closeError);
            bridgePublicationLog("write_failed_unknown_result",id,0,writeError?writeError:closeError);return;
        }
        // THE SELF-CHECK RUNS ON THE FILE THAT IS ABOUT TO BE PUBLISHED, before the rename, so what is
        // checked is exactly what the client will read. It never changes the reply -- a diagnostic that
        // withholds an answer because it dislikes the answer would turn a cosmetic defect into a dead
        // mailbox -- it only writes a named finding into the lifecycle log.
        bridgeReplySelfCheck(temp,op);
        // A completed handler must never run again merely to repair its receipt.
        if(!pendingReply.publish(temp,output)){
            logEvent("bridge.reply_publish_failed",(int)pendingReply.error());
            bridgePublicationLog("publish_failed",id,pendingReply.attempts(),(int)pendingReply.error());
        }else bridgePublicationLog("published",id,pendingReply.attempts(),0);}
}
static void startBridge(BridgeUnknown* broker){
    if(liveBroker)return;
    // This prototype requires a host restart to replace the DLL. Pinning prevents a
    // reentrant service termination from unloading code underneath an active callback.
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&startBridge),&pinned)){
        logEvent("bridge.module_pin_failed",(int)GetLastError());return;
    }
    // Initialize a delivery session; do not reset lastRequest's execution deduplication.
    if(pendingReply.pending()){
        logEvent("bridge.reply_pending_discarded_start",(int)pendingReply.error());
        bridgePublicationLog("start_discarded_unknown_result",pendingReply.id(),pendingReply.attempts(),(int)pendingReply.error());
        pendingReply.discard();
    }
    bridgeStopping=false;liveBroker=broker;broker->addRef();bridgeThread=GetCurrentThreadId();
    bridgeTimer=SetTimer(nullptr,0,50,bridgeTick);logEvent("bridge.timer",bridgeTimer?0:1);
}
static void stopBridge(){
    bridgeStopping=true;
    if(bridgeTimer){KillTimer(nullptr,bridgeTimer);bridgeTimer=0;}
    if(bridgeBusy){logEvent("bridge.stop_deferred_active_request");return;}
    if(!stopPendingDispatchThread()){logEvent("bridge.stop_deferred_worker");return;}
    // The active-handler guard above must return first: its reply may not yet exist.
    // With the timer stopped, make one final nonblocking publication attempt.
    // If blocked, retain temp for diagnosis but never revive it in another session.
    if(pendingReply.pending()){
        wchar_t output[1024],temp[1024];
        swprintf_s(output,L"%lsbridge-response.json",bridgeDir);
        swprintf_s(temp,L"%lsbridge-response.tmp",bridgeDir);
        const auto replyId=pendingReply.id();
        if(!pendingReply.publish(temp,output)){
            logEvent("bridge.reply_pending_discarded_stop",(int)pendingReply.error());
            bridgePublicationLog("stop_discarded_unknown_result",replyId,pendingReply.attempts(),(int)pendingReply.error());
            pendingReply.discard();
        }else{
            logEvent("bridge.reply_publish_recovered_stop",(int)pendingReply.attempts());
            bridgePublicationLog("published_recovered_stop",replyId,pendingReply.attempts(),0);
        }
    }
    // BRIDGE_STOP_COMPONENT_CLEANUP
    clearControl();
    if(liveBroker){liveBroker->release();liveBroker=nullptr;}
}
