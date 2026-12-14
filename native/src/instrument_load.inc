#include "bridge-collection-ceiling.hpp"
#include "bridge-edit-ambient.hpp"
// Domain 12 (instruments): the instrument slot's own load path, and its compensating clear.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_instrument_load[:<serial>]           READ ONLY: per channel, whether the channel node
//                                                resolves the instrument key, whether that parameter
//                                                is the class the selection service accepts, and what
//                                                the slot holds now (UID, rendered display, raw)
//   load_instrument:<epochHex>-<serial>:<CID32>  MUTATING: write the CID into the instrument slot of
//                                                the channel with that session serial, then read the
//                                                slot back through two independent sources
//   unload_instrument:<epochHex>-<receipt>       MUTATING: COMPENSATING clear of the slot a
//                                                load_instrument receipt names. Not a native undo.
//
// THE SLOT IS NOT AN INSERT, and that is the measurement this file is built on rather than a guess.
// `insert_plugin` builds its key as `inserts:slotN:effectType` from the channel's `Inserts` group and
// takes a slot index 0..15. On an instrument track the instrument slot is NOT in that group: it is
// the parameter `effectType` resolved DIRECTLY on the channel node, and its rendered display is the
// host's "no VST instrument" string rather than the insert slots' "no effect" (instrument-slot-key-
// found.md; reproduced live, `inspect_mixer_scopes:channel=1:names=effectType,inserts_slot1_effectType`
// -- two DIFFERENT parameter objects on the same channel, and `instrument:effectType` resolves
// nowhere). So this file has its own key and its own wire form, and it reports `slot_index:null`
// rather than pretending an index exists. Everything BELOW the key is unchanged: the same
// `VstEffectTypeValue` class test and the same plugin selection service, `set` then `get`.
//
// WHAT THE READBACK IS, exactly, because "verified" has to name its evidence:
//   A. the selection service's own `get` (slot 9) returns the UID that was written;
//   B. a SECOND lookup of `effectType` on the channel -- a fresh `parameter()` call, so not the
//      pointer that was written through -- rendered by that parameter's own slot-17 formatter and
//      read by its slot-28 raw getter. Both are host code paths the selection service does not use.
// A load is reported ok only when A and B agree AND the rendered display actually CHANGED from the
// empty-slot string captured before the write AND the raw value left zero. A write whose display did
// not change is refused by name: it is the one failure that a UID comparison alone cannot see.
//
// THE CLEAR IS A COMPENSATING CALL, NOT A NATIVE UNDO, and the reply says so in three fields
// (`undo_kind`, `native_undo_verified:false`, `cubase_history_undo_verified:false`). `unload_instrument`
// writes the same normalized zero that `removeOwnedPluginFromSlot` uses for an insert slot, and then
// requires the slot to read back empty -- UID zero, raw zero, and the rendered display byte-identical
// to the string captured BEFORE the load. Whether `Edit|Undo` also removes a loaded instrument is
// UNMEASURED here; the load reply reports the project undo entry's presence before and after, which is
// evidence about that question and is deliberately NOT used to claim it.
//
// EVERY FAILURE IS NAMED. A non-empty slot, a key that does not resolve, a parameter of the wrong
// class, a readback that disagrees, a journal that cannot be committed: each gets its own error symbol
// and carries the state that produced it, because "the slot did not fill" and "the slot filled with
// something else" need different fixes and a silent refusal hides which one happened.

static const int instrumentLoadReceiptCap=16;
static const int instrumentLoadDisplayChars=128;
static const int instrumentLoadUidChars=33;

// One receipt per load this session performed, so `unload_instrument` can name the channel by
// RETAINED IDENTITY rather than by a session serial that a project change can re-point. Same shape and
// the same purpose as `pluginReceipts`; a receipt is valid only while the session that created it is
// alive.
struct InstrumentLoadReceipt {
    unsigned long long number;
    unsigned long long epoch;
    BridgeUnknown* project;
    BridgeUnknown* channel;
    NativePluginUID cid;
    // The host's own rendering of the EMPTY slot, captured before the write. Holding it is what makes
    // the clear verifiable against something the selection service never sees.
    char emptyDisplay[instrumentLoadDisplayChars];
    bool emptyDisplayExact;
    bool live;
    // True only after verified load AND durable finished journal. Not Undo authority.
    bool loadVerifiedAndJournalCommitted;
};
static InstrumentLoadReceipt instrumentLoadReceipts[instrumentLoadReceiptCap]={};
static unsigned long long instrumentLoadReceiptNext=1;

static void instrumentLoadReleaseReceipt(InstrumentLoadReceipt& r){
    if(r.channel)r.channel->release();
    if(r.project)r.project->release();
    r={};
}
// The bridge's own shutdown hook calls `clearPluginReceipts` and `clearControl`; this is the third of
// that family and the parent wires it beside them. Without that call the receipts simply live until the
// DLL unloads, which is why it is a leak rather than a defect -- but it is a leak, and it is named here
// instead of being left for someone to find.
static unsigned long long p0InstrumentClearPendingSerial();
static BridgeUnknown* p0InstrumentClearOwner();
static void p0ReleaseInstrumentClearPending();
static void clearInstrumentLoadReceipts(){
    p0ReleaseInstrumentClearPending();
    for(auto& r:instrumentLoadReceipts)instrumentLoadReleaseReceipt(r);
    instrumentLoadReceiptNext=1;
}

// Owned interfaces for one request, released together on every path. Defined as a struct rather than
// released by hand because there are ten exits below and one missed release is a leaked reference the
// host cannot reclaim.
struct InstrumentLoadRefs {
    BridgeUnknown* service;
    BridgeUnknown* param;
    BridgeUnknown* identity;
    BridgeUnknown* project;
    BridgeUnknown* again;
};
static void instrumentLoadRelease(InstrumentLoadRefs& r){
    if(r.again)r.again->release();
    if(r.param)r.param->release();
    if(r.service)r.service->release();
    if(r.identity)r.identity->release();
    if(r.project)r.project->release();
    r={};
}

// UTF-16 to UTF-8 with `whole` saying whether the result is the COMPLETE string. A truncated display
// that was silently compared as if it were whole is how "the text did not change" becomes a false
// negative, so truncation is reported rather than absorbed.
static bool instrumentLoadUtf8(const wchar_t* text,char* out,int capacity,bool* whole){
    if(whole)*whole=false;
    if(!out||capacity<=0)return false;
    out[0]=0;
    if(!text)return false;
    int needed=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);
    if(needed<=0)return false;
    if(needed>capacity){
        int written=WideCharToMultiByte(CP_UTF8,0,text,capacity-1,out,capacity-1,nullptr,nullptr);
        out[capacity-1]=0;
        return written>0;
    }
    int written=WideCharToMultiByte(CP_UTF8,0,text,-1,out,capacity,nullptr,nullptr);
    if(written<=0){out[0]=0;return false;}
    if(whole)*whole=true;
    return true;
}

// The display of an instrument slot is localised text. This produces the ASCII form the journal can
// hold without an escaping bug: the journal is JSONL, and a display containing a quote would otherwise
// corrupt every line after it.
static void instrumentLoadAscii(const char* utf8,char* out,int capacity){
    if(!out||capacity<=0)return;
    out[0]=0;
    int index=0;
    for(const char* c=utf8;c&&*c&&index+1<capacity;++c){
        unsigned char byte=(unsigned char)*c;
        out[index++]=(byte>=32&&byte<=126)?(char)byte:'?';
    }
    out[index]=0;
}

// Slot 17 is the parameter's own display formatter -- the same call `formattedVolume`, `channelName`
// and the scope census make. Slot 28 is the same float getter every read path uses.
static bool instrumentLoadDisplay(BridgeUnknown* param,char* out,int capacity,bool* whole){
    if(whole)*whole=false;
    if(out&&capacity>0)out[0]=0;
    if(!param)return false;
    wchar_t text[256]={};
    int32_t units=256;
    slot<void(*)(void*,wchar_t*,int32_t*)>(param,17)(param,text,&units);
    text[255]=0;
    return instrumentLoadUtf8(text,out,capacity,whole);
}
static float instrumentLoadRaw(BridgeUnknown* param){
    if(!param)return 0.0f;
    return slot<float(*)(void*)>(param,28)(param);
}

// The inverse of `parsePluginCID`'s byte order, so a UID this file REPORTS can be fed straight back
// into a wire form. `order` is an involution (order[order[i]]==i), so the same table that maps display
// to native maps native back to display.
static void instrumentLoadUidText(const NativePluginUID& uid,char* out,int capacity){
    static const int order[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    if(!out||capacity<=0)return;
    out[0]=0;
    if(capacity<instrumentLoadUidChars)return;
    for(int i=0;i<16;++i)sprintf_s(out+i*2,(size_t)(instrumentLoadUidChars-i*2),"%02X",uid.bytes[order[i]]);
}

static const char* instrumentLoadKind(void* channel){
    if(!channel)return nullptr;
    return slot<const char*(*)(void*)>(channel,3)(channel);
}

// Whether the project's history currently HAS something to undo. Presence only: it is read before and
// after the load so the pair is evidence about the undo class, and it is never used to claim that the
// entry is ours. `readable` separates "no entry" from "the history layout did not resolve", because
// those two read identically as `false` and only one of them is a measurement.
static bool instrumentLoadHistoryEntry(BridgeUnknown* project,bool* readable){
    if(readable)*readable=false;
    if(!project)return false;
    // The loader retains canonical IUnknown, while checkedProjectHistory accepts
    // the concrete Project root. Never pass that canonical interface as a root.
    auto root=currentProjectOwned();
    auto identity=root?pluginStandardIdentity(root):nullptr;
    bool owner=root&&identity&&identity==project;
    if(identity)identity->release();
    const char* error=nullptr;
    void* history=owner?checkedProjectHistory(root,&error):nullptr;
    void* undo=history?bridge_edit::top<void*(*)(void*)>(history):nullptr;
    if(root)root->release();
    if(readable)*readable=history!=nullptr;
    return history&&undo;
}

struct InstrumentLoadProbe {
    bool keyResolved;
    bool classSupported;
    bool serviceAvailable;
    bool empty;
};

// One channel's instrument slot, read and never written. The class test is a pointer comparison, so a
// channel whose key resolves to something else is reported rather than driven.
static InstrumentLoadProbe instrumentLoadReportOne(FILE* f,void* channel,int index,int serial){
    InstrumentLoadProbe probe={};
    const char* kind=instrumentLoadKind(channel);
    char label[1024]={};
    bool named=channelName(channel,label,1024);
    BridgeUnknown* p=parameter(channel,"effectType");
    probe.keyResolved=p!=nullptr;
    probe.classSupported=p?effectTypeParameterSupported(p):false;
    char display[instrumentLoadDisplayChars]={};
    bool displayWhole=false;
    bool displayRead=p?instrumentLoadDisplay(p,display,sizeof(display),&displayWhole):false;
    float raw=p?instrumentLoadRaw(p):0.0f;
    Result selectionResult=-1;
    NativePluginUID current={};
    if(p&&probe.classSupported){
        BridgeUnknown* s=pluginSelectionService();
        if(s){
            probe.serviceAvailable=true;
            selectionResult=readPluginSelection(s,p,&current);
            s->release();
        }
    }
    probe.empty=probe.serviceAvailable&&pluginUIDZero(current)&&raw==0.0f;
    char uidText[instrumentLoadUidChars+1]={};
    instrumentLoadUidText(current,uidText,sizeof(uidText));
    fputs("{\"channel_index\":",f);fprintf(f,"%d,\"serial\":%d,\"track_id\":",index,serial);
    // Same session token as controlRequest/list_tracks, for every actual channel role.
    // serial was just resolved by handleFor(channel); never expose an array index as a token.
    if(controlEpoch&&serial>0)fprintf(f,"\"%llx-%u\"",controlEpoch,(unsigned)serial);
    else fputs("null",f);
    fputs(",\"kind\":",f);
    jsonString(f,kind);
    fputs(",\"name\":",f);if(named)emitUtf8(f,label);else fputs("null",f);
    fputs(",\"instrument_key\":\"effectType\",\"key_resolved\":",f);fputs(probe.keyResolved?"true":"false",f);
    fputs(",\"parameter_class_is_the_selection_class\":",f);fputs(probe.classSupported?"true":"false",f);
    fputs(",\"selection_service_available\":",f);fputs(probe.serviceAvailable?"true":"false",f);
    fprintf(f,",\"selection_result\":%d,\"current_uid\":",(int)selectionResult);
    jsonString(f,uidText);
    fputs(",\"current_display\":",f);if(displayRead)emitUtf8(f,display);else fputs("null",f);
    fprintf(f,",\"current_display_whole\":%s,\"current_raw\":%.9g,\"current_raw_finite\":%s,"
              "\"slot_is_empty\":%s}",
            displayWhole?"true":"false",(double)raw,_finite(raw)?"true":"false",
            probe.empty?"true":"false");
    if(p)p->release();
    return probe;
}

// The read-only preflight. It answers the ONE question that decides whether the load route applies to
// a channel -- is the channel node's `effectType` the class the selection service accepts -- without
// writing anything, so the mutating call is never the first time that is asked.
static void instrumentLoadPreflight(FILE* f,void* channels,const char* argument){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
    int count=slot<Count>(channels,10)(channels);
    if(count<0||count>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    // Reuse the established controlRequest epoch initialization. Preflight may be
    // the first session-handle read, including projects with no AudioChannel rows.
    if(!controlEpoch)controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId();
    unsigned long long wanted=0;
    if(argument&&*argument){
        if(!pluginWireUInt(argument,argument+strlen(argument),10,0xffffffffull,&wanted)||!wanted){
            controlError(f,"invalid_channel_serial");return;
        }
        bool present=false;
        for(int i=0;i<count&&!present;++i){
            void* channel=slot<Child>(channels,11)(channels,i);
            if(!channel)continue;
            int handle=handleFor(channel);
            if(handle>=0&&(unsigned long long)channelHandles[handle].serial==wanted)present=true;
        }
        if(!present){controlError(f,"track_no_longer_present");return;}
    }
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"scope\":\"the instrument slot of each channel\","
          "\"method\":\"parameter(channel,\\\"effectType\\\") on the CHANNEL node -- the key measured "
          "to resolve only where an instrument slot exists -- then the same VstEffectTypeValue class "
          "test and the same plugin selection service insert_plugin uses. No slot is written and no "
          "UID is set.\","
          "\"slot_index\":null,"
          "\"slot_index_note\":\"the instrument slot is not an insert slot: it is the channel node's "
          "own effectType parameter, so insert_plugin's 0..15 slot space does not address it\","
          "\"load_wire\":\"load_instrument:<epochHex>-<serial>:<CID32>\","
          "\"unload_wire\":\"unload_instrument:<epochHex>-<receipt>\","
          "\"channels\":[",f);
    // The comma is emitted BEFORE each row that follows another, never after the last one. A reply
    // closed with a trailing comma is the defect that made two real measurements in this repository
    // unparseable, so the shape is stated here rather than left to the reader.
    int emitted=0,instruments=0,loadable=0;
    // Stream every channel in the established native collection; no report-row cap.
    for(int i=0;i<count;++i){
        void* channel=slot<Child>(channels,11)(channels,i);
        if(!channel)continue;
        int handle=handleFor(channel);
        int serial=handle>=0?(int)channelHandles[handle].serial:0;
        if(wanted&&(unsigned long long)serial!=wanted)continue;
        if(emitted++)fputc(',',f);
        InstrumentLoadProbe probe=instrumentLoadReportOne(f,channel,i,serial);
        if(probe.keyResolved)++instruments;
        if(probe.keyResolved&&probe.classSupported)++loadable;
    }
    fprintf(f,"],\"channels_reported\":%d,\"channels_total\":%d,\"report_cap\":null,"
              "\"instrument_channels\":%d,\"loadable_channels\":%d,",
            emitted,count,instruments,loadable);
    if(instruments==0){
        fputs("\"verdict\":\"No reported channel resolved effectType. This does not establish an absent "
              "instrument slot on unreadable or unreported channels; inspect channel roles and "
              "channels_reported/channels_total within the requested scope.\",",f);
    }else if(loadable==0){
        fputs("\"verdict\":\"effectType resolves, but on no channel is it the VstEffectTypeValue "
              "parameter the selection service accepts. The load route does not apply to these "
              "channels, and writing a UID into them would be a write into an unidentified parameter; "
              "refused here rather than attempted.\",",f);
    }else{
        fputs("\"verdict\":\"At least one channel exposes the instrument slot with the accepted "
              "parameter class. load_instrument:<epochHex>-<serial>:<CID32> is the route, and it "
              "reads the slot back before it reports success.\",",f);
    }
    fputs("\"not_this_operation\":\"no UID is written here, so nothing is loaded and nothing is "
          "changed\"}",f);
}

// The load. Parse, gate, check the slot is empty, journal, write, read back twice, and only then
// report ok. Every refusal happens before the write.
static void instrumentLoadRun(FILE* f,void* channels,unsigned long long requestId,const char* op){
    if(p0InstrumentClearPendingSerial()){controlError(f,"finish_pending_instrument_clear_first");return;}
    const char* body=op+16;                                  // after "load_instrument:"
    const char* dash=strchr(body,'-');
    const char* split=dash?strchr(dash+1,':'):nullptr;
    unsigned long long epoch=0,serial=0;
    NativePluginUID cid={};
    if(!dash||!split||
       !pluginWireUInt(body,dash,16,~0ull,&epoch)||!epoch||
       !pluginWireUInt(dash+1,split,10,0xffffffffull,&serial)||!serial||
       !parsePluginCID(split+1,&cid)){
        controlError(f,"invalid_instrument_request");return;
    }
    if(!controlEpoch||epoch!=controlEpoch){controlError(f,"stale_session_track_id");return;}
    InstrumentLoadRefs refs={};
    refs.project=pluginCurrentProjectIdentity();
    if(!refs.project){controlError(f,"no_current_project_identity");return;}
    void* target=pluginResolveChannel(channels,(unsigned)serial);
    if(!target){instrumentLoadRelease(refs);controlError(f,"track_no_longer_present");return;}
    refs.identity=pluginStandardIdentity(reinterpret_cast<BridgeUnknown*>(target));
    if(!refs.identity){instrumentLoadRelease(refs);controlError(f,"channel_identity_unavailable");return;}
    refs.param=parameter(target,"effectType");
    if(!refs.param){instrumentLoadRelease(refs);controlError(f,"instrument_slot_key_absent");return;}
    if(!effectTypeParameterSupported(refs.param)){
        instrumentLoadRelease(refs);controlError(f,"unsupported_instrument_slot_parameter");return;
    }
    refs.service=pluginSelectionService();
    if(!refs.service){instrumentLoadRelease(refs);controlError(f,"plugin_selection_service_unavailable");return;}

    NativePluginUID before={};
    Result beforeResult=readPluginSelection(refs.service,refs.param,&before);
    float rawBefore=instrumentLoadRaw(refs.param);
    char displayBefore[instrumentLoadDisplayChars]={};
    bool displayBeforeWhole=false;
    bool displayBeforeRead=instrumentLoadDisplay(refs.param,displayBefore,sizeof(displayBefore),
                                                &displayBeforeWhole);
    // The empty precondition is the two facts that are the EMPTY value on this parameter: a zero UID
    // and a zero raw. The service result code is REPORTED but not required, because requiring a code
    // this file has measured only for insert slots would refuse a valid state on an assumption.
    if(!pluginUIDZero(before)||rawBefore!=0.0f){
        char present[instrumentLoadUidChars+1]={};
        instrumentLoadUidText(before,present,sizeof(present));
        fprintf(f,"\"ok\":false,\"error\":\"require_empty_instrument_slot\",\"selection_result\":%d,"
                  "\"present_uid\":",(int)beforeResult);
        jsonString(f,present);
        fputs(",\"present_display\":",f);
        if(displayBeforeRead)emitUtf8(f,displayBefore);else fputs("null",f);
        fprintf(f,",\"present_raw\":%.9g,\"project_untouched_by_this_request\":true}",
                (double)rawBefore);
        instrumentLoadRelease(refs);return;
    }
    InstrumentLoadReceipt* receipt=nullptr;
    for(auto& r:instrumentLoadReceipts)if(!r.live){receipt=&r;break;}
    if(!receipt||!instrumentLoadReceiptNext){
        instrumentLoadRelease(refs);controlError(f,"instrument_receipt_capacity_reached");return;
    }
    char cidText[instrumentLoadUidChars+1]={};
    instrumentLoadUidText(cid,cidText,sizeof(cidText));
    wchar_t path[1024];
    swprintf_s(path,L"%lsinstrument-load-journal.jsonl",bridgeDir);
    FILE* j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){instrumentLoadRelease(refs);controlError(f,"instrument_journal_unavailable");return;}
    char emptyAscii[instrumentLoadDisplayChars]={};
    instrumentLoadAscii(displayBefore,emptyAscii,sizeof(emptyAscii));
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"before\","
        "\"epoch\":\"%llx\",\"serial\":%llu,\"cid\":\"%s\",\"empty_display\":\"%s\"}\n",
        requestId,epoch,serial,cidText,emptyAscii));
    if(!durable){
        fclose(j);instrumentLoadRelease(refs);
        controlError(f,"instrument_journal_commit_failed");return;
    }
    bool historyReadableBefore=false;
    bool historyBefore=instrumentLoadHistoryEntry(refs.project,&historyReadableBefore);
    if(!pluginSameProject(refs.project)||pluginResolveChannel(channels,0,refs.identity)!=target){
        fclose(j);instrumentLoadRelease(refs);controlError(f,"project_or_channel_changed");return;
    }

    Result setResult=slot<Result(*)(void*,void*,const NativePluginUID*)>(refs.service,8)
        (refs.service,refs.param,&cid);
    NativePluginUID observed={};
    Result afterResult=readPluginSelection(refs.service,refs.param,&observed);
    bool serviceMatches=(afterResult==OK)&&pluginUIDEqual(observed,cid);
    refs.again=parameter(target,"effectType");
    char displayAfter[instrumentLoadDisplayChars]={};
    bool displayAfterWhole=false;
    bool displayAfterRead=refs.again?
        instrumentLoadDisplay(refs.again,displayAfter,sizeof(displayAfter),&displayAfterWhole):false;
    float rawAfter=refs.again?instrumentLoadRaw(refs.again):0.0f;
    bool displayChanged=displayBeforeRead&&displayAfterRead&&strcmp(displayBefore,displayAfter)!=0;
    bool rawChanged=rawAfter!=0.0f;
    bool secondLookupIsNewPointer=(refs.again!=refs.param);
    bool verified=serviceMatches&&displayChanged&&rawChanged;
    bool historyReadableAfter=false;
    bool historyAfter=instrumentLoadHistoryEntry(refs.project,&historyReadableAfter);

    if(!verified){
        bool somethingLoaded=rawChanged||!pluginUIDZero(observed);
        bool rolledBack=false;
        if(somethingLoaded){
            slot<void(*)(void*,float,bool)>(refs.param,29)(refs.param,0.0f,true);
            NativePluginUID rolled={};
            readPluginSelection(refs.service,refs.param,&rolled);
            rolledBack=pluginUIDZero(rolled)&&instrumentLoadRaw(refs.param)==0.0f;
        }
        pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"failed\",\"set_result\":%d,"
            "\"get_result\":%d,\"service_matches\":%s,\"display_changed\":%s,\"raw_changed\":%s,"
            "\"rolled_back\":%s}\n",requestId,(int)setResult,(int)afterResult,
            serviceMatches?"true":"false",displayChanged?"true":"false",rawChanged?"true":"false",
            rolledBack?"true":"false"));
        fclose(j);
        char seen[instrumentLoadUidChars+1]={};
        instrumentLoadUidText(observed,seen,sizeof(seen));
        fputs("\"ok\":false,\"changed\":",f);fputs((somethingLoaded&&!rolledBack)?"true":"false",f);
        fputs(",\"error\":",f);
        // Three DIFFERENT failures, named separately, because they need different fixes: nothing was
        // loaded at all; the host's own renderer could not be read on one of the two sides so the
        // readback could not be formed (the write may well have worked -- refused rather than
        // guessed); or the readback disagreed and the slot was put back.
        jsonString(f,!somethingLoaded?"instrument_load_verified_nothing_loaded":
                   (!displayBeforeRead||!displayAfterRead)?"instrument_display_unreadable_so_unverified":
                   rolledBack?"instrument_load_readback_failed_rolled_back":
                             "instrument_load_readback_failed_and_rollback_failed");
        fprintf(f,",\"set_result\":%d,\"get_result\":%d,\"service_matches\":%s,"
                  "\"display_changed\":%s,\"raw_changed\":%s,\"observed_uid\":",
                (int)setResult,(int)afterResult,serviceMatches?"true":"false",
                displayChanged?"true":"false",rawChanged?"true":"false");
        jsonString(f,seen);
        fputs(",\"display_before\":",f);
        if(displayBeforeRead)emitUtf8(f,displayBefore);else fputs("null",f);
        fputs(",\"display_after\":",f);
        if(displayAfterRead)emitUtf8(f,displayAfter);else fputs("null",f);
        fprintf(f,",\"raw_before\":%.9g,\"raw_after\":%.9g,\"rolled_back\":%s,"
                  "\"native_undo_verified\":false,\"project_saved\":false}",
                (double)rawBefore,(double)rawAfter,rolledBack?"true":"false");
        instrumentLoadRelease(refs);return;
    }

    unsigned long long number=instrumentLoadReceiptNext++;
    receipt->number=number;
    receipt->epoch=epoch;
    receipt->live=true;
    receipt->project=refs.project;refs.project=nullptr;
    receipt->channel=refs.identity;refs.identity=nullptr;
    receipt->cid=cid;
    receipt->emptyDisplayExact=false;
    receipt->emptyDisplay[0]=0;
    if(displayBeforeRead&&displayBeforeWhole&&strlen(displayBefore)+1<=sizeof(receipt->emptyDisplay)){
        memcpy(receipt->emptyDisplay,displayBefore,strlen(displayBefore)+1);
        receipt->emptyDisplayExact=true;
    }
    bool finished=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"finished\","
        "\"receipt\":\"%llx-%llu\",\"cid\":\"%s\",\"observed_uid\":\"%s\"}\n",
        requestId,epoch,number,cidText,cidText));
    fclose(j);
    receipt->loadVerifiedAndJournalCommitted=finished;
    // The change is real and was verified, so the receipt is kept even when the closing journal record
    // fails: dropping it would leave a loaded instrument nothing can name, which is worse than an
    // incomplete journal. The reply says which of the two happened.
    // The literal `"ok":true` is written HERE and nowhere else in this function, and only after the
    // readback gate above has been passed. A caller reading the reply therefore cannot see success
    // without both readbacks having agreed, and a source reader can check that by position.
    if(finished)fputs("\"ok\":true,",f);
    else fputs("\"ok\":false,",f);
    fputs("\"changed\":true,\"project_saved\":false,\"slot\":\"instrument\","
          "\"instrument_key\":\"effectType\",\"slot_index\":null,"
          "\"slot_index_note\":\"the instrument slot is the channel node's own effectType parameter, "
          "not an insert slot\",\"channel_serial\":",f);
    fprintf(f,"%llu,\"requested_cid\":\"%s\",\"set_result\":%d,\"get_result\":%d,"
              "\"service_matches\":%s,\"display_changed\":%s,\"raw_changed\":%s,"
              "\"second_lookup_is_new_pointer\":%s,\"display_before\":",
            serial,cidText,(int)setResult,(int)afterResult,serviceMatches?"true":"false",
            displayChanged?"true":"false",rawChanged?"true":"false",
            secondLookupIsNewPointer?"true":"false");
    emitUtf8(f,displayBefore);
    fputs(",\"display_after\":",f);emitUtf8(f,displayAfter);
    fprintf(f,",\"raw_before\":%.9g,\"raw_after\":%.9g,\"readback_a\":\"the selection service's own "
              "get (slot 9) returned the UID that was written\","
              "\"readback_b\":\"a SECOND parameter(\\\"effectType\\\") lookup on the channel, rendered "
              "by that parameter's slot-17 formatter and read by its slot-28 raw getter -- neither is "
              "the selection service, and the display must DIFFER from the empty-slot string\","
              "\"history_entry_before\":%s,\"history_entry_after\":%s,"
              "\"history_entry_scope\":\"presence of a project undo entry before and after, read from "
              "the project's own history object. It is EVIDENCE about the undo class and is not "
              "attributed to this call, which is why native_undo_verified stays false\","
              "\"history_readable_before\":%s,\"history_readable_after\":%s,"
              "\"receipt\":\"%llx-%llu\",\"undo_kind\":\"tool_compensating_clear\","
              "\"undo_operation\":\"unload_instrument:%llx-%llu\","
              "\"native_undo_verified\":false,\"cubase_history_undo_verified\":false,\"error\":",
            (double)rawBefore,(double)rawAfter,
            historyReadableBefore?(historyBefore?"true":"false"):"null",
            historyReadableAfter?(historyAfter?"true":"false"):"null",
            historyReadableBefore?"true":"false",historyReadableAfter?"true":"false",
            epoch,number,epoch,number);
    if(finished)fputs("null",f);
    else jsonString(f,"instrument_finished_journal_commit_failed");
    fputc('}',f);
    instrumentLoadRelease(refs);
}

// The compensating clear. It refuses unless the slot still holds the UID this receipt's load wrote, so
// it can never unload an instrument somebody else loaded in between -- the same ownership rule
// `removeOwnedPluginFromSlot` applies to insert slots.
static void instrumentUnloadRun(FILE* f,void* channels,unsigned long long requestId,const char* op){
    if(p0InstrumentClearPendingSerial()){controlError(f,"finish_pending_instrument_clear_first");return;}
    const char* body=op+18;                                  // after "unload_instrument:"
    const char* dash=strchr(body,'-');
    unsigned long long epoch=0,number=0;
    if(!dash||
       !pluginWireUInt(body,dash,16,~0ull,&epoch)||!epoch||
       !pluginWireUInt(dash+1,op+strlen(op),10,~0ull,&number)||!number){
        controlError(f,"invalid_instrument_receipt");return;
    }
    InstrumentLoadReceipt* receipt=nullptr;
    for(auto& r:instrumentLoadReceipts)if(r.live&&r.number==number&&r.epoch==epoch)receipt=&r;
    if(!receipt){controlError(f,"unknown_instrument_receipt");return;}
    if(!controlEpoch||epoch!=controlEpoch){controlError(f,"stale_session_track_id");return;}
    InstrumentLoadRefs refs={};
    refs.project=pluginCurrentProjectIdentity();
    if(!refs.project){controlError(f,"no_current_project_identity");return;}
    if(refs.project!=receipt->project){
        instrumentLoadRelease(refs);controlError(f,"instrument_project_changed");return;
    }
    void* target=pluginResolveChannel(channels,0,receipt->channel);
    if(!target){instrumentLoadRelease(refs);controlError(f,"track_no_longer_present");return;}
    refs.param=parameter(target,"effectType");
    if(!refs.param){instrumentLoadRelease(refs);controlError(f,"instrument_slot_key_absent");return;}
    if(!effectTypeParameterSupported(refs.param)){
        instrumentLoadRelease(refs);controlError(f,"unsupported_instrument_slot_parameter");return;
    }
    refs.service=pluginSelectionService();
    if(!refs.service){instrumentLoadRelease(refs);controlError(f,"plugin_selection_service_unavailable");return;}
    NativePluginUID current={};
    Result currentResult=readPluginSelection(refs.service,refs.param,&current);
    if(!pluginUIDEqual(current,receipt->cid)){
        char present[instrumentLoadUidChars+1]={};
        instrumentLoadUidText(current,present,sizeof(present));
        fputs("\"ok\":false,\"error\":\"instrument_changed_or_unload_not_verified\",\"present_uid\":",f);
        jsonString(f,present);
        fprintf(f,",\"selection_result\":%d,\"project_untouched_by_this_request\":true}",
                (int)currentResult);
        instrumentLoadRelease(refs);return;
    }
    wchar_t path[1024];
    swprintf_s(path,L"%lsinstrument-load-journal.jsonl",bridgeDir);
    FILE* j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){instrumentLoadRelease(refs);controlError(f,"instrument_journal_unavailable");return;}
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"clear_before\","
        "\"receipt\":\"%llx-%llu\"}\n",requestId,epoch,number));
    if(!durable){
        fclose(j);instrumentLoadRelease(refs);
        controlError(f,"instrument_journal_commit_failed");return;
    }
    // Normalized zero on this parameter class is the empty effect -- the call
    // `removeOwnedPluginFromSlot` makes for an insert slot. It is MEASURED for insert slots and NOT yet
    // for the instrument slot, which is precisely why the readback below decides the outcome instead.
    receipt->loadVerifiedAndJournalCommitted=false;
    slot<void(*)(void*,float,bool)>(refs.param,29)(refs.param,0.0f,true);
    NativePluginUID cleared={};
    Result clearedResult=readPluginSelection(refs.service,refs.param,&cleared);
    float rawCleared=instrumentLoadRaw(refs.param);
    refs.again=parameter(target,"effectType");
    char displayCleared[instrumentLoadDisplayChars]={};
    bool displayClearedWhole=false;
    bool displayClearedRead=refs.again?
        instrumentLoadDisplay(refs.again,displayCleared,sizeof(displayCleared),&displayClearedWhole):false;
    bool displayRestored=receipt->emptyDisplayExact&&displayClearedRead&&
                         strcmp(displayCleared,receipt->emptyDisplay)==0;
    bool clearedOk=pluginUIDZero(cleared)&&rawCleared==0.0f&&
                   (receipt->emptyDisplayExact?displayRestored:true);
    pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"clear_finished\",\"cleared\":%s,"
        "\"get_result\":%d,\"display_restored\":%s}\n",requestId,clearedOk?"true":"false",
        (int)clearedResult,displayRestored?"true":"false"));
    fclose(j);
    if(!clearedOk){
        fputs("\"ok\":false,\"changed\":true,\"error\":\"instrument_clear_not_verified\","
              "\"selection_result\":",f);
        fprintf(f,"%d,\"uid_is_zero\":%s,\"raw_now\":%.9g,\"display_restored\":%s,"
                  "\"display_before_load\":",(int)clearedResult,pluginUIDZero(cleared)?"true":"false",
                (double)rawCleared,displayRestored?"true":"false");
        if(receipt->emptyDisplayExact)emitUtf8(f,receipt->emptyDisplay);else fputs("null",f);
        fputs(",\"display_now\":",f);
        if(displayClearedRead)emitUtf8(f,displayCleared);else fputs("null",f);
        fputs(",\"receipt_still_valid\":true,\"undo_kind\":\"tool_compensating_clear\","
              "\"native_undo_verified\":false}",f);
        instrumentLoadRelease(refs);return;
    }
    fputs("\"ok\":true,\"changed\":true,\"cleared\":true,\"slot_was\":\"instrument\","
          "\"readback\":\"UID zero AND raw zero AND the parameter's own rendered display "
          "byte-identical to the string captured BEFORE the load\",\"display_before_load\":",f);
    if(receipt->emptyDisplayExact)emitUtf8(f,receipt->emptyDisplay);else fputs("null",f);
    fputs(",\"display_now\":",f);
    if(displayClearedRead)emitUtf8(f,displayCleared);else fputs("null",f);
    fprintf(f,",\"selection_result\":%d,\"raw_now\":%.9g,\"display_restored\":%s,"
              "\"undo_kind\":\"tool_compensating_clear\",\"native_undo_verified\":false,"
              "\"cubase_history_undo_verified\":false,"
              "\"not_a_native_undo\":\"this ends by calling the parameter's own clear, not by asking "
              "the host to undo a history entry; whether Edit|Undo also removes a loaded instrument is "
              "unmeasured here\",\"project_saved\":false}",
            (int)clearedResult,(double)rawCleared,displayRestored?"true":"false");
    instrumentLoadReleaseReceipt(*receipt);
    instrumentLoadRelease(refs);
}
