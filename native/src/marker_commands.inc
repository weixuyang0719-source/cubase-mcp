// Domain 16 (markers_arranger): markers, cycle markers, Arranger parts and chains, flatten.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_markers[:w=<n>]             READ ONLY  the marker surface: per-command enabled
//                                       state, the transport position, and optionally one
//                                       host window resolved to its census index
//   marker_locate[:next=1]              MUTATING   Locate Next Marker, verified by an
//   marker_locate[:prev=1]              MUTATING   Locate Previous Marker, same verification
//   marker_locate[:slot=<1..9>]         MUTATING   To Marker N, same verification
//   marker_locate[:sweep=1]             MUTATING   the bounded listing: every marker position
//                                       slot, plus the project end, one dispatch at a time
//   marker_create:<position_seconds>    MUTATING   insert a position marker at the cursor,
//                                       gated on the caller naming where the cursor is
//   marker_rename:<w>:<c>:<old>:<new>   MUTATING   write a marker name through the host's own
//                                       Markers-window text control
//   inspect_cycle_markers               READ ONLY  the cycle-marker COMMAND surface: every Marker/
//                                       Transport/Zoom member that acts on a cycle marker, with its
//                                       bit, plus what those bits do and do not answer
//   cycle_marker_locate:<1..9>          MUTATING   read cycle marker N with TWO independent readers
//                                       (`Transport|To Cycle Marker N` moves only the cursor;
//                                       `Transport|Recall Cycle Marker N` moves the locator pair)
//                                       and report whether they agree
//   cycle_marker_create                 MUTATING   Marker|Insert Cycle Marker, gated on the caller
//                                       naming the locator pair it expects, and verified by a
//                                       before/after sweep of `To Cycle Marker N` -- cursor-only,
//                                       so the verification itself does not rewrite project state
//   arranger_census                     READ ONLY  every Arranger command's bit, plus the negative
//                                       controls that decide whether a bit of 1 means "disabled" or
//                                       "not a command at all"
//
// Unit: positions are SECONDS. Domain 14 established it (time-unit-resolved.md: slope 1.0009
// native units per wall-clock second; a part whose native duration of 4 is shown as 4 s, i.e. 2
// bars at 120 BPM). Every position this file emits or compares is that same number, so 4 s is two
// bars at 120 BPM and no conversion is applied anywhere here.
//
// The readback that makes a dispatch verifiable is a POSITION, and the position reader is already
// proven: `readNativeTransport` (transport_native.inc) returns seconds to double precision through
// a vtable-pinned call. So a locate command is confirmed by reading where the transport landed and
// comparing it with the position before the dispatch -- never by the dispatch's own return value,
// which is 0 for accepted and for failed alike (command_dispatch.inc:292).
//
// A dispatch cannot be awaited from here. `armPendingDispatch` queues it onto its own worker thread
// whose only job is to sit in the command service's nested message loop, and the reply says
// `queued`, not `executed`. The confirmation loop below therefore POLLS the position from this
// thread until the move lands and the queued slot is free again, bounded by a wall-clock budget it
// reports in milliseconds. That wait is why these operations answer in tenths of a second rather
// than instantly; it is the price of an in-call independent read, and the alternative -- answering
// `queued` and hoping -- is the defect this domain exists to remove.
//
// `enabled: false` is NOT "this command is missing". Measured on host pid 93152 in this session:
// `Marker|THIS COMMAND DOES NOT EXIST` and `NoSuchCategory|Insert Marker` both answer raw_tresult
// 1, byte-identical to the reply every one of the 27 `Arranger|*` commands gives. The catalog
// (2090 entries, `list_native_commands`) is what separates the two, which is why `inspect_markers`
// reports the raw_tresult beside each name instead of a bare boolean.
//
// `Transport|Locate Next Marker` has a fallback a position read alone cannot see: measured with no
// marker ahead of the cursor it lands on the project end, which is where `Transport|Goto End`
// lands. The sweep therefore dispatches `Goto End` and reports the number, so a caller can tell
// "reached a marker" from "clamped to the end" by comparing two positions. Reporting the locate as
// precise without that number would overstate it.
//
// The destructive half of this domain is deliberately NOT implemented: removing a marker,
// flattening an Arranger chain and removing a part. This bridge cannot read any of them back --
// there is no marker list, no chain object and no reader for either -- so their effect would be
// unmeasurable, which is the same disqualification the command deny list applies to unverifiable
// mutations. A removal that cannot be confirmed is a removal nobody can audit.
//
// `Project|Open Markers` is refused by the deny list because it opens a window, and the lease route
// (`open_host_dialog`) is the candidate for it. Measuring that is what `inspect_markers`'s `w=`
// argument prepares for: it reports whether a window at that census index exists, what class and
// title it has, and how many writable controls and buttons this process has in total. It is a
// MEASUREMENT, not a claim that the Markers window is the one found -- the titles are localised, so
// identity is left to the caller. `marker_rename` then refuses by name unless a window AND a
// writable control both resolve, because "the text landed" only means something on a control that
// was identified first.

// The four operations, as the fixed table the replies and the tests share. `mode` is what keeps a
// READ ONLY operation from being described as a mutation and the reverse.
struct MarkerOperation {const char* name;const char* mode;const char* wire;};
static const MarkerOperation markerOperations[]={
    {"inspect_markers","READ ONLY","inspect_markers[:w=<n>]"},
    {"marker_locate","MUTATING","marker_locate[:next=1|:prev=1|:slot=<1..9>|:sweep=1]"},
    {"marker_create","MUTATING","marker_create:<position_seconds>"},
    {"marker_rename","MUTATING","marker_rename:<w>:<c>:<old_name>:<new_name>"},
    {"inspect_cycle_markers","READ ONLY","inspect_cycle_markers"},
    {"cycle_marker_locate","MUTATING","cycle_marker_locate:<1..9>"},
    {"cycle_marker_create","MUTATING","cycle_marker_create:<left_seconds>:<right_seconds>"},
    {"arranger_census","READ ONLY","arranger_census"},
};
static const int markerOperationCount=(int)(sizeof(markerOperations)/sizeof(markerOperations[0]));

// The confirmation budget. Measured context: on this host a `transport_status` has taken 107.6 s
// under contention (task-p-marker-arranger-findings.md 8), so a budget in the tens of seconds is
// not paranoia -- it is the difference between "the command did nothing" and "the command had not
// landed yet". It is spent only while a dispatch is outstanding, and every reply reports it.
static const unsigned long long markerSettleBudgetMs=20000;
static const unsigned long long markerSettlePollMs=25;
// Two consecutive reads must agree within this before a landing counts as settled. 1e-6 s is one
// microsecond, far below one sample at any audio rate and far above double noise on a value of this
// magnitude, so it cannot call a moving transport settled.
static const double markerSettleTolerance=1e-6;

static const int markerProbeCap=24;                          // slots, boundaries and end probe
static const int markerSlotCap=9;                            // To Marker 1..9; no To Marker 10
static const int markerEndProbeIndex=markerSlotCap+2;        // probes[0..8] slots, 9 next, 10 prev
static const int markerBatchCap=3*(markerSlotCap+2);
static const int markerProbeKindSlot=0;
static const int markerProbeKindNext=1;
static const int markerProbeKindPrev=2;
static const int markerOutcomeUnqueried=0;
static const int markerOutcomeLanded=1;
static const int markerOutcomeUnchanged=2;
static const int markerOutcomeUnreadable=3;
static const int markerOutcomeDisabled=4;
static const int markerOutcomeModal=5;
static const int markerOutcomeSlotBusy=6;

static_assert(sizeof(double)==8,"the transport position crosses the host ABI as a 64-bit double "
              "(readNativeTransport declares slot 8 as double(*)(void*)); a narrower double would "
              "truncate every position comparison in this file");
static_assert(markerProbeCap>markerEndProbeIndex,"the probe array must hold every To Marker slot "
              "plus the two relative locates and the end probe, or one would be silently dropped "
              "from the census while the reply still called the listing complete");
static_assert(markerBatchCap>=3*markerSlotCap,"the per-request dispatch cap must cover the slot "
              "listing and the end probe; a smaller cap would truncate the listing silently");

struct MarkerProbe {
    int kind;
    int slot;                                  // 1..9 for a slot probe, 0 for a relative locate
    const char* category;                      // points at a literal or a formatted slot buffer
    const char* command;
    int rawState;                              // the service's own answer: 0 enabled, 1 not
    int outcome;                               // one of the markerOutcome* codes
    double baselinePosition;
    double position;
    bool baselineReadable;
    bool readBackOk;
};
struct MarkerSurfaceCensus {
    MarkerProbe probes[markerProbeCap];
    char slotCommands[markerSlotCap][24];
    int probeCount;
    int queried;
    int enabled;
    bool windowRequested;
    int windowIndex;
    bool windowFound;
    int windowWritable;
    int windowButtons;
    int windowsSeen;
    unsigned long long windowScanMs;
};
// One instance, deliberately: the mailbox serves ONE request at a time, and both the read and the
// write operations reuse the census the same call just filled.
static MarkerSurfaceCensus markerSurfaceCensus;

// The refusal tail for an operation that has already written its own JSON prefix. A reply that is
// half a prefix and half a sentence is unparseable JSON, which the client reports as a timeout --
// the failure mode host_controls.inc:263 records at length.
static void markerRefuseTail(FILE* f,const char* message){
    fputs(",\"error\":",f);jsonString(f,message);
    fputs(",\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
}
static const char* markerOutcomeName(int outcome){
    if(outcome==markerOutcomeLanded)return "landed";
    if(outcome==markerOutcomeUnchanged)return "unchanged_at_target";
    if(outcome==markerOutcomeUnreadable)return "unreadable";
    if(outcome==markerOutcomeDisabled)return "disabled_or_absent";
    if(outcome==markerOutcomeModal)return "refused_as_modal_risk";
    if(outcome==markerOutcomeSlotBusy)return "dispatch_slot_busy";
    return "not_probed";
}
static const char* markerProbeKindName(int kind){
    return kind==markerProbeKindSlot?"slot":(kind==markerProbeKindNext?"next":"previous");
}
static bool markerPollPendingDispatch(unsigned long long deadline){
    while(pendingDispatchBusy()){
        if(GetTickCount64()>=deadline)return false;
        Sleep(5);
    }
    return true;
}
static bool markerTransportPosition(double* out,const char** error){
    NativeTransportState state;
    if(!readNativeTransport(state,error))return false;
    *out=state.position;
    return true;
}
static Result markerCommandState(const char* category,const char* command,int* rawOut){
    if(rawOut)*rawOut=-1;
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using State=Result(*)(void*,const char*,const char*);
    if(!liveBroker)return (Result)0x80004005;
    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();return r==OK?(Result)0x80004005:r;}
    Result state=slot<State>(service,8)(service,category,command);
    service->release();
    if(rawOut)*rawOut=(int)state;
    return state;
}
static int markerProbeIndexForSlot(int slot){
    return slot>=1&&slot<=markerSlotCap?slot-1:markerEndProbeIndex;
}

// READ ONLY. Fill the probe table: the enabled state of every command this domain can act through,
// plus whichever window index the caller named. It dispatches nothing.
static void markerFillSurface(const char* argument){
    markerSurfaceCensus={};
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    for(int i=0;i<markerSlotCap;++i){
        sprintf_s(census.slotCommands[i],sizeof(census.slotCommands[i]),"To Marker %d",i+1);
        MarkerProbe& probe=census.probes[census.probeCount];
        probe.kind=markerProbeKindSlot;
        probe.slot=i+1;
        probe.category="Transport";
        probe.command=census.slotCommands[i];
        ++census.probeCount;
    }
    MarkerProbe& next=census.probes[census.probeCount++];
    next.kind=markerProbeKindNext;next.category="Transport";next.command="Locate Next Marker";
    MarkerProbe& previous=census.probes[census.probeCount++];
    previous.kind=markerProbeKindPrev;previous.category="Transport";
    previous.command="Locate Previous Marker";
    for(int i=0;i<census.probeCount;++i){
        MarkerProbe& probe=census.probes[i];
        probe.rawState=(int)markerCommandState(probe.category,probe.command,nullptr);
        probe.outcome=probe.rawState==0?markerOutcomeUnqueried:markerOutcomeDisabled;
        ++census.queried;
        if(probe.rawState==0)++census.enabled;
    }
    if(argument){
        const char* w=strstr(argument,"w=");
        if(w){
            int parsed=-1;
            if(sscanf_s(w+2,"%d",&parsed)==1&&parsed>=0){
                census.windowRequested=true;
                census.windowIndex=parsed;
            }
        }
    }
}

// READ ONLY. Resolve ONE census index to a visible top-level window of this process, and report
// what it is. The identity test is deliberately weak and reported as such: it is a fresh QUIET
// census with no title match (titles are localised -- "在光标处插入节奏事件" is what this host shows
// for a tempo box), so a hit means "a visible window of this process at that index, playing host to
// at least one writable control or button". The caller compares the index with its own listing.
static void markerResolveWindow(char* identifier,size_t size,unsigned long long* scanMs){
    if(identifier&&size)identifier[0]=0;
    if(scanMs)*scanMs=0;
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    census.windowFound=false;
    census.windowWritable=census.windowButtons=0;
    HostControlCensus saved=hostCensusState;      // restored on every exit: the writer reuses it
    const unsigned long long started=GetTickCount64();
    // QUIET: `f` is the response stream, and a census body spliced into it is not cosmetic -- it is
    // unparseable JSON, which the client reports as a timeout (host_controls.inc:80).
    hostControlCensusRun(nullptr,false,true);
    const HostControlCensus& scan=hostCensusState;
    census.windowWritable=scan.writableIndex;
    census.windowButtons=scan.buttonIndex;
    census.windowsSeen=scan.windowIndex;
    HWND target=nullptr;
    if(census.windowIndex<hostControlWindowsReported)target=scan.windowHandle[census.windowIndex];
    else if(census.windowIndex<scan.windowIndex){
        // Past the reported cap but a real index: re-walk to reach it, so a legitimate index is not
        // refused merely because the listing truncates at hostControlWindowsReported windows.
        int seen=0;
        for(HWND window=GetTopWindow(nullptr);window;window=GetWindow(window,GW_HWNDNEXT)){
            DWORD owner=0;GetWindowThreadProcessId(window,&owner);
            if(owner!=GetCurrentProcessId())continue;
            if(seen++==census.windowIndex){target=window;break;}
        }
    }
    if(target&&IsWindow(target)&&IsWindowVisible(target)){
        census.windowFound=true;
        wchar_t klass[64]={0},title[192]={0};
        GetClassNameW(target,klass,64);
        GetWindowTextW(target,title,192);
        char klassUtf8[256]={0},titleUtf8[768]={0};
        WideCharToMultiByte(CP_UTF8,0,klass,-1,klassUtf8,sizeof(klassUtf8),nullptr,nullptr);
        WideCharToMultiByte(CP_UTF8,0,title,-1,titleUtf8,sizeof(titleUtf8),nullptr,nullptr);
        _snprintf_s(identifier,size,_TRUNCATE,"%s|%s",klassUtf8,titleUtf8);
    }
    hostCensusState=saved;
    const unsigned long long elapsed=GetTickCount64()-started;
    census.windowScanMs=elapsed;
    if(scanMs)*scanMs=elapsed;
}

static void markerEmitSurface(FILE* f,const char* argument){
    markerFillSurface(argument);
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    NativeTransportState state;const char* error=nullptr;
    const bool positionReadable=readNativeTransport(state,&error);
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"scope\":\"marker_command_surface_and_transport_position\","
          "\"catalog_authority\":\"list_native_commands (2090 entries); a name absent there is "
          "reported by the service exactly as a disabled one, so raw_tresult alone cannot tell "
          "them apart\",\"position_unit\":\"seconds\",\"operations\":[",f);
    for(int i=0;i<markerOperationCount;++i){
        if(i)fputc(',',f);
        fputs("{\"operation\":",f);jsonString(f,markerOperations[i].name);
        fputs(",\"mode\":",f);jsonString(f,markerOperations[i].mode);
        fputs(",\"wire\":",f);jsonString(f,markerOperations[i].wire);fputc('}',f);
    }
    fprintf(f,"],\"position_readable\":%s",positionReadable?"true":"false");
    if(positionReadable)
        fprintf(f,",\"position_seconds\":%.17g,\"position_raw\":%.17g",state.position,state.position);
    else{
        fputs(",\"position_error\":",f);jsonString(f,error?error:"unreadable");
    }
    fprintf(f,",\"probe_count\":%d,\"probe_enabled\":%d,\"probes\":[",census.probeCount,census.enabled);
    for(int i=0;i<census.probeCount;++i){
        const MarkerProbe& probe=census.probes[i];
        if(i)fputc(',',f);
        fputs("{\"slot\":",f);
        if(probe.kind==markerProbeKindSlot)fprintf(f,"%d",probe.slot);else fputs("null",f);
        fputs(",\"kind\":",f);jsonString(f,markerProbeKindName(probe.kind));
        fputs(",\"category\":",f);jsonString(f,probe.category);
        fputs(",\"command\":",f);jsonString(f,probe.command);
        fprintf(f,",\"raw_tresult\":%d,\"enabled\":%s,\"modal_risk\":%s}",
                probe.rawState,probe.rawState==0?"true":(probe.rawState==1?"false":"null"),
                commandIsDenied(probe.category,probe.command)?"true":"false");
    }
    fputc(']',f);
    // The project-end probe: read here, never dispatched. `Locate Next Marker` with nothing ahead
    // of the cursor lands where `Goto End` lands, so a caller needs this number to read a locate.
    int endState=-1;
    const Result endResult=markerCommandState("Transport","Goto End",&endState);
    fprintf(f,",\"end_probe\":{\"category\":\"Transport\",\"command\":\"Goto End\","
              "\"raw_tresult\":%d,\"enabled\":%s,\"service_result\":%d,"
              "\"read_note\":\"state read only; this operation dispatches nothing, so the position "
              "Goto End would move to is NOT read here\"}",
            endState,endState==0?"true":"false",(int)endResult);
    fputs(",\"window_hint\":\"pass :w=<n> to resolve one census index and report what window is "
          "there\",",f);
    if(census.windowRequested){
        char identifier[1024]={0};unsigned long long scanMs=0;
        markerResolveWindow(identifier,sizeof(identifier),&scanMs);
        fprintf(f,"\"window\":{\"w\":%d,\"found\":%s,\"identifier\":",census.windowIndex,
                census.windowFound?"true":"false");
        jsonString(f,identifier);
        fprintf(f,",\"writable_controls_in_process\":%d,\"buttons_in_process\":%d,"
                  "\"windows_in_process\":%d,\"scan_ms\":%llu,"
                  "\"identity_test\":\"visible and same process, at that census index; NOT a title "
                  "match, because the titles are localised\","
                  "\"writable_rule\":\"class Edit, RichEdit* or an editable ComboBox; buttons count "
                  "in a separate index space (b)\","
                  "\"if_found\":\"pass this w to inspect_host_children:<w> to see every descendant "
                  "including custom classes, and to marker_rename for a text control\"}",
                census.windowWritable,census.windowButtons,census.windowsSeen,
                (unsigned long long)scanMs);
    }else{
        fputs("\"window\":null",f);
    }
    fputs(",\"next_step\":\"marker_locate:slot=<1..9> for one index, or marker_locate:sweep=1 for "
          "the bounded listing\",\"project_untouched_by_this_request\":true}",f);
}

// MUTATING. Send one probe's command and poll until the transport lands, then report where.
static void markerProbeLocate(MarkerProbe& probe,double baseline){
    const char* error=nullptr;
    int rawState=-1;
    probe.baselinePosition=baseline;
    probe.outcome=markerOutcomeDisabled;
    if(commandIsDenied(probe.category,probe.command)){probe.outcome=markerOutcomeModal;return;}
    const Result state=(Result)markerCommandState(probe.category,probe.command,&rawState);
    probe.rawState=rawState;
    if(state!=OK||rawState!=0)return;
    if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)){
        probe.outcome=markerOutcomeSlotBusy;return;
    }
    const int armed=armPendingDispatch(probe.category,probe.command,0,nullptr);
    if(armed==armDispatchSlotBusy){probe.outcome=markerOutcomeSlotBusy;return;}
    if(armed!=armDispatchOk){probe.outcome=markerOutcomeUnreadable;return;}
    const unsigned long long deadline=GetTickCount64()+markerSettleBudgetMs;
    double seen=baseline;
    bool firstRead=true,settled=false;
    for(;;){
        if(!markerPollPendingDispatch(deadline))break;
        double now=0;
        if(!markerTransportPosition(&now,&error)){probe.outcome=markerOutcomeUnreadable;return;}
        if(!firstRead&&fabs(now-seen)<=markerSettleTolerance){settled=true;break;}
        firstRead=false;
        seen=now;
        if(GetTickCount64()>=deadline)break;
        Sleep(markerSettlePollMs);
    }
    double landed=0;
    if(!markerTransportPosition(&landed,&error)){probe.outcome=markerOutcomeUnreadable;return;}
    probe.readBackOk=true;
    probe.position=landed;
    if(fabs(landed-baseline)>markerSettleTolerance)probe.outcome=markerOutcomeLanded;
    else probe.outcome=settled?markerOutcomeUnchanged:markerOutcomeUnreadable;
}

// MUTATING. The bounded listing: every marker POSITION this host exposes, one dispatch at a time,
// plus the project end. Its cost is stated rather than hidden -- the reply carries the dispatch
// count and the elapsed milliseconds, and the listing stops at the first slot whose command is not
// enabled.
//
// The bound on what it proves, said plainly: a slot probe reads the position the cursor is at AFTER
// the locate, so a slot that reports `unchanged_at_target` is one where the cursor was already at
// that position -- which is a real marker OR simply where the previous probe left it. The reply
// therefore lists those slots in `ambiguous_slots` and reports `distinct_nonzero_positions`, so a
// caller can see the difference between "nine markers" and "the cursor never moved".
static void markerSweep(FILE* f){
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    const unsigned long long started=GetTickCount64();
    for(int i=0;i<census.probeCount;++i)census.probes[i].outcome=markerOutcomeUnqueried;
    int batches=0,refusedBatches=0;
    bool batchLimitHit=false;
    for(int i=0;i<census.probeCount;++i){
        if(batches>=markerBatchCap){batchLimitHit=true;break;}
        MarkerProbe& probe=census.probes[i];
        if(probe.rawState!=0){probe.outcome=markerOutcomeDisabled;continue;}
        double baseline=0;const char* error=nullptr;
        if(!markerTransportPosition(&baseline,&error)){probe.outcome=markerOutcomeUnreadable;continue;}
        markerProbeLocate(probe,baseline);
        ++batches;
        if(probe.outcome==markerOutcomeSlotBusy)++refusedBatches;
    }
    bool endKnown=false;double endSeconds=0;
    int endState=-1;
    const Result endStateResult=(Result)markerCommandState("Transport","Goto End",&endState);
    if(!batchLimitHit&&endStateResult==OK&&endState==0&&!commandIsDenied("Transport","Goto End")&&
       batches<markerBatchCap){
        if(markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)&&
           armPendingDispatch("Transport","Goto End",0,nullptr)==armDispatchOk){
            ++batches;
            double baseline=0;const char* error=nullptr;
            if(markerTransportPosition(&baseline,&error)){
                const unsigned long long deadline=GetTickCount64()+markerSettleBudgetMs;
                double seen=baseline;bool firstRead=true;
                for(;;){
                    if(!markerPollPendingDispatch(deadline))break;
                    double now=0;
                    if(!markerTransportPosition(&now,&error))break;
                    if(!firstRead&&fabs(now-seen)<=markerSettleTolerance)break;
                    firstRead=false;seen=now;
                    if(GetTickCount64()>=deadline)break;
                    Sleep(markerSettlePollMs);
                }
                double landed=0;
                if(markerTransportPosition(&landed,&error)){endKnown=true;endSeconds=landed;}
            }
        }
    }
    int landed=0,unchanged=0,unreadable=0,disabled=0,ambiguous=0,distinct=0,distinctMeasured=0;
    double positions[markerProbeCap]={};
    for(int i=0;i<census.probeCount;++i){
        const MarkerProbe& probe=census.probes[i];
        if(probe.outcome==markerOutcomeLanded)++landed;
        else if(probe.outcome==markerOutcomeUnchanged)++unchanged;
        else if(probe.outcome==markerOutcomeUnreadable)++unreadable;
        else if(probe.outcome==markerOutcomeDisabled)++disabled;
        if(probe.kind!=markerProbeKindSlot||!probe.readBackOk)continue;
        ++distinctMeasured;
        if(probe.outcome==markerOutcomeUnchanged)++ambiguous;
        if(fabs(probe.position)<=markerSettleTolerance)continue;
        bool seenPosition=false;
        for(int j=0;j<distinct;++j)
            if(fabs(positions[j]-probe.position)<=markerSettleTolerance)seenPosition=true;
        if(!seenPosition&&distinct<markerProbeCap)positions[distinct++]=probe.position;
    }
    const unsigned long long elapsed=GetTickCount64()-started;
    fputs("\"ok\":true,\"read_only\":false,\"mutating\":true,"
          "\"coverage\":\"every marker POSITION this bridge can reach: the nine To Marker slots, "
          "Locate Next Marker and Locate Previous Marker\","
          "\"not_covered\":[\"marker NAMES (no reader exists; they live in the Markers window, "
          "which is a UI path)\",\"cycle marker contents (Recall Cycle Marker 1..9 and To Cycle "
          "Marker 1..9 are read-only recalls, not position reads)\",\"arranger chains, whose "
          "commands are disabled by name in the catalog\"],"
          "\"probe_outcome_legend\":{\"landed\":\"the cursor moved to this position\","
          "\"unchanged_at_target\":\"the cursor was already here; the slot may hold a marker or may "
          "simply be where the previous probe left the cursor\",\"disabled_or_absent\":\"the "
          "service answered 1 before any dispatch, so nothing was sent\","
          "\"dispatch_slot_busy\":\"another dispatch occupied the single slot\","
          "\"unreadable\":\"a transport position read failed, so the effect was not measured\"}",f);
    fprintf(f,",\"probe_count\":%d,\"landed\":%d,\"unchanged_at_target\":%d,\"unreadable\":%d,"
              "\"disabled_or_absent\":%d,\"ambiguous_slots\":%d,\"slots_measured\":%d,"
              "\"distinct_nonzero_positions\":%d,\"batches\":%d,\"refused_batches\":%d,"
              "\"batch_limit_hit\":%s,\"sweep_ms\":%llu,\"end_state_raw_tresult\":%d",
            census.probeCount,landed,unchanged,unreadable,disabled,ambiguous,distinctMeasured,
            distinct,batches,refusedBatches,batchLimitHit?"true":"false",
            (unsigned long long)elapsed,endState);
    fputs(",\"end_of_project_seconds\":",f);
    if(endKnown)fprintf(f,"%.17g",endSeconds);else fputs("null",f);
    fputs(",\"end_probe_note\":\"read by dispatching Transport|Goto End; a locate that landed on "
          "this exact value is indistinguishable from the no-marker clamp, and is reported as "
          "landed rather than as a reached marker\",\"probes\":[",f);
    for(int i=0;i<census.probeCount;++i){
        const MarkerProbe& probe=census.probes[i];
        if(i)fputc(',',f);
        fputs("{\"slot\":",f);
        if(probe.kind==markerProbeKindSlot)fprintf(f,"%d",probe.slot);else fputs("null",f);
        fputs(",\"kind\":",f);jsonString(f,markerProbeKindName(probe.kind));
        fputs(",\"command\":",f);jsonString(f,probe.command);
        fputs(",\"outcome\":",f);jsonString(f,markerOutcomeName(probe.outcome));
        fputs(",\"baseline_seconds\":",f);
        if(probe.baselineReadable)fprintf(f,"%.17g",probe.baselinePosition);else fputs("null",f);
        fputs(",\"position_seconds\":",f);
        if(probe.readBackOk)fprintf(f,"%.17g",probe.position);else fputs("null",f);
        fprintf(f,",\"enabled\":%s}",probe.rawState==0?"true":"false");
    }
    fputs("],\"cursor_left_at\":",f);
    double left=0;const char* error=nullptr;
    if(markerTransportPosition(&left,&error))fprintf(f,"%.17g",left);else fputs("null",f);
    fputs(",\"cursor_restore\":\"not_implemented_no_writer_proven\",\"project_saved\":false}",f);
}

// MUTATING. Locate Next/Previous Marker, or one To Marker slot, with the independent read.
static void markerLocate(FILE* f,const char* argument){
    markerFillSurface(nullptr);
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    if(argument&&strstr(argument,"sweep=1")){markerSweep(f);return;}
    const char* command=nullptr;
    int slot=0;
    if(!argument||!*argument){command="Locate Next Marker";}
    else if(!strcmp(argument,"next=1")){command="Locate Next Marker";}
    else if(!strcmp(argument,"prev=1")){command="Locate Previous Marker";}
    else if(!strncmp(argument,"slot=",5)){
        int parsed=0;
        if(sscanf_s(argument+5,"%d",&parsed)!=1||parsed<1||parsed>markerSlotCap){
            fprintf(f,"\"ok\":false,\"error\":\"marker_slot_out_of_range_expected_1_to_%d\","
                      "\"argument\":",markerSlotCap);
            jsonString(f,argument);
            fputs(",\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
            return;
        }
        slot=parsed;
        command=census.slotCommands[parsed-1];
    }else{
        fputs("\"ok\":false,\"error\":\"invalid_marker_locator\",\"argument\":",f);
        jsonString(f,argument);
        fputs(",\"accepted_forms\":[\"marker_locate\",\"marker_locate:next=1\","
              "\"marker_locate:prev=1\",\"marker_locate:slot=<1..9>\","
              "\"marker_locate:sweep=1\"],\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    MarkerProbe& probe=census.probes[markerProbeIndexForSlot(slot)];
    // The pre-flight, reported whatever it says. `commands_executed` stays false until the dispatch
    // is actually armed, so a caller cannot read a refusal as an attempt.
    const bool modal=commandIsDenied("Transport",command);
    int rawState=-1;
    Result state=(Result)0x80004005;
    if(!modal)state=(Result)markerCommandState("Transport",command,&rawState);
    const bool willDispatch=!modal&&state==OK&&rawState==0;
    fprintf(f,"\"ok\":%s,\"category\":\"Transport\",\"command\":",willDispatch?"true":"false");
    jsonString(f,command);
    fprintf(f,",\"slot\":%d,\"raw_state_before\":%d,\"commands_executed\":%s,\"wire_grammar\":"
              "\"percent_decoded_v1\",\"preflight\":\"query_command_state before dispatch; a "
              "disabled command is never queued\"",
            slot,rawState,willDispatch?"true":"false");
    if(modal){markerRefuseTail(f,"command_refused_as_modal_risk");return;}
    if(state!=OK){
        char message[128]={0};
        _snprintf_s(message,sizeof(message),_TRUNCATE,"preflight_state_read_failed_service_result_%d",
                    (int)state);
        markerRefuseTail(f,message);
        return;
    }
    if(rawState!=0){
        fputs(",\"error\":\"command_not_enabled\",\"dispatched\":false,"
              "\"raw_state_before_note\":\"the service answers 1 both for a registered-but-disabled "
              "command and for a name it does not know (measured: 27 of 27 Arranger commands and a "
              "deliberately impossible Marker command give the same answer)\","
              "\"how_to_disambiguate\":\"list_native_commands, 2090 entries\","
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    double baseline=0;const char* error=nullptr;
    if(!markerTransportPosition(&baseline,&error)){
        fputs(",\"error\":\"transport_position_unreadable\",\"reason\":",f);
        jsonString(f,error?error:"unreadable");
        fputs(",\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
        return;
    }
    probe.baselineReadable=true;
    markerProbeLocate(probe,baseline);
    const bool landed=probe.outcome==markerOutcomeLanded;
    const bool unchanged=probe.outcome==markerOutcomeUnchanged;
    fprintf(f,",\"dispatched\":true,\"verify\":{\"baseline_seconds\":%.17g,\"landed_seconds\":",
            baseline);
    if(probe.readBackOk)fprintf(f,"%.17g",probe.position);else fputs("null",f);
    fputs(",\"delta_seconds\":",f);
    if(probe.readBackOk)fprintf(f,"%.17g",probe.position-baseline);else fputs("null",f);
    fprintf(f,",\"read_back_ok\":%s,\"settled\":%s},\"outcome\":",
            probe.readBackOk?"true":"false",unchanged?"true":(landed?"true":"false"));
    jsonString(f,markerOutcomeName(probe.outcome));
    fputs(",\"dispatch_result_proves_nothing\":true,"
          "\"confirmation\":\"position read before and after the queued dispatch; the dispatch's "
          "own return value is not used\","
          "\"delta_zero_means\":\"either the command had no effect, or the cursor was already where "
          "it would put it -- the two are not separable from one position read, which is why "
          "marker_locate:sweep=1 reports the ambiguity per slot instead of guessing\","
          "\"project_saved\":false}",f);
}

// MUTATING. Insert a position marker, gated on the caller naming where the cursor actually is.
static void markerCreate(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_position_seconds");return;}
    int consumed=0;double requested=0;
    if(sscanf_s(argument,"%lf%n",&requested,&consumed)!=1||argument[consumed]!=0||
       !_finite(requested)||requested<0.0||requested>86400.0){
        controlError(f,"invalid_request_or_position_seconds_out_of_range");return;
    }
    markerFillSurface(nullptr);
    MarkerSurfaceCensus& census=markerSurfaceCensus;
    const char* command="Insert Marker";
    int rawState=-1;
    Result state=(Result)0x80004005;
    if(commandIsDenied("Marker",command)){
        fputs("\"ok\":false,\"error\":\"command_refused_as_modal_risk\",\"category\":\"Marker\","
              "\"command\":\"Insert Marker\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    state=(Result)markerCommandState("Marker",command,&rawState);
    fprintf(f,"\"ok\":false,\"category\":\"Marker\",\"command\":\"Insert Marker\","
              "\"raw_state_before\":%d",rawState);
    if(state!=OK){markerRefuseTail(f,"preflight_state_read_failed");return;}
    if(rawState!=0){
        fputs(",\"error\":\"command_not_enabled\",\"raw_state_before_note\":\"1 covers both "
              "disabled and absent; see inspect_markers\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    double baseline=0;const char* error=nullptr;
    if(!markerTransportPosition(&baseline,&error)){
        fputs(",\"error\":\"transport_position_unreadable\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    // THE GATE. This bridge has no proven writer for the transport position -- the pinned transport
    // exposes a getter (slot 8) and nothing that writes a position -- so a marker can only be
    // created where the user's cursor already is. Requiring the caller to have READ that position
    // first means an insert can never surprise the user about where it lands, and the same number
    // becomes the postcondition the new marker is checked against.
    if(fabs(baseline-requested)>markerSettleTolerance){
        fprintf(f,",\"ok\":false,\"error\":\"cursor_not_at_requested_position\","
                  "\"requested_seconds\":%.17g,\"cursor_seconds\":%.17g,\"dispatched\":false,"
                  "\"how_to_fix\":\"read transport_status and pass the position it reports; this "
                  "bridge cannot move the cursor, so the marker would otherwise land somewhere the "
                  "caller did not name\",\"project_untouched_by_this_request\":true}",
                requested,baseline);
        return;
    }
    double slotBefore[markerSlotCap]={};
    bool slotReadable[markerSlotCap]={};
    for(int i=0;i<markerSlotCap;++i){
        int raw=-1;
        if((Result)markerCommandState("Transport",census.slotCommands[i],&raw)==OK&&raw==0)
            slotReadable[i]=markerTransportPosition(&slotBefore[i],&error);
    }
    if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)){
        fputs(",\"error\":\"dispatch_slot_busy\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    wchar_t journalPath[1024];
    swprintf_s(journalPath,L"%lsmarker-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){markerRefuseTail(f,"journal_unavailable");return;}
    fprintf(journal,"{\"request\":%llu,\"phase\":\"before\",\"command\":\"Marker|Insert Marker\","
                    "\"requested_seconds\":%.17g,\"cursor_seconds\":%.17g}\n",
            requestId,requested,baseline);
    fflush(journal);_commit(_fileno(journal));
    const int armed=armPendingDispatch("Marker",command,requestId,nullptr);
    if(armed!=armDispatchOk){
        fclose(journal);
        // Resolved before the call: a `?:` squeezed inside a function's argument list reads as a
        // syntax error, which is how this line failed its first build.
        const char* refusal=armed==armDispatchSlotBusy?"\"error\":\"dispatch_slot_busy\""
                                                     :"\"error\":\"dispatch_arm_failed\"";
        fputs(refusal,f);
        fputs(",\"dispatched\":false,\"project_untouched_by_this_request\":true}",f);
        return;
    }
    const unsigned long long deadline=GetTickCount64()+markerSettleBudgetMs;
    double seen=baseline;bool firstRead=true;
    for(;;){
        if(!markerPollPendingDispatch(deadline))break;
        double now=0;
        if(!markerTransportPosition(&now,&error))break;
        if(!firstRead&&fabs(now-seen)<=markerSettleTolerance)break;
        firstRead=false;seen=now;
        if(GetTickCount64()>=deadline)break;
        Sleep(markerSettlePollMs);
    }
    // Which slot took it? Re-read every slot and keep the FIRST whose position differs from the
    // value read for it before the dispatch. Reading each slot leaves the cursor on it, which is
    // reported rather than concealed.
    int newSlot=0;
    double newPosition=0;
    for(int i=0;i<markerSlotCap;++i){
        int raw=-1;
        if((Result)markerCommandState("Transport",census.slotCommands[i],&raw)!=OK||raw!=0)continue;
        if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs))break;
        if(armPendingDispatch("Transport",census.slotCommands[i],0,nullptr)!=armDispatchOk)continue;
        if(!markerTransportPosition(&seen,&error))continue;
        const unsigned long long slotDeadline=GetTickCount64()+markerSettleBudgetMs;
        bool slotFirst=true;
        for(;;){
            if(!markerPollPendingDispatch(slotDeadline))break;
            double now=0;
            if(!markerTransportPosition(&now,&error))break;
            if(!slotFirst&&fabs(now-seen)<=markerSettleTolerance)break;
            slotFirst=false;seen=now;
            if(GetTickCount64()>=slotDeadline)break;
            Sleep(markerSettlePollMs);
        }
        double landed=0;
        if(!markerTransportPosition(&landed,&error))continue;
        if(!slotReadable[i]||fabs(landed-slotBefore[i])>markerSettleTolerance){
            newSlot=i+1;newPosition=landed;break;
        }
    }
    const bool created=newSlot>0&&fabs(newPosition-requested)<=markerSettleTolerance;
    fprintf(journal,"{\"request\":%llu,\"phase\":\"complete\",\"index\":%d,"
                    "\"position_seconds\":%.17g,\"created\":%s}\n",
            requestId,newSlot,newPosition,created?"true":"false");
    fflush(journal);_commit(_fileno(journal));fclose(journal);
    if(newSlot>0){
        MarkerProbe& probe=census.probes[newSlot-1];
        probe.readBackOk=true;
        probe.position=newPosition;
        probe.outcome=markerOutcomeLanded;
    }
    fprintf(f,",\"ok\":%s,\"dispatched\":true,\"requested_seconds\":%.17g,\"cursor_seconds\":%.17g,"
              "\"index\":%d,\"landed_seconds\":%.17g,\"position_matches_request\":%s,"
              "\"confirmation\":\"a To Marker slot moved to the requested position while it held a "
              "different one before the dispatch\","
              "\"marker_name\":null,"
              "\"marker_name_note\":\"Insert Marker creates an unnamed marker; the host's own naming "
              "command is Add and Edit, which opens a window and is not implemented here\","
              "\"removal\":\"NOT AVAILABLE: this bridge implements no marker removal, and a marker "
              "cannot be removed by dispatching Insert Marker a second time -- measured on the "
              "previous host instance, the second insert ADDED a marker\","
              "\"cubase_history_undo_verified\":false,"
              "\"undo_note\":\"the host's own Edit|Undo covers this, but this bridge did not call it "
              "and does not claim it\",\"project_saved\":false}",
            created?"true":"false",requested,baseline,newSlot,newPosition,
            fabs(newPosition-requested)<=markerSettleTolerance?"true":"false");
}

// MUTATING. Write a marker name through the host's own Markers-window text control.
//
// The route is the value-box route, not a native one: a text control the host itself reads from.
// It is gated on BOTH indices resolving against a fresh census, for the reason host_controls.inc
// states -- a stale `w`/`c` is the one failure that types into the wrong control. `old_name` is
// required and compared with the control's current text first, so a rename aimed at the wrong row
// is refused rather than performed.
static void markerRename(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_window_index");return;}
    const char* cursor=argument;
    int windowIndex=-1,controlIndex=-1,consumed=0;
    if(sscanf_s(cursor,"%d%n",&windowIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_window_index");return;
    }
    cursor+=consumed;
    if(*cursor!=':'){controlError(f,"missing_control_index");return;}
    ++cursor;
    if(sscanf_s(cursor,"%d%n",&controlIndex,&consumed)!=1||consumed<=0){
        controlError(f,"invalid_control_index");return;
    }
    cursor+=consumed;
    if(*cursor!=':'){controlError(f,"missing_old_name");return;}
    ++cursor;
    char expected[512]={0};
    if(sscanf_s(cursor,"%511[^:]%n",expected,(unsigned)sizeof(expected),&consumed)!=1){
        controlError(f,"missing_old_name");return;
    }
    cursor+=consumed;
    if(*cursor!=':'){controlError(f,"missing_new_name");return;}
    ++cursor;
    if(!*cursor){controlError(f,"missing_new_name");return;}
    if(windowIndex<0||controlIndex<0){controlError(f,"negative_index");return;}
    for(const char* p=cursor;*p;++p)
        if(*p==' '||*p=='\t'){
            controlError(f,"text_contains_whitespace_the_mailbox_cannot_carry");return;
        }
    char newName[512]={0};
    if(strlen(cursor)>=sizeof(newName)){controlError(f,"new_name_too_long");return;}
    memcpy(newName,cursor,strlen(cursor)+1);
    // The mailbox forces percent escapes on a name containing a space or a non-ASCII character, and
    // this operation carries three fields, so only the two text fields are decoded here.
    percentDecodeInPlace(expected);
    percentDecodeInPlace(newName);
    if(!*expected){controlError(f,"missing_old_name");return;}
    HostControlCensus saved=hostCensusState;
    hostControlCensusRun(nullptr,false,true);
    const HostControlCensus& census=hostCensusState;
    HWND window=nullptr,control=nullptr;
    if(windowIndex<hostControlWindowsReported)window=census.windowHandle[windowIndex];
    // `c` is a GLOBAL index into the retained writable-control array, so the control is the
    // controlIndex'th writable control whose window is `window` -- not writableControl[controlIndex],
    // which would be a different window's field.
    if(window){
        int seen=0;
        for(int i=0;i<census.writableStored;++i){
            if(census.writableWindow[i]!=window)continue;
            if(seen++==controlIndex){control=census.writableControl[i];break;}
        }
    }
    if(!window||!IsWindow(window)||!control||!IsWindow(control)){
        hostCensusState=saved;
        fprintf(f,"\"ok\":false,\"error\":\"marker_rename_control_not_resolved\",\"w\":%d,\"c\":%d,"
                  "\"windows_in_process\":%d,\"writable_retained\":%d,"
                  "\"how_to_fix\":\"open the Markers window in the host, then read its controls with "
                  "inspect_host_dialogs:detail=1 and inspect_host_children:<w>; the index is a "
                  "position in that listing and the window set can change\","
                  "\"dispatched\":false,\"project_untouched_by_this_request\":true}",
                windowIndex,controlIndex,census.windowIndex,census.writableStored);
        return;
    }
    if(!hostControlWritable(control)){
        hostCensusState=saved;
        controlError(f,"marker_rename_control_not_writable");
        return;
    }
    wchar_t current[hostControlTextCap]={0};
    hostControlText(control,current,hostControlTextCap);
    char currentUtf8[hostControlTextCap*4]={0};
    WideCharToMultiByte(CP_UTF8,0,current,-1,currentUtf8,sizeof(currentUtf8),nullptr,nullptr);
    wchar_t expectedWide[512]={0};
    MultiByteToWideChar(CP_UTF8,0,expected,-1,expectedWide,512);
    if(wcscmp(current,expectedWide)){
        hostCensusState=saved;
        fputs("\"ok\":false,\"error\":\"control_text_does_not_match_the_named_marker\","
              "\"old_name\":",f);
        jsonString(f,expected);
        fputs(",\"control_text\":",f);jsonString(f,currentUtf8);
        fputs(",\"dispatched\":false,\"why_this_matters\":\"a control index is a position in a "
              "census, not an identity; without this comparison the write could land on another "
              "marker's name field\",\"project_untouched_by_this_request\":true}",f);
        return;
    }
    wchar_t journalPath[1024];
    swprintf_s(journalPath,L"%lsmarker-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){hostCensusState=saved;controlError(f,"journal_unavailable");return;}
    fprintf(journal,"{\"request\":%llu,\"phase\":\"rename_before\",\"w\":%d,\"c\":%d}\n",
            requestId,windowIndex,controlIndex);
    fflush(journal);_commit(_fileno(journal));
    wchar_t wide[512]={0};
    MultiByteToWideChar(CP_UTF8,0,newName,-1,wide,512);
    const bool accepted=SetWindowTextW(control,wide)!=FALSE;
    SendMessageW(control,hostControlCommitReturn,0,0);
    wchar_t after[hostControlTextCap]={0};
    hostControlText(control,after,hostControlTextCap);
    char afterUtf8[hostControlTextCap*4]={0};
    WideCharToMultiByte(CP_UTF8,0,after,-1,afterUtf8,sizeof(afterUtf8),nullptr,nullptr);
    const bool landed=!wcscmp(after,wide);
    hostCensusState=saved;
    fprintf(journal,"{\"request\":%llu,\"phase\":\"rename_complete\",\"set_accepted\":%s,"
                    "\"text_landed\":%s,\"domain_effect_verified\":false}\n",
            requestId,accepted?"true":"false",landed?"true":"false");
    fflush(journal);_commit(_fileno(journal));fclose(journal);
    fprintf(f,"\"ok\":%s,\"category\":\"Marker\",\"command\":\"marker_rename\",\"w\":%d,\"c\":%d,"
              "\"set_window_text_accepted\":%s,\"text_landed\":%s,\"before_name\":",
            landed?"true":"false",windowIndex,controlIndex,accepted?"true":"false",
            landed?"true":"false");
    jsonString(f,currentUtf8);
    fputs(",\"after_name\":",f);jsonString(f,afterUtf8);
    fputs(",\"marker_identity_verified\":true,"
          "\"marker_identity_evidence\":\"the control's own text matched the named marker "
          "immediately before the write, so the field belonged to that marker\","
          "\"domain_effect_verified\":false,"
          "\"domain_effect_note\":\"a text readback proves the field holds the new string; it does "
          "not prove the host committed it to the project's marker model, because this bridge has no "
          "marker-name reader\",\"cubase_history_undo_verified\":false,"
          "\"how_to_confirm\":\"read the name back in the host's Markers window, or save and reopen; "
          "nothing here writes the project file\",\"project_saved\":false}",f);
}

// ===========================================================================
// CYCLE MARKERS. The half of this domain that `marker_locate` explicitly did not cover:
// `marker_locate:sweep=1` reports "cycle marker contents (Recall Cycle Marker 1..9 and To Cycle
// Marker 1..9 are read-only recalls, not position reads)" as NOT COVERED. They are position reads
// after all, and this section shows how -- with two readers that cross-check each other.
//
// THE TWO READERS, and why two rather than one:
//
//   Transport|To Cycle Marker N      moves the CURSOR to the start of cycle marker N. Navigation
//                                    only: no locator, no event, no project data.
//   Transport|Recall Cycle Marker N  loads cycle marker N INTO THE CYCLE LOCATORS. That is a
//                                    different effect, and it MOVES PROJECT STATE, because the
//                                    L/R locators are saved with the project. Measured as such and
//                                    reported as such rather than being called a read.
//
// Read the position after each and cycle marker N has a start (from the first) and a range (from the
// second). Where they overlap they must agree, so every reply carries
// `readers_agree` -- a one-reader answer would leave "the recall did nothing" and "the marker is at
// the cursor already" indistinguishable, which is the ambiguity class this file already documents
// once for `Locate Next Marker` versus `Goto End`.
//
// A cycle marker's NAME is still not readable, and that is unchanged: names live in the Markers
// window, which is a UI path. `marker_rename` is the only writer and it reads the field back.
//
// THE THIRD MECHANISM, measured and deliberately NOT used here: the host's own object model exposes
// the locator pair directly. A full walk of the `mTransport` root through `inspect_host_root`
// (objectCap=400, parameterCap=4000, both reported `capped: false`) returns 101 parameters on base
// object 90 / unique `F5F0C488ED56CF789D19A13FFBA8ABE3`, including `cycleLeftTime` (tag 4030),
// `cycleRightTime` (tag 4031), `cycleDuration` (tag 4051) and `time` (tag 4023), each with a
// normalized value AND a display string. That is a reader that moves nothing, and `host_object_send`
// with `{"command":"setparam"}` is a writer for it. It is not used from THIS handler because the
// vendor door is send-then-drain: the answer leaves through the host's idle loop, and this function
// runs on the host UI thread, so waiting here would deadlock the loop that produces the answer. The
// route is reported in every reply as `playhead_free_alternative` so a caller who cannot tolerate a
// moving playhead knows exactly which two operations to call instead.

// One navigation command, dispatched and settled, then read. A failed dispatch and a failed read are
// reported through `why` and are NOT collapsed into "no movement".
static bool markerNavigate(const char* category,const char* command,double* out,const char** why){
    *out=0;if(why)*why=nullptr;
    if(commandIsDenied(category,command)){if(why)*why="command_refused_by_the_deny_list";return false;}
    int rawState=-1;
    const Result state=markerCommandState(category,command,&rawState);
    if(state!=OK){if(why)*why="command_service_unavailable";return false;}
    if(rawState!=0){if(why)*why="command_not_enabled";return false;}
    if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)){
        if(why)*why="dispatch_slot_busy";return false;
    }
    if(armPendingDispatch(category,command,0,nullptr)!=armDispatchOk){
        if(why)*why="arm_failed";return false;
    }
    const unsigned long long deadline=GetTickCount64()+markerSettleBudgetMs;
    double seen=0;bool firstRead=true;
    for(;;){
        if(!markerPollPendingDispatch(deadline))break;
        double now=0;const char* error=nullptr;
        if(!markerTransportPosition(&now,&error)){if(why)*why="position_read_failed";return false;}
        if(!firstRead&&fabs(now-seen)<=markerSettleTolerance)break;
        firstRead=false;seen=now;
        if(GetTickCount64()>=deadline)break;
        Sleep(markerSettlePollMs);
    }
    const char* error=nullptr;
    if(!markerTransportPosition(out,&error)){if(why)*why="position_read_failed";return false;}
    return true;
}

// The locator pair, with each half's failure reason kept separate.
struct MarkerLocatorPair {
    bool leftOk;bool rightOk;double left;double right;
    const char* leftWhy;const char* rightWhy;
};
static void markerReadLocators(MarkerLocatorPair* pair){
    *pair=MarkerLocatorPair{};
    pair->leftOk=markerNavigate("Transport","To Left Locator",&pair->left,&pair->leftWhy);
    pair->rightOk=markerNavigate("Transport","To Right Locator",&pair->right,&pair->rightWhy);
}
static bool markerPairKnown(const MarkerLocatorPair& p){return p.leftOk&&p.rightOk;}
static bool markerPairsDiffer(const MarkerLocatorPair& a,const MarkerLocatorPair& b){
    if(!markerPairKnown(a)||!markerPairKnown(b))return false;
    return fabs(a.left-b.left)>markerSettleTolerance||fabs(a.right-b.right)>markerSettleTolerance;
}
static void markerEmitLocatorPair(FILE* f,const MarkerLocatorPair& p){
    // One statement per value. The `%s`-that-is-sometimes-`"null"`-and-sometimes-"" form emits a key
    // with no value and leans on the NEXT statement to supply it, which is a reply that parses only
    // if the following call runs.
    fputs("{\"left\":",f);
    if(p.leftOk)fprintf(f,"%.9f",p.left);else fputs("null",f);
    fputs(",\"right\":",f);
    if(p.rightOk)fprintf(f,"%.9f",p.right);else fputs("null",f);
    fputs(",\"width\":",f);
    if(markerPairKnown(p))fprintf(f,"%.9f",p.right-p.left);else fputs("null",f);
    fputs(",\"unreadable\":{",f);
    int emitted=0;
    if(!p.leftOk){fputs("\"left\":",f);jsonString(f,p.leftWhy?p.leftWhy:"not_probed");++emitted;}
    if(!p.rightOk){if(emitted)fputc(',',f);fputs("\"right\":",f);
                   jsonString(f,p.rightWhy?p.rightWhy:"not_probed");}
    fputs("}}",f);
}

// Every cycle-marker command this host has, with its bit. Kept in a table so `inspect_cycle_markers`
// and the tests read the same list rather than two copies that drift.
struct CycleMember {const char* group;const char* category;const char* command;};
static const CycleMember cycleMembers[]={
    {"create","Marker","Insert Cycle Marker"},
    {"create","Marker","Add Cycle Marker on Selected Track"},
    {"create","Marker","Add and Edit Cycle Marker"},
    {"create","Marker","Add and Edit Cycle Marker on Selected Track"},
    {"marker_track","Marker","Activate Marker Track"},
    {"locator","Transport","Set Left Locator"},
    {"locator","Transport","Set Right Locator"},
    {"locator","Transport","To Left Locator"},
    {"locator","Transport","To Right Locator"},
    {"locator","Transport","Locators to Selection"},
    {"locator","Transport","Exchange Locator Positions"},
    {"cycle","Transport","Cycle"},
    {"recall","Transport","Recall Cycle Marker 1"},
    {"recall","Transport","Recall Cycle Marker 2"},
    {"recall","Transport","Recall Cycle Marker 3"},
    {"recall","Transport","Recall Cycle Marker 4"},
    {"recall","Transport","Recall Cycle Marker 5"},
    {"recall","Transport","Recall Cycle Marker 6"},
    {"recall","Transport","Recall Cycle Marker 7"},
    {"recall","Transport","Recall Cycle Marker 8"},
    {"recall","Transport","Recall Cycle Marker 9"},
    {"recall","Transport","Recall Cycle Marker X"},
    {"to_marker","Transport","To Cycle Marker 1"},
    {"to_marker","Transport","To Cycle Marker 2"},
    {"to_marker","Transport","To Cycle Marker 3"},
    {"to_marker","Transport","To Cycle Marker 4"},
    {"to_marker","Transport","To Cycle Marker 5"},
    {"to_marker","Transport","To Cycle Marker 6"},
    {"to_marker","Transport","To Cycle Marker 7"},
    {"to_marker","Transport","To Cycle Marker 8"},
    {"to_marker","Transport","To Cycle Marker 9"},
    {"to_marker","Transport","To Cycle Marker X"},
    {"zoom","Zoom","Zoom Cycle Marker 1"},
    {"zoom","Zoom","Zoom Cycle Marker 9"},
};
static const int cycleMemberCount=(int)(sizeof(cycleMembers)/sizeof(cycleMembers[0]));

// READ ONLY. Dispatches NOTHING. Every cycle-marker member's bit, plus the two member families that
// decide what a bit of 1 means: a name in the catalogue that is disabled, and a name that is not a
// command at all. Measured on this host, both answer raw_tresult 1 -- so the client joins this
// against the catalogue and the reply says so instead of guessing.
static void inspectCycleMarkers(FILE* f){
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"operation\":\"inspect_cycle_markers\","
          "\"scope\":\"every command that creates, recalls or reads a CYCLE marker, with its "
          "enabled bit\","
          "\"state_kind\":\"command_enabled_bit_not_toggle_state\","
          "\"catalog_authority\":\"list_native_commands; a name absent there answers raw_tresult 1 "
          "byte-identically to a name that is present and disabled, so the bits below must be joined "
          "against the catalogue before either is called missing\","
          "\"position_unit\":\"seconds\","
          "\"position_readable\":",f);
    double position=0;const char* error=nullptr;
    const bool positionOk=markerTransportPosition(&position,&error);
    fputs(positionOk?"true":"false",f);
    if(positionOk)fprintf(f,",\"position_seconds\":%.9f",position);
    fputs(",\"members\":[",f);
    int enabled=0,disabled=0,other=0;
    for(int i=0;i<cycleMemberCount;++i){
        const CycleMember& member=cycleMembers[i];
        int rawState=-1;
        const Result state=markerCommandState(member.category,member.command,&rawState);
        const bool denied=commandIsDenied(member.category,member.command);
        if(i)fputc(',',f);
        fputs("{\"group\":",f);jsonString(f,member.group);
        fputs(",\"category\":",f);jsonString(f,member.category);
        fputs(",\"command\":",f);jsonString(f,member.command);
        fprintf(f,",\"raw_tresult\":%d,\"enabled\":",(int)rawState);
        if(state==OK&&(rawState==0||rawState==1))fputs(rawState==0?"true":"false",f);
        else fputs("null",f);
        fprintf(f,",\"deny_listed\":%s,\"dispatchable_now\":%s}",
                denied?"true":"false",(state==OK&&rawState==0&&!denied)?"true":"false");
        if(state!=OK)++other;else if(rawState==0)++enabled;else ++disabled;
    }
    fprintf(f,"],\"member_count\":%d,\"members_enabled\":%d,\"members_disabled\":%d,"
              "\"members_unknown\":%d,",cycleMemberCount,enabled,disabled,other);
    fputs("\"not_covered\":[\"cycle marker NAMES (they live in the Markers window; `marker_rename` "
          "is the only writer and it reads the field back)\",\"cycle marker COUNT (the nine slots "
          "are probed by `cycle_marker_locate`, which is the reader; there is no count "
          "parameter)\"],"
          "\"readers\":{\"start_of_marker_N\":\"cycle_marker_locate:<N> -> "
          "start_by_to_cycle_marker\",\"range_of_marker_N\":\"cycle_marker_locate:<N> -> "
          "range_by_recall\"},"
          "\"playhead_free_alternative\":{\"why\":\"reading a cycle marker through the command "
          "surface MOVES THE PLAYHEAD (and `Recall Cycle Marker N` moves the cycle LOCATORS, which "
          "are project state). The host's own object model exposes both without moving anything, and "
          "it is a different mechanism rather than a tuning of this one\","
          "\"read\":[\"inspect_host_root:mTransport:objectCap=400:parameterCap=4000\","
          "\"host_object_drain (repeat until a frame with status done)\"],"
          "\"write\":[\"host_object_send:{\\\"command\\\":\\\"setparam\\\",\\\"objectUnique\\\":"
          "\\\"F5F0C488ED56CF789D19A13FFBA8ABE3\\\",\\\"parameterTag\\\":4030,"
          "\\\"value\\\":<0..1>,\\\"keep\\\":1}\",\"host_object_drain\"],"
          "\"measured_parameters\":{\"cycleLeftTime\":4030,\"cycleRightTime\":4031,"
          "\"cycleDuration\":4051,\"time\":4023,\"markerWindow\":0},"
          "\"measured_caps\":\"objectsCapped false, parametersCapped false, 101 parameters on base "
          "object 90\","
          "\"not_used_here\":\"the vendor door is send-then-drain: the answer leaves through the "
          "host idle loop and this handler runs on the host UI thread, so waiting here would "
          "deadlock the loop that produces the answer\"},"
          "\"next\":\"cycle_marker_locate:<1..9> reads one marker with two independent readers; "
          "cycle_marker_create verifies an insert by a cursor-only sweep\"}",f);
}

// MUTATING. Read cycle marker N with TWO readers and report whether they agree.
static void cycleMarkerLocate(FILE* f,const char* argument){
    int slot=-1;
    if(!argument||sscanf_s(argument,"%d",&slot)!=1||slot<1||slot>markerSlotCap){
        fputs("\"ok\":false,\"error\":\"slot_out_of_range\",\"accepted\":\"1..9\",",f);
        fputs("\"why\":\"the host exposes Recall Cycle Marker and To Cycle Marker for 1..9 only; "
              "there is no cycle-marker-10 command in the catalogue, so a bound here is the host's "
              "bound and not a policy of this bridge\",\"dispatched\":false}",f);
        return;
    }
    const unsigned long long started=GetTickCount64();
    char recallCommand[32]={0},toCommand[32]={0};
    sprintf_s(recallCommand,sizeof(recallCommand),"Recall Cycle Marker %d",slot);
    sprintf_s(toCommand,sizeof(toCommand),"To Cycle Marker %d",slot);
    double cursorBefore=0;const char* cursorError=nullptr;
    const bool cursorOk=markerTransportPosition(&cursorBefore,&cursorError);
    MarkerLocatorPair before;markerReadLocators(&before);
    // Reader one: the CURSOR only. This is the non-destructive half.
    const char* toWhy=nullptr;
    double startByTo=0;const bool toOk=markerNavigate("Transport",toCommand,&startByTo,&toWhy);
    MarkerLocatorPair midRecall;markerReadLocators(&midRecall);
    // Reader two: the LOCATORS. Reported as a project-state change, not as a read.
    const char* recallWhy=nullptr;
    double startByRecall=0;const bool recallOk=markerNavigate("Transport",recallCommand,
                                                              &startByRecall,&recallWhy);
    MarkerLocatorPair after;markerReadLocators(&after);
    const bool locatorsMoved=markerPairsDiffer(before,after);
    const bool agree=(toOk&&markerPairKnown(after)&&
                      fabs(startByTo-after.left)<=markerSettleTolerance);
    double cursorAfter=0;const char* afterError=nullptr;
    const bool afterOk=markerTransportPosition(&cursorAfter,&afterError);
    fputs("\"ok\":true,\"operation\":\"cycle_marker_locate\",\"slot\":",f);
    fprintf(f,"%d,\"recall_command\":",slot);jsonString(f,recallCommand);
    fputs(",\"to_command\":",f);jsonString(f,toCommand);
    fprintf(f,",\"read_only\":false,\"mutating\":true,"
              "\"mutates\":\"the transport position; and the cycle LOCATORS when the recall lands on "
              "a marker whose range differs from the current one\","
              "\"project_data_changed\":%s,"
              "\"project_data_note\":\"the L/R cycle locators are saved with the project, so a recall "
              "that moves them is a project-state change. It is reported rather than undone: no "
              "arbitrary locator setter is reachable from here\",",
            locatorsMoved?"true":"false");
    fputs("\"start_by_to_cycle_marker\":",f);
    if(toOk)fprintf(f,"%.9f",startByTo);else fputs("null",f);
    fputs(",\"start_by_to_cycle_marker_unreadable\":",f);
    jsonString(f,toWhy?toWhy:"");
    fputs(",\"start_by_recall\":",f);
    if(recallOk)fprintf(f,"%.9f",startByRecall);else fputs("null",f);
    fputs(",\"start_by_recall_unreadable\":",f);
    jsonString(f,recallWhy?recallWhy:"");
    fputs(",\"range_by_recall\":",f);
    markerEmitLocatorPair(f,after);
    fputs(",\"locators_before\":",f);
    markerEmitLocatorPair(f,before);
    fputs(",\"locators_after_the_cursor_reader\":",f);
    markerEmitLocatorPair(f,midRecall);
    fprintf(f,",\"locators_moved_by_the_recall\":%s,\"readers_agree\":%s,"
              "\"verified\":%s,\"verification\":\"%s\"",
            locatorsMoved?"true":"false",agree?"true":"false",
            (toOk||recallOk)?"true":"false",
            agree?"both_readers_agree_on_the_marker_start"
                 :(locatorsMoved?"recall_moved_the_locators_but_the_cursor_reader_disagrees"
                                 :"no_effect_observed_the_marker_may_be_absent_or_already_at_these_"
                                   "locators"));
    fputs(",\"cursor_before\":",f);
    if(cursorOk)fprintf(f,"%.9f",cursorBefore);else fputs("null",f);
    fputs(",\"cursor_after\":",f);
    if(afterOk)fprintf(f,"%.9f",cursorAfter);else fputs("null",f);
    fprintf(f,",\"elapsed_ms\":%llu,"
              "\"restore_hint\":\"dispatch Transport|To Cycle Marker %d to leave the cursor at the "
              "marker start without touching the locators; the locators themselves cannot be "
              "restored to a former value from here\","
              "\"native_undo_verified\":false,"
              "\"undo_kind\":\"none_navigation_and_locator_recall_create_no_project_history_entry_"
              "measured_by_the_Edit|Redo_bit_in_the_live_evidence\","
              "\"project_saved\":false}",
            (unsigned long long)(GetTickCount64()-started),slot);
}

// MUTATING. `Marker|Insert Cycle Marker`, gated on the caller naming the locator pair it expects --
// the same discipline `marker_create` applies to the cursor, and for the same reason: the host
// inserts at the locators, so an insert without a stated expectation cannot be attributed.
//
// The verification is a before/after sweep of `To Cycle Marker N`, which moves ONLY the cursor.
// `Recall Cycle Marker N` would also work and would be wrong here: the verification must not rewrite
// the project state it is verifying.
static const int cycleSweepSlots=markerSlotCap;
static void cycleSweepStarts(FILE* f,double* positions,bool* ok,int* found){
    *found=0;
    for(int slot=1;slot<=cycleSweepSlots;++slot){
        char command[32]={0};
        sprintf_s(command,sizeof(command),"To Cycle Marker %d",slot);
        const char* why=nullptr;
        double position=0;
        ok[slot-1]=markerNavigate("Transport",command,&position,&why);
        positions[slot-1]=ok[slot-1]?position:0;
        if(ok[slot-1])++*found;
    }
    (void)f;
}
static int cycleSlotsAt(const double* positions,const bool* ok,double target,char* slots,size_t size){
    slots[0]=0;
    int count=0;
    for(int slot=1;slot<=cycleSweepSlots;++slot){
        if(!ok[slot-1])continue;
        if(fabs(positions[slot-1]-target)>markerSettleTolerance)continue;
        char one[16]={0};
        sprintf_s(one,sizeof(one),"%s%d",count?",":"",slot);
        strncat_s(slots,size,one,_TRUNCATE);
        ++count;
    }
    return count;
}
static void cycleMarkerCreate(FILE* f,const char* argument){
    double left=0,right=0;
    if(!argument||sscanf_s(argument,"%lf:%lf",&left,&right)!=2||left<0||right<0||
       right<left||right>86400.0){
        fputs("\"ok\":false,\"error\":\"expected_left_and_right_seconds\","
              "\"accepted\":\"cycle_marker_create:<left_seconds>:<right_seconds> with 0 <= left <= "
              "right <= 86400\",\"why\":\"the host inserts a cycle marker at the CYCLE LOCATORS, so "
              "the caller must state the pair it believes is there; without that the insert cannot "
              "be attributed to anything\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    const unsigned long long started=GetTickCount64();
    double cursorBefore=0;const char* cursorError=nullptr;
    const bool cursorOk=markerTransportPosition(&cursorBefore,&cursorError);
    MarkerLocatorPair pair;markerReadLocators(&pair);
    if(!markerPairKnown(pair)){
        fputs("\"ok\":false,\"error\":\"locator_pair_unreadable\",",f);
        fputs("\"locators\":",f);
        markerEmitLocatorPair(f,pair);
        fputs(",\"why\":\"without both locators neither the gate nor the verification can run, and "
              "dispatching anyway is how an unattributable insert happens\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    if(fabs(pair.left-left)>markerSettleTolerance||fabs(pair.right-right)>markerSettleTolerance){
        fputs("\"ok\":false,\"error\":\"locator_pair_does_not_match\",\"stated_left\":",f);
        fprintf(f,"%.9f,",left);
        fputs("\"stated_right\":",f);
        fprintf(f,"%.9f,",right);
        fputs("\"measured_locators\":",f);
        markerEmitLocatorPair(f,pair);
        fputs(",\"why\":\"the host inserts at the locators, so the stated pair must be the measured "
              "pair; refusing here is what makes the post-insert verification mean something\","
              "\"dispatched\":false,\"project_untouched_by_this_request\":true,"
              "\"how_to_set_the_locators\":\"Transport|Set Left Locator and Transport|Set Right "
              "Locator put a locator at the CURSOR; Transport|Locators to Selection takes both from "
              "the current selection range, which inspect_selection_range reads\"}",f);
        return;
    }
    double beforePositions[markerSlotCap]={};
    bool beforeOk[markerSlotCap]={};
    int beforeFound=0;
    cycleSweepStarts(f,beforePositions,beforeOk,&beforeFound);
    char beforeSlots[64]={0};
    const int beforeAt=cycleSlotsAt(beforePositions,beforeOk,left,beforeSlots,sizeof(beforeSlots));

    int rawBefore=0;
    const Result state=markerCommandState("Marker","Insert Cycle Marker",&rawBefore);
    if(state!=OK||rawBefore!=0){
        fputs("\"ok\":false,\"error\":\"insert_cycle_marker_not_enabled\",\"raw_state_before\":",f);
        fprintf(f,"%d,",rawBefore);
        fputs("\"state_checked_before_dispatch\":true,\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true,"
              "\"why\":\"the host answered 1 for Marker|Insert Cycle Marker; nothing was sent. Note "
              "that raw_tresult 1 is also what a name that is NOT a command answers, so this reads "
              "as NOT REACHABLE NOW rather than as DOES NOT EXIST\"}",f);
        return;
    }
    if(commandIsDenied("Marker","Insert Cycle Marker")){
        fputs("\"ok\":false,\"error\":\"command_refused_by_the_deny_list\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)){
        fputs("\"ok\":false,\"error\":\"another_dispatch_is_pending\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    if(armPendingDispatch("Marker","Insert Cycle Marker",0,nullptr)!=armDispatchOk){
        fputs("\"ok\":false,\"error\":\"arm_failed\",\"dispatched\":false,"
              "\"project_untouched_by_this_request\":true}",f);
        return;
    }
    if(!markerPollPendingDispatch(GetTickCount64()+markerSettleBudgetMs)){
        fputs("\"ok\":false,\"error\":\"dispatch_still_in_flight\",\"dispatched\":true,"
              "\"settled\":false,\"verified\":false,"
              "\"recheck_with\":\"cycle_marker_locate:<1..9>\"}",f);
        return;
    }
    Sleep(markerSettlePollMs);
    double afterPositions[markerSlotCap]={};
    bool afterOk[markerSlotCap]={};
    int afterFound=0;
    cycleSweepStarts(f,afterPositions,afterOk,&afterFound);
    char afterSlots[64]={0};
    const int afterAt=cycleSlotsAt(afterPositions,afterOk,left,afterSlots,sizeof(afterSlots));
    int newSlots[markerSlotCap]={};
    int newCount=0;
    for(int slot=1;slot<=cycleSweepSlots;++slot){
        const bool wasThere=beforeOk[slot-1]&&fabs(beforePositions[slot-1]-left)<=markerSettleTolerance;
        const bool isThere=afterOk[slot-1]&&fabs(afterPositions[slot-1]-left)<=markerSettleTolerance;
        if(isThere&&!wasThere&&newCount<markerSlotCap)newSlots[newCount++]=slot;
    }
    fputs("\"ok\":true,\"operation\":\"cycle_marker_create\",\"category\":\"Marker\","
          "\"command\":\"Insert Cycle Marker\","
          "\"gate\":\"the caller must state the locator pair the host will insert at, and it must "
          "equal the measured pair\","
          "\"position_unit\":\"seconds\",\"stated_left\":",f);
    fprintf(f,"%.9f,\"stated_right\":%.9f,",left,right);
    fputs("\"measured_locators\":",f);
    markerEmitLocatorPair(f,pair);
    fprintf(f,",\"raw_state_before\":%d,\"dispatched\":true,\"settled\":true,"
              "\"verification_reader\":\"To Cycle Marker N (cursor only)\","
              "\"slots_present_before\":%d,\"slots_present_after\":%d,"
              "\"slots_at_the_stated_left_before\":%d,\"slots_at_the_stated_left_after\":%d,"
              "\"slots_at_the_stated_left_before_list\":",
            rawBefore,beforeFound,afterFound,beforeAt,afterAt);
    jsonString(f,beforeSlots);
    fputs(",\"slots_at_the_stated_left_after_list\":",f);
    jsonString(f,afterSlots);
    fputs(",\"new_slots_at_the_stated_left\":[",f);
    for(int i=0;i<newCount;++i)fprintf(f,"%s%d",i?",":"",newSlots[i]);
    fprintf(f,"],\"new_slot_count\":%d,\"verified\":%s,\"verification\":\"%s\"",
            newCount,newCount>0?"true":"false",
            newCount>0?"a_slot_that_was_not_at_this_position_now_is"
                      :"no_new_slot_observed_at_the_stated_position");
    fputs(",\"removal\":\"this operation does NOT remove anything and does NOT dispatch Edit|Undo. "
          "Edit|Undo is PROJECT-GLOBAL: on an unsaved project it also reverts edits this bridge did "
          "not make, which is measured and recorded in task-p-marker-arranger-findings.md 4. Removal "
          "is therefore left to the caller\","
          "\"undo_semantics\":\"candidate: the insert is an edit command, so it should be on the "
          "project undo stack; the stack was NOT walked to prove it (see the evidence file for the "
          "Edit|Redo registration reading that is available without walking it)\","
          "\"project_saved\":false,",f);
    if(cursorOk)fprintf(f,"\"cursor_entered_at\":%.9f,",cursorBefore);
    fprintf(f,"\"elapsed_ms\":%llu}",(unsigned long long)(GetTickCount64()-started));
}

// READ ONLY. Every Arranger command's bit. The point is not the list -- it is the NEGATIVE CONTROL,
// carried in the same reply: a name that is not a command at all answers raw_tresult 1 exactly like
// a name that is present and disabled, so a bit of 1 can never argue "this surface does not exist".
// `Arranger|Flatten` is in the negative-control slot because the brief for this domain asks about
// flattening an Arranger chain and it is NOT a command in the host's 2115-entry catalogue at all.
struct ArrangerMember {const char* group;const char* command;};
static const ArrangerMember arrangerMembers[]={
    {"chain_step","Previous Chain Step"},
    {"chain_step","Next Chain Step"},
    {"chain_step","First Chain Step"},
    {"chain_step","Last Chain Step"},
    {"repeat","First Repeat"},
    {"repeat","Last Repeat"},
    {"activate","Activate"},
    {"trigger","Trigger Arranger Event 1"},
    {"trigger","Trigger Arranger Event 2"},
    {"trigger","Trigger Arranger Event 3"},
    {"trigger","Trigger Arranger Event 4"},
    {"trigger","Trigger Arranger Event 5"},
    {"trigger","Trigger Arranger Event 6"},
    {"trigger","Trigger Arranger Event 7"},
    {"trigger","Trigger Arranger Event 8"},
    {"trigger","Trigger Arranger Event 9"},
    {"trigger","Trigger Arranger Event 10"},
    {"trigger","Trigger Arranger Event 11"},
    {"trigger","Trigger Arranger Event 12"},
    {"trigger","Trigger Arranger Event 13"},
    {"trigger","Trigger Arranger Event 14"},
    {"trigger","Trigger Arranger Event 15"},
    {"trigger","Trigger Arranger Event 16"},
    {"trigger","Trigger Arranger Event 17"},
    {"trigger","Trigger Arranger Event 18"},
    {"trigger","Trigger Arranger Event 19"},
    {"trigger","Trigger Arranger Event 20"},
};
static const int arrangerMemberCount=(int)(sizeof(arrangerMembers)/sizeof(arrangerMembers[0]));

static void arrangerCensus(FILE* f){
    const unsigned long long started=GetTickCount64();
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"operation\":\"arranger_census\","
          "\"scope\":\"every Arranger command the host registers, plus the two members that decide "
          "what a bit of 1 means\","
          "\"state_kind\":\"command_enabled_bit_not_toggle_state\","
          "\"catalog_authority\":\"list_native_commands; join these bits against it before calling "
          "anything missing, because an ABSENT name and a DISABLED name answer byte-identically\","
          "\"members\":[",f);
    int enabled=0,disabled=0,other=0;
    for(int i=0;i<arrangerMemberCount;++i){
        int rawState=-1;
        const Result state=markerCommandState("Arranger",arrangerMembers[i].command,&rawState);
        const bool denied=commandIsDenied("Arranger",arrangerMembers[i].command);
        if(i)fputc(',',f);
        fputs("{\"group\":",f);jsonString(f,arrangerMembers[i].group);
        fputs(",\"category\":\"Arranger\",\"command\":",f);
        jsonString(f,arrangerMembers[i].command);
        fprintf(f,",\"raw_tresult\":%d,\"enabled\":",(int)rawState);
        if(state==OK&&(rawState==0||rawState==1))fputs(rawState==0?"true":"false",f);
        else fputs("null",f);
        fprintf(f,",\"deny_listed\":%s,\"dispatchable_now\":%s}",
                denied?"true":"false",(state==OK&&rawState==0&&!denied)?"true":"false");
        if(state!=OK)++other;else if(rawState==0)++enabled;else ++disabled;
    }
    fprintf(f,"],\"member_count\":%d,\"members_enabled\":%d,\"members_disabled\":%d,"
              "\"members_unknown\":%d,",arrangerMemberCount,enabled,disabled,other);
    // The three control reads, each with the question it settles.
    struct Control {const char* category;const char* command;const char* settles;};
    static const Control controls[]={
        {"Arranger","Flatten","whether a FLATTEN command exists at all: the brief for this domain "
         "names flattening an Arranger chain, and this is the read that answers it"},
        {"Arranger","THIS COMMAND DOES NOT EXIST","the negative control: a name that is not a command "
         "must answer exactly like a disabled one, or the bits above could argue absence"},
        {"AddTrack","Arranger","whether an Arranger TRACK can be created, which is the precondition "
         "for every command above: an Arranger command with no Arranger track has nothing to act on"},
    };
    fputs("\"controls\":[",f);
    for(int i=0;i<(int)(sizeof(controls)/sizeof(controls[0]));++i){
        int rawState=-1;
        const Result state=markerCommandState(controls[i].category,controls[i].command,&rawState);
        if(i)fputc(',',f);
        fputs("{\"category\":",f);jsonString(f,controls[i].category);
        fputs(",\"command\":",f);jsonString(f,controls[i].command);
        fprintf(f,",\"raw_tresult\":%d,\"enabled\":",(int)rawState);
        if(state==OK&&(rawState==0||rawState==1))fputs(rawState==0?"true":"false",f);
        else fputs("null",f);
        fputs(",\"deny_listed\":",f);
        fputs(commandIsDenied(controls[i].category,controls[i].command)?"true":"false",f);
        fputs(",\"settles\":",f);jsonString(f,controls[i].settles);
        fputc('}',f);
    }
    fputs("],"
          "\"structure_change_policy\":\"the members above that change PROJECT STRUCTURE are "
          "`AddTrack|Arranger` (creates a track) and the creation of Arranger parts/chains through "
          "the Arranger track's own UI. NONE of them is exposed as an operation by this bridge, and "
          "`AddTrack|Arranger` is named in the deny list, so `dispatch_command` cannot reach it "
          "either. That is a refusal by name with a reason, not an omission\","
          "\"not_covered\":[\"Arranger part and chain objects: no reader exists, so creating or "
          "removing one could not be confirmed and would be exactly the unverifiable mutation the "
          "deny list exists to prevent\",\"chain playback and the 20 trigger slots are runtime "
          "actions with no project-state readback available from here\"],"
          "\"vendor_door_note\":\"the host's own object model was not found to expose an Arranger "
          "root: MR_HostAccess declares six roots (mTrackSelection, mMixConsole, mControlRoom, "
          "mTransport, mMouseCursor, mFocusedQuickControls) and no Arranger root is among them, so "
          "the playhead-free route that works for cycle locators does NOT exist for Arranger "
          "parts\",",f);
    fprintf(f,"\"elapsed_ms\":%llu}",(unsigned long long)(GetTickCount64()-started));
}
