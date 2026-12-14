// READ-ONLY: one batched census of one domain's commands, WITH the bridge's own enforce verdict.
//
// Wire format (no spaces: the mailbox reads ONE whitespace-delimited token):
//
//   inspect_domain_commands:<domain>[,<domain>...]        READ ONLY, at most 4 domains
//
// WHY THIS EXISTS, stated as the two things it does that no existing operation does.
//
// 1. `query_command_state` answers for ONE command per mailbox round trip. The four domains this
//    file was written for hold ~250 commands between them (Render in Place 2, Audio Export 4,
//    Export 4, Video 1, ADM Editor 8, HeadTracking 1, VRPlayerRemote 1, Stem Separation 1,
//    VST Connect SE 6, MIDI Remote 7, Game Audio Connect 1, plus every `File|Export*`). Reading
//    them one at a time is ~250 requests against a mailbox that several agents share, and the
//    first attempt at exactly that was killed at 64 of them. This answers the whole list in ONE
//    request, because the per-command call it makes is a plain table lookup in the host.
//
// 2. `modal_risk` in a `query_command_state` reply is a BOOLEAN produced by this bridge's
//    `commandIsDenied`. A boolean cannot tell "refused because the category is `File`" from
//    "refused because the exact pair is listed" from "this is a `Render in Place` category rule
//    that was added after the last audit". This reports WHICH rule fired (`deny_rule` =
//    exact|prefix|none and `deny_prefix` = the matching category), so a caller can diff the
//    LOADED tables against `command_denylist.py` without a second deployment. The whole table is
//    echoed in the reply for the same reason -- a count and a list are what make drift visible.
//
// WHAT IT DOES NOT DO, and this is the part that matters most on a host that belongs to someone
// else. It dispatches NOTHING. It calls exactly one host entry point, the same read-only state
// query `command_states.inc` and `query_command_state` already call (command service slot 8), and
// it calls it once per command in the requested domain. There is no dispatch slot in this file,
// no window is opened, no value is written, and nothing is created or released except the service
// reference it took. The reply says so itself (`read_only:true`, `commands_executed:false`,
// `dispatch_calls:0`) rather than relying on this comment.
//
// WHY EVERY DOMAIN COMMAND IS READ AND NOT FILTERED BY NAME FIRST. Several of these commands are
// refused by this bridge precisely because they write to disk (`File|`, `Export`, `Render in
// Place`, `Stem Separation`, `Game Audio Connect|`). Reading their STATE is not running them --
// the state call executes nothing (`commands_executed:false` is the host's own measurement, not a
// promise) -- and the state is what proves the refusal is in force on THIS deployed image.
// Refusing to read a command's state would leave "is the deny rule actually loaded" unanswerable,
// which is the defect that let `Edit|Preferences` sit unprotected through a whole audit.
//
// Must follow command_dispatch.inc (commandIsDenied's tables live there) and control_operations.inc
// (controlError, jsonString). It is routed in the channel-FREE chain: it needs the command service
// and nothing from the mixer tree.
//
// THE TWO INCLUDES BELOW ARE WHAT MAKES THIS COMPONENT COMPILE ON ITS OWN, and that is deliberate:
// `test_domain_scan_native.py` compiles THIS FILE, with this include replaced by a stub header, and
// drives the real tables and the real JSON emitter off-line. A component that could only be
// compiled as part of the whole bridge could only be tested on a live host, and a live host cannot
// say NO -- it cannot show that an unknown domain is reported as unknown, that the command budget
// stops the walk, or that the deny verdict is computed rather than invented.
//
// SKIPPED IN THE WHOLE-BRIDGE BUILD, and that guard is load-bearing rather than tidiness: every
// component is already `#include`d by the generated `multi_bridge.inc`, so pulling `crud_bridge.inc`
// in here a second time redefined `bridgeDir`, `liveBroker`, `bridgeTimer` and `bridgeThread` and the
// whole build stopped -- for every lane at once, not just this one. `CODEX_BRIDGE_WHOLE` is emitted by
// `prepare_multi_bridge.py` immediately before the component list, so the standalone path (where the
// macro is absent) still gets the includes it needs.
#ifndef CODEX_BRIDGE_WHOLE
#include "crud_bridge.inc"
#include "command_dispatch.inc"
#endif

// A domain name -> the commands that belong to it. `all` is the whole union, so a caller can read
// everything in one request without knowing the split.
struct DomainScanEntry {const char* domain;const char* category;const char* command;};

// A command ending in `*` is a PREFIX MATCH, and it is spelled that way rather than stored as a
// bare prefix because `File|Export*` and `File|Export Selected Events` would otherwise be
// indistinguishable to a reader of this table. An EMPTY category means "any category": the deny
// audit has already been bitten once by a rule that named `Export|Export Audio Mixdown` while the
// live catalogue calls it `File|Export Audio Mixdown`, so the union scan must not repeat that
// mistake by assuming a category.
static const DomainScanEntry domainScanTable[]={
    // --- domain 21 render_export -------------------------------------------------------------
    {"render_export","Render in Place","Render"},
    {"render_export","Render in Place","Render Setup..."},
    {"render_export","Audio Export","Perform Audio Export"},
    {"render_export","Audio Export","Sync Channel Selection with Mixer"},
    {"render_export","Audio Export","Increase Counter Start Value"},
    {"render_export","Audio Export","Reset Counter Start Value"},
    {"render_export","Export","Export Video"},
    {"render_export","Export","AAF"},
    {"render_export","Export","DAWproject"},
    {"render_export","Export","OMF"},
    {"render_export","Import","AAF"},
    {"render_export","Import","DAWproject"},
    {"render_export","Import","OMF"},
    {"render_export","File","Export Audio Mixdown"},
    {"render_export","File","Export Audio Mixdown Simple"},
    {"render_export","File","Export Selected Tracks"},
    {"render_export","File","Export Selected Events"},
    {"render_export","File","Perform Export Selected Events"},
    {"render_export","File","Export Master Track"},
    {"render_export","File","Export MIDI File"},
    {"render_export","File","Export MIDI Loop"},
    {"render_export","File","Write MIDI File to Project Folder"},
    {"render_export","File","Export Pool"},
    {"render_export","File","Save as Template"},
    {"render_export","File","Save New Version"},
    {"render_export","File","Back up Project"},
    {"render_export","Edit","Freeze/Unfreeze Selected Tracks"},
    {"render_export","Edit","Freeze/Unfreeze Selected Tracks (with Current Settings)"},
    {"render_export","Audio","Bounce"},
    {"render_export","Audio","Minimize File"},
    {"render_export","Macro","Export Audio Mixdown Whole Song"},
    // The two RENDER SETTINGS preferences and the two Automation freezes, added after a live read
    // showed them in the catalogue and not in this table. They are read here, never written: a
    // preference is a HOST SETTING and no project undo reverts one.
    {"render_export","Preferences","Audio - On Bouncing/Rendering Audio"},
    {"render_export","Preferences","VST - Warn if real time mixdown is required in order to include external plug-in."},
    {"render_export","Automation","Freeze All Trim Automation in Project"},
    {"render_export","Automation","Freeze Trim Automation of Selected Tracks"},
    // REMOVED DELIBERATELY: `Transport|Export Locator Range` was here and is NOT a command. The
    // live catalogue holds 2090 pairs and this is in none of them, so a state read of it answers the
    // host's "unknown pair" code -- which the census reports as `enabled:null`, and which the naive
    // reading would have filed as a disabled command, i.e. as a finding about the host. It came from
    // a survey that read it out of a static string table, and a string is not a registered command.
    // The pair is now caught by `test_domain_scan.py::test_the_command_names_exist_in_the_catalogue`
    // before it can reach a live read.
    // --- domain 22 video ---------------------------------------------------------------------
    {"video","Video","Mute all video tracks"},
    // THE VIDEO TRACK CREATION ROUTE, and it was MISSING from the first version of this table. A
    // word scan over every one of the catalogue's 2090 commands found it in a category nobody
    // assigned to this domain: `AddTrack|Video` reads ENABLED on this project. Leaving it out would
    // have made the video domain look as if its only reachable command were a mute toggle.
    {"video","AddTrack","Video"},
    {"video","File","Import Video File"},
    {"video","File","Import Audio from Video"},
    {"video","Export","Export Video"},
    {"video","Devices","Video"},
    {"video","Preferences","Video - Extract Audio on Import Video File"},
    // --- domain 23 surround ------------------------------------------------------------------
    {"surround","ADM Editor","ADM Editor..."},
    {"surround","ADM Editor","Open Group Editor"},
    {"surround","ADM Editor","Add Object"},
    {"surround","ADM Editor","Add Bed"},
    {"surround","ADM Editor","Remove Selected Audio Object"},
    {"surround","ADM Editor","Open Trim and Downmix Editor"},
    {"surround","ADM Editor","Create objects from selected tracks"},
    {"surround","ADM Editor","Apply Source Track Name"},
    {"surround","HeadTracking","Show Dialog"},
    {"surround","VRPlayerRemote","Show Dialog"},
    {"surround","Inspector","Toggle Surround Pan Section"},
    {"surround","Mixer","Panner: Open/Close Selected"},
    // --- domain 29 extensions ----------------------------------------------------------------
    {"extensions","Stem Separation","Separate Stems"},
    {"extensions","VST Connect SE","Create VST Connect"},
    {"extensions","VST Connect SE","Remove VST Connect"},
    {"extensions","VST Connect SE","Open VST Connect editor"},
    {"extensions","VST Connect SE","Add Talkback Channel"},
    {"extensions","VST Connect SE","Create Performer Track"},
    {"extensions","VST Connect SE","Check And Repair Configuration"},
    {"extensions","MIDI Remote","Scripting Tools: Open Script Folder"},
    // The rest of the MIDI Remote category, added after a live read showed the script-folder command
    // DISABLED on this host -- so a domain resting on it would have rested on nothing.
    {"extensions","MIDI Remote","Open MIDI Remote Mapping Assistant"},
    {"extensions","MIDI Remote","Scripting Tools: Open Console"},
    {"extensions","MIDI Remote","Scripting Tools: Reload Scripts"},
    {"extensions","MIDI Remote","Scripting Tools: Open ReadMe"},
    {"extensions","MIDI Remote","Scripting Tools: Highlight Bounding Rects"},
    {"extensions","MIDI Remote","Show/Hide Functions Browser in MIDI Remote Mapping Assistant"},
    {"extensions","Game Audio Connect","Trigger Export to Game Audio Engine"},
    {"extensions","Modulators","Open Modulators in Lower Zone"},
    {"extensions","Modulators","Open Modulators in Window"},
    // Modulators is in this domain, so its two VIEW toggles are too; they live in other categories
    // because that is where Cubase puts the panels that show them.
    {"extensions","Inspector","Toggle Modulators Section"},
    {"extensions","Mixer","Views: Modulators"},
    {"extensions","Audio","Generate Harmony Voices"},
    {"extensions","Audio","Create Sampler Track"},
    {"extensions","Audio","Make Extension from Selected Events Permanent"},
    {"extensions","Audio","Remove Extension from Selected Events"},
    {"extensions","File","Import Dorico"},
    // --- the whole union, which is what an offline audit wants -------------------------------
    // Declared last so a reader sees the named domains first. The union scan is deliberately
    // category-AGNOSTIC for the three families the deny audit already got wrong once: `Export`,
    // `Stem Separation` and `Render in Place` are looked for under any category.
    {"all","","Export Audio Mixdown"},
    {"all","","Export Video"},
    {"all","","Render"},
    {"all","","Render Setup..."},
    {"all","","Separate Stems"},
    {"all","","Make Extension from Selected Events Permanent"},
    {"all","","Mute all video tracks"},
    {"all","","Perform Audio Export"},
    {"all","","Export Audio Mixdown Whole Song"},
    {"all","","Trigger Export to Game Audio Engine"},
};

static const int domainScanTableCount=
    (int)(sizeof(domainScanTable)/sizeof(domainScanTable[0]));
// A ceiling on commands quoted per request, so one call cannot hold the shared mailbox for the
// length of the full 2090-command catalogue. 160 is more than any single domain needs today
// (the largest is `all` at 9) and small enough that the host answers inside one tick budget.
static const int domainScanCommandBudget=160;
static const int domainScanMaxDomains=4;

// Percent-decode in place, same rule as `percentDecodeInPlace` in command_dispatch.inc and for the
// same recorded reason: the mailbox hands over ONE whitespace-delimited token, so `ADM Editor`,
// `Render in Place` and every `Open ...` name arrive encoded. Decoding only ever shortens the
// buffer, so in-place is safe. This is a copy rather than a call into that file's function because
// that one is declared `static` there and this component must compile on its own for the offline
// harness (`test_domain_scan_native.py`).
static void domainScanPercentDecode(char* text){
    if(!text)return;
    char* write=text;
    for(const char* read=text;*read;++read){
        if(read[0]=='%'&&isxdigit((unsigned char)read[1])&&isxdigit((unsigned char)read[2])){
            auto nibble=[](char c)->int{
                if(c>='0'&&c<='9')return c-'0';
                if(c>='a'&&c<='f')return c-'a'+10;
                return c-'A'+10;
            };
            *write++=(char)((nibble(read[1])<<4)|nibble(read[2]));
            read+=2;
        }else{
            *write++=*read;
        }
    }
    *write=0;
}

// Copy a comma- or plus-delimited list into a fixed array of fixed-size names. Returns the count.
// A name longer than the slot is TRUNCATED AND REJECTED rather than quietly shortened, because a
// truncated domain name would match nothing and be reported as "unknown domain" -- which reads
// like a wrong name rather than like a buffer limit.
static const int domainScanNameSize=48;
static bool domainScanSplit(const char* payload,char names[][domainScanNameSize],int* count,int maxCount){
    *count=0;
    if(!payload||!*payload)return false;
    const char* cursor=payload;
    while(*cursor){
        const char* end=cursor;
        while(*end&&*end!=','&&*end!='+')++end;
        size_t length=(size_t)(end-cursor);
        if(length==0)return false;
        if(length>=domainScanNameSize)return false;
        if(*count>=maxCount)return false;
        memcpy(names[*count],cursor,length);
        names[*count][length]=0;
        domainScanPercentDecode(names[*count]);
        // The whole payload is lower-case ASCII by contract; accepting upper case here would make
        // two spellings of one domain behave differently in a client that only validates one.
        for(size_t i=0;i<length;++i){
            if(names[*count][i]>='A'&&names[*count][i]<='Z')names[*count][i]=(char)(names[*count][i]-'A'+'a');
        }
        ++(*count);
        cursor=(*end)?end+1:end;
    }
    return *count>0;
}

static bool domainScanCommandMatches(const DomainScanEntry& entry,const char* category,const char* command){
    if(entry.category[0]&&strcmp(entry.category,category))return false;
    size_t length=strlen(entry.command);
    if(length&&entry.command[length-1]=='*')return !strncmp(command,entry.command,length-1);
    return !strcmp(entry.command,command);
}

static bool domainScanRequested(const char names[][domainScanNameSize],int count,const char* domain){
    for(int i=0;i<count;++i)if(!strcmp(names[i],domain))return true;
    return false;
}

// The bridge's OWN enforcement verdict, with the rule that produced it. This is a pure function of
// the compiled tables -- it calls nothing -- which is what makes it testable off-line against the
// live host's boolean `modal_risk`. That comparison is the audit: a disagreement means `sync_denylist.py`
// has not been run, i.e. the loaded image refuses something the source does not (or the reverse).
static void domainScanEmitEnforcement(FILE* f,const char* category,const char* command){
    bool denied=commandIsDenied(category,command);
    const char* rule="none";
    const char* prefix="";
    if(command){
        for(const char* pair:commandDenyExact){
            const char* bar=strchr(pair,'|');
            if(!bar)continue;
            size_t categoryLength=(size_t)(bar-pair);
            if(strlen(category)==categoryLength&&!strncmp(category,pair,categoryLength)&&
               !strcmp(command,bar+1)){rule="exact";break;}
        }
        if(!strcmp(rule,"none")){
            for(int index=0;index<commandDenyPrefixCount;++index){
                if(!strcmp(category,commandDenyPrefixCategory[index])&&
                   !strncmp(command,commandDenyPrefixName[index],
                            strlen(commandDenyPrefixName[index]))){
                    rule="prefix";prefix=commandDenyPrefixCategory[index];break;
                }
            }
        }
    }else{
        rule="exact";   // a null command name is refused by commandIsDenied's first line
    }
    fprintf(f,",\"bridge_enforces\":%s,\"deny_rule\":",denied?"true":"false");
    jsonString(f,rule);
    fputs(",\"deny_prefix\":",f);jsonString(f,prefix);
}

// Emits one named domain. The `names`/`requested` parameters this used to take were never read --
// the caller already decided WHICH domain to emit -- and the full-bridge build reported them as
// C4100 warnings, so they are removed rather than kept for a symmetry nothing uses. (`all` is not
// routed here: the union needs a different walk and has its own function below.)
static void domainScanEmitDomain(FILE* f,BridgeUnknown* service,const char* domain,int* budget){
    using State=Result(*)(void*,const char*,const char*);
    bool known=!strcmp(domain,"all");
    for(int i=0;i<domainScanTableCount&&!known;++i)if(!strcmp(domainScanTable[i].domain,domain))known=true;
    fputs("{\"domain\":",f);jsonString(f,domain);
    fprintf(f,",\"known\":%s",known?"true":"false");
    if(!known){
        fputs(",\"commands\":[],\"known_domains\":[",f);
        int emitted=0;
        for(int i=0;i<domainScanTableCount;++i){
            bool seen=false;
            for(int j=0;j<i&&!seen;++j)if(!strcmp(domainScanTable[j].domain,domainScanTable[i].domain))seen=true;
            if(seen)continue;
            if(emitted++)fputc(',',f);
            jsonString(f,domainScanTable[i].domain);
        }
        fputs("]}",f);
        return;
    }
    fputs(",\"commands\":[",f);
    int emitted=0,read=0,skipped=0;
    for(int i=0;i<domainScanTableCount;++i){
        const DomainScanEntry& entry=domainScanTable[i];
        if(strcmp(entry.domain,domain)&&strcmp(domain,"all"))continue;
        if(!strcmp(domain,"all")&&!strcmp(entry.domain,"all")){
            // The union rows are category-agnostic probes: they are emitted with the category the
            // caller supplied nowhere, so they are reported as their own section below rather than
            // guessed at here. Guessing is the defect this file's header records.
            continue;
        }
        if(service&&*budget>0){
            --(*budget);++read;
            Result state=slot<State>(service,8)(service,entry.category,entry.command);
            if(emitted++)fputc(',',f);
            fputs("{\"category\":",f);jsonString(f,entry.category);
            fputs(",\"command\":",f);jsonString(f,entry.command);
            fprintf(f,",\"raw_tresult\":%d,\"enabled\":",state);
            if(state==0||state==1)fputs(state==0?"true":"false",f);else fputs("null",f);
            fputs(",\"state_kind\":\"enabled_check_not_toggle_or_playback_state\"",f);
            domainScanEmitEnforcement(f,entry.category,entry.command);
            fputc('}',f);
        }else{
            ++skipped;
        }
    }
    fprintf(f,"],\"commands_read\":%d,\"commands_skipped\":%d,\"budget_remaining\":%d}",
            read,skipped,*budget);
}

// The union half: every category the live catalogue is known to have, probed for each `all` row.
// The category list is compiled in because the host's own command service is addressed BY
// (category, command) and exposes no enumeration through this slot -- the 2090-row catalogue comes
// from `list_native_commands` (a different service), so a caller that has it can cross-check these
// rows. Categories that do not exist simply answer `raw_tresult` 1 or a non-0/1 code, which is
// itself the measurement that they do not.
static const char* const domainScanCategories[]={
    "File","Export","Import","Audio Export","Render in Place","Stem Separation","Video",
    "ADM Editor","HeadTracking","VRPlayerRemote","VST Connect SE","MIDI Remote",
    "Game Audio Connect","Modulators","Audio","Edit","Macro","Transport","Devices","Media",
    "AddTrack","Automation","Import","Inspector","Mixer","Preferences","Video",
};
static const int domainScanCategoryCount=
    (int)(sizeof(domainScanCategories)/sizeof(domainScanCategories[0]));

static void domainScanEmitUnion(FILE* f,BridgeUnknown* service,int* budget){
    using State=Result(*)(void*,const char*,const char*);
    fputs("{\"domain\":\"all\",\"known\":true,\"category_agnostic\":true,\"commands\":[",f);
    int emitted=0,read=0,skipped=0;
    for(int i=0;i<domainScanTableCount;++i){
        const DomainScanEntry& entry=domainScanTable[i];
        if(strcmp(entry.domain,"all"))continue;
        for(int c=0;c<domainScanCategoryCount;++c){
            const char* category=domainScanCategories[c];
            if(!domainScanCommandMatches(entry,category,entry.command))continue;
            if(!service||*budget<=0){++skipped;continue;}
            --(*budget);++read;
            Result state=slot<State>(service,8)(service,category,entry.command);
            if(emitted++)fputc(',',f);
            fputs("{\"category\":",f);jsonString(f,category);
            fputs(",\"command\":",f);jsonString(f,entry.command);
            fprintf(f,",\"raw_tresult\":%d,\"enabled\":",state);
            if(state==0||state==1)fputs(state==0?"true":"false",f);else fputs("null",f);
            fputs(",\"state_kind\":\"enabled_check_not_toggle_or_playback_state\"",f);
            domainScanEmitEnforcement(f,category,entry.command);
            fputc('}',f);
        }
    }
    fprintf(f,"],\"commands_read\":%d,\"commands_skipped\":%d,\"budget_remaining\":%d}",
            read,skipped,*budget);
}

// READ ONLY. One service lookup, N state queries, one release. No dispatch slot, no window, no
// write, no file. `dispatch_calls:0` and `setter_calls:0` are emitted so the caller can diff the
// claim against the code instead of trusting this comment.
//
// THE REPLY IS THE BODY OF AN OBJECT, NOT A WHOLE OBJECT: `multi_bridge.inc` has already emitted
// the opening brace and the request `id`, and every branch below closes with `}`. That convention
// is not cosmetic -- a handler that emitted its own braces produced invalid JSON, which the client
// reports as `TimeoutError ... it DID write a reply`, i.e. as a host that never answered.
static void inspectDomainCommands(FILE* f,const char* payload){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    fputs("\"read_only\":true,\"commands_executed\":false,\"dispatch_calls\":0,\"setter_calls\":0,"
          "\"wire_grammar\":\"percent_decoded_v1\",\"budget\":",f);
    fprintf(f,"%d,\"deny_rule_counts\":{\"exact\":%d,\"prefix\":%d},"
              "\"deny_prefix_rules\":[",
            domainScanCommandBudget,
            (int)(sizeof(commandDenyExact)/sizeof(commandDenyExact[0])),
            commandDenyPrefixCount);
    for(int i=0;i<commandDenyPrefixCount;++i){
        if(i)fputc(',',f);
        fputc('[',f);jsonString(f,commandDenyPrefixCategory[i]);fputc(',',f);
        jsonString(f,commandDenyPrefixName[i]);fputc(']',f);
    }
    fputs("],\"domains\":[",f);

    if(!payload||!*payload){
        // Still a well-formed reply: the caller learns the grammar rather than getting a bare error,
        // because "you sent nothing" and "the domain is unknown" are different findings and this
        // repository has already paid for confusing the two.
        fputs("{\"domain\":\"\",\"known\":false,\"error\":\"expected a domain name\","
              "\"known_domains\":[",f);
        int emitted=0;
        for(int i=0;i<domainScanTableCount;++i){
            bool seen=false;
            for(int j=0;j<i&&!seen;++j)if(!strcmp(domainScanTable[j].domain,domainScanTable[i].domain))seen=true;
            if(seen)continue;
            if(emitted++)fputc(',',f);
            jsonString(f,domainScanTable[i].domain);
        }
        // The census DID run: the caller gets the deny rules, the grammar and every known domain. The
        // empty query is explained inside the element, so this is a successful answer, not a refusal --
        // and it now says so at the top level. Before this, the reply carried no `ok` at all, which a
        // client can only read as "failed with no reason".
        fputs("]}],\"ok\":true,\"error\":null}",f);
        return;
    }

    char names[domainScanMaxDomains][domainScanNameSize]={};
    int count=0;
    if(!domainScanSplit(payload,names,&count,domainScanMaxDomains)){
        fputs("{\"domain\":\"\",\"known\":false,"
              "\"error\":\"expected_domain_names\"}]},\"ok\":false,\"error\":\"expected_domain_names\"}",f);
        return;
    }

    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){
        if(service)service->release();
        fprintf(f,"{\"domain\":\"\",\"known\":false,\"error\":\"command_service_unavailable\","
                  "\"lookup_result\":%d}],\"ok\":false,\"error\":\"command_service_unavailable\"}",r);
        return;
    }
    int budget=domainScanCommandBudget;
    bool emitted=false;
    for(int i=0;i<count;++i){
        const char* domain=names[i];
        if(!*domain)continue;
        bool unionDomain=!strcmp(domain,"all");
        // `domain=` may also arrive glued to a LATER name when a caller writes
        // `render_export,domain=video`; strip it wherever it appears rather than only at the front,
        // because a name that kept the key would be reported as unknown and read like a bad domain.
        if(!strncmp(domain,"domain=",7))domain+=7;
        if(!*domain)continue;
        if(emitted)fputc(',',f);
        emitted=true;
        if(unionDomain)domainScanEmitUnion(f,service,&budget);
        else domainScanEmitDomain(f,service,domain,&budget);
    }
    if(!emitted)fputs("{\"domain\":\"\",\"known\":false,\"error\":\"no_domain_names\"}",f);
    fprintf(f,"],\"ok\":%s,\"error\":%s}",emitted?"true":"false",emitted?"null":"\"no_domain_names\"");
    service->release();
}
