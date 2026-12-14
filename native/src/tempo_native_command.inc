#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// The host's OWN tempo command, built and applied the way the host builds it.
// Include after transport_object_probe.inc (objectProbeFindTempoInterface) and project_history.inc
// (currentProjectOwned). Host UI thread. `edit` and `context` are OWNED and released once; the
// tempo object and the auxiliary from context slot 0xd0 are BORROWED and must not be released.
// Every claimed ABI below was read out of the host's own call site: tempo-solved.md §9.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   test_tempo_native                          READ ONLY  preflight, no unmeasured call is made
//   test_tempo_native:apply=1:bpm=<6..60000>   MUTATING   build, apply, verify, compensate
//
// WHAT THIS EXISTS FOR. The direct store in tempo_write.inc writes the same field with the same
// formula the host's command writes -- measured at 0x3194e20:
//
//   maxss xmm0,[cmd+0x38] ; max(1.0f, bpm)      (floor constant at 0x5dfbbb4 IS 1.0f)
//   divsd xmm1,[0x5e47080] ; 60.0
//   movss [tempoObj+0x48], ...                  (the seconds-per-beat this bridge already writes)
//
// What the direct store does NOT do is the two things around that store, and they are the reason this
// path is worth having: `B->slot(0xe8)(1)` opens an edit transaction before it, and
// `B->slot(0xf8)(tempoObj,1)` notifies after it, where `B = [cmd+0x30]`. That is the difference
// between a field that happens to be read and a change the edit system knows about.
//
// Pinned by direct disassembly of the host, not by inference:
//
//   ctor  0x3194d80(this, [this+0x28], [this+0x30], xmm3 -> [this+0x38])
//         calls 0x1431208f0(this,1), then [this]=0x60faa50 and [this+0x10]=0x60fab58.
//         Object size is 0x40, allocated with 0x144c2850c.
//   apply 0x3139380(editAggregate, cmd) -- dispatches on [editAggregate+0x20].
//   the host's own call site is 0x3191850: `call 0x143194d80` then `call 0x143139380`, with
//   rdx = (tempo interface - 0x40), r8 = context->slot(0xd0)(), and the bpm in xmm3.
//
// THE FLOAT IS IN XMM3, AND THAT IS THE WHOLE ABI TRAP. A positional reading of
// `(void*, void*, void*, float)` puts the float in xmm0. Measured consequence of getting this wrong:
// an earlier setter call returned success and produced exactly 1 BPM, which is 60.0/max(1.0, 0.0) --
// the value that reached xmm2 was 0.0. So the C++ signature below deliberately carries FOUR floats
// and passes three zeroes before the bpm, which is what lands it in xmm3.

#ifndef CUBASE_TEMPO_NATIVE_CTOR_RVA
#define CUBASE_TEMPO_NATIVE_CTOR_RVA 0x3194d80
#endif
static const size_t tempoNativeCtorRva=CUBASE_TEMPO_NATIVE_CTOR_RVA;
static const size_t tempoNativeApplyRva=0x3139380;
static const size_t tempoNativeAllocRva=0x4c2850c;
static const size_t tempoNativePrimaryVtableRva=0x60faa50;
static const size_t tempoNativeSecondaryVtableRva=0x60fab58;
static const size_t tempoNativeObjectSize=0x40;
static const size_t tempoNativeContextAuxSlot=0xd0/8;
static_assert(tempoNativeCtorRva==0x3194d80,"tempo command constructor");
static_assert(tempoNativeApplyRva==0x3139380,"tempo command apply");
static_assert(tempoNativePrimaryVtableRva==0x60faa50,"MSetTempoCommand primary vtable");
static_assert(tempoNativeObjectSize==0x40,"MSetTempoCommand object size");
// `_purecall`. Pinned because a vtable slot whose entry IS this thunk must never be called: the C++
// runtime terminates the process, so an unmeasured virtual call on such a slot is not "risky", it is
// a guaranteed crash. Measured cost of not having this guard: the first preflight of this operation
// reported `can_build: true` for `context slot 0xd0`, whose entry is exactly this address.
//
// The two ADJACENT thunks (0x4c4da38, 0x4c4da3e) are `__std_exception_copy` and
// `__std_exception_destroy`, NOT purecall. Treating all three as one would refuse paths that are
// fine, so the pin is this single address and the neighbours are named only to keep them distinct.
static const size_t tempoNativePurecallRva=0x4c4da32;
static_assert(tempoNativePurecallRva==0x4c4da32,"VCRUNTIME140 _purecall import thunk");
// The image's own table of IIDs: 96+ records of 24 bytes starting here. Located by exact byte search
// for six IIDs this repository already uses (all six land in 0x74ed9a8..0x74edc78 at stride 0x18),
// and the stride matches the `static_assert(sizeof(NativePluginUID)==24)` the plugin probe carries.
static const size_t tempoNativeIidTableRva=0x74ed9a8;
static const size_t tempoNativeIidRecordSize=24;
static_assert(tempoNativeIidRecordSize==24,"native UID record size");

// One durable line naming the record being resolved, written BEFORE the broker is asked.
//
// WHY A STAGE LOG AND NOT A RETURN CODE. The first full sweep of this table WEDGED the mailbox:
// `bridge.busy_stale_recovered` fired, the host stayed alive and responding, and nothing was ever
// answered -- so there is no reply to carry a reason. Measured, the only way to attribute a hang is
// for the work to have written down where it got to, and the last line names the record that hung.
// One line per record, `_commit`ed, is the cheapest thing that makes the next attempt self-diagnosing.
static void tempoNativeStage(const char* name,int index){
    FILE* log=nullptr;wchar_t path[1024];
    swprintf_s(path,L"%lsservice-multi-bridge.jsonl",bridgeDir);
    _wfopen_s(&log,path,L"ab");
    if(!log)return;
    fprintf(log,"{\"pid\":%lu,\"thread\":%lu,\"process\":\"Cubase15.exe\",\"event\":"
                "\"bridge.stage\",\"result\":%d,\"iid\":\"tempo_native:%s\","
                "\"caller_host_rva\":\"0x0\"}\n",
            (unsigned long)GetCurrentProcessId(),(unsigned long)GetCurrentThreadId(),index,name);
    fflush(log);_commit(_fileno(log));fclose(log);
}

// Read everything the apply path would depend on WITHOUT calling anything unmeasured.
static void inspectTempoNative(FILE* f,const char* argument){
    bool apply=false,auxFromContext=false;double requested=0;
    if(argument&&*argument){
        // `aux=context` supplies the command's `+0x30` from the edit context ITSELF instead of from
        // `context->slot(0xd0)`. That slot IS `_purecall` on this object (measured), so the host's own
        // expression cannot be evaluated here -- but re-reading the command's execute (0x3194e20) shows
        // the aux is only ever used for two slots, 0xe8 and 0xf8, and BOTH are implemented on the edit
        // context's vtable 0x60f26b0 (the purecall slots there are 19/23/24/25/26/27/32/34, so 29 and
        // 31 are real functions). The host writes it the other way only because ITS second argument is
        // a different object. Whether that reasoning holds is decided by the guard below, not by it.
        auxFromContext=strstr(argument,"aux=context")!=nullptr;
        // `bpm=` is required ONLY by the mutating form. Requiring it for any non-empty argument made
        // every read-only variant fail with `invalid_request_or_bpm_out_of_range` -- measured: the
        // whole 128-record range sweep came back `ok:true` with every field absent, which reads like
        // an empty table rather than like a refusal. The reply said `ok`; only reading the FIELDS
        // showed nothing had run.
        apply=strstr(argument,"apply=1")!=nullptr;
        if(apply){
            const char* marker=strstr(argument,"bpm=");
            int consumed=0;
            if(!marker||sscanf_s(marker+4,"%lf%n",&requested,&consumed)!=1){
                controlError(f,"invalid_request_or_bpm_out_of_range");return;
            }
            // The digit run must end the payload OR be followed by another section. Requiring
            // end-of-string is the THIRD time in this file that a strict terminator broke a
            // multi-section payload: measured, `apply=1:bpm=120:aux=context` was refused with
            // `invalid_request_or_bpm_out_of_range` while every part of it was valid, and the refusal
            // reads like a bad value rather than like a parser that only accepts one section.
            const char tail=marker[4+consumed];
            if(tail!=0&&tail!=':'){
                controlError(f,"invalid_request_or_bpm_out_of_range");return;
            }
            if(!_finite(requested)||requested<6.0||requested>60000.0){
                controlError(f,"invalid_request_or_bpm_out_of_range");return;
            }
        }
    }
    auto moduleBase=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    // The tempo target, resolved uniquely by the same finder the write path uses.
    size_t interfaceVtableRva=0,spbOffset=0;float before=0;int matches=0;
    BridgeUnknown* tempo=objectProbeFindTempoInterface(project,moduleBase,&interfaceVtableRva,
                                                       &before,&spbOffset,&matches);
    if(matches!=1||!tempo){
        fprintf(f,"\"ok\":false,\"error\":\"tempo_target_not_unique\",\"matches\":%d}",matches);
        if(tempo)tempo->release();
        project->release();
        return;
    }
    // The edit aggregate, acquired exactly as `create_track_factory` acquires it (proven live).
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    BridgeUnknown* edit=nullptr;
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,
                                  reinterpret_cast<void**>(&edit))!=OK||!edit){
        tempo->release();project->release();
        controlError(f,"edit_aggregate_unavailable");
        return;
    }
    // The edit CONTEXT. It is the object the second predicate ("MContext") is satisfied by, and the
    // host obtains it the same way `create_track_factory` does.
    using Context=BridgeUnknown*(*)(void*,void*);
    BridgeUnknown* context=slot<Context>(project,16)(project,nullptr);
    if(!context){
        edit->release();tempo->release();project->release();
        controlError(f,"root_edit_context_unavailable");
        return;
    }
    auto vtableOf=[&](void* object,size_t* out){
        *out=0;void* vtable=nullptr;
        if(!nativePointerAt(object,0,&vtable)||!vtable)return false;
        auto bytes=reinterpret_cast<unsigned char*>(vtable);
        if(bytes<moduleBase||(size_t)(bytes-moduleBase)>=0x8000000)return false;
        *out=(size_t)(bytes-moduleBase);return true;
    };
    size_t editVtable=0,contextVtable=0,tempoVtable=0;
    vtableOf(edit,&editVtable);
    vtableOf(context,&contextVtable);
    vtableOf(tempo,&tempoVtable);
    int32_t editMode=0;
    {
        auto p=reinterpret_cast<unsigned char*>(edit)+0x20;
        if(readableNative(p,sizeof(editMode)))memcpy(&editMode,p,sizeof(editMode));
    }
    // The one call the apply path needs that has never been measured: context slot 0xd0. It is NOT
    // made in the preflight -- only its vtable ENTRY is read, so a null or unreadable slot is a
    // refusal rather than a call into whatever happens to be there.
    void* auxEntry=nullptr;
    size_t auxEntryRva=0;
    if(contextVtable){
        if(nativePointerAt(moduleBase+contextVtable,tempoNativeContextAuxSlot*sizeof(void*),
                           &auxEntry)&&auxEntry){
            auto bytes=reinterpret_cast<unsigned char*>(auxEntry);
            if(bytes>=moduleBase&&(size_t)(bytes-moduleBase)<0x8000000)
                auxEntryRva=(size_t)(bytes-moduleBase);
        }
    }
    fprintf(f,"\"ok\":true,\"read_only\":%s,\"preflight\":true,"
              "\"ctor_rva\":\"%zx\",\"apply_rva\":\"%zx\",\"alloc_rva\":\"%zx\","
              "\"primary_vtable_rva\":\"%zx\",\"secondary_vtable_rva\":\"%zx\","
              "\"object_size\":%d,"
              "\"edit_vtable_rva\":\"%zx\",\"edit_mode\":%d,"
              "\"context_vtable_rva\":\"%zx\",\"context_aux_slot\":%d,"
              "\"context_aux_slot_entry_rva\":",
            apply?"false":"true",tempoNativeCtorRva,tempoNativeApplyRva,tempoNativeAllocRva,
            tempoNativePrimaryVtableRva,tempoNativeSecondaryVtableRva,(int)tempoNativeObjectSize,
            editVtable,(int)editMode,contextVtable,(int)tempoNativeContextAuxSlot);
    if(auxEntryRva)fprintf(f,"\"%zx\"",auxEntryRva);else fputs("null",f);
    fprintf(f,",\"context_aux_slot_is_purecall\":%s,\"purecall_rva\":\"%zx\","
              "\"tempo_vtable_rva\":\"%zx\",\"tempo_spb_offset\":\"%zx\",\"before_bpm\":%.9g,"
              "\"float_register\":\"xmm3\","
              "\"unmeasured_calls\":[\"context slot 0xd0\",\"apply 0x3139380\"],"
              "\"borrowed\":[\"tempo object\",\"context slot 0xd0 result\"],"
              "\"owned\":[\"edit aggregate\",\"edit context\"],",
            auxEntryRva==tempoNativePurecallRva?"true":"false",tempoNativePurecallRva,
            tempoVtable,spbOffset,before>0?60.0/(double)before:0.0);

    // ---- SEARCH FOR THE OBJECT THE HOST ACTUALLY PASSES --------------------------------------
    //
    // The host's second argument must be an object that (a) answers the session-runtime IID, (b) says
    // yes to the class predicate "MContext", and (c) has a REAL slot 0xd0 -- because that slot is what
    // supplies the command's `+0x30`. Measured: the edit context from `project slot16` satisfies (b)
    // but its slot 0xd0 IS `_purecall`, so it is not the object the host uses.
    //
    // Only benign calls are made here: `query` (slot 0) and the class predicate (slot 7), which is
    // exactly how the host itself tests a candidate at 0x31918da. Slot 0xd0 is never called -- only
    // its vtable ENTRY is read and compared against the purecall thunk.
    using Pred=bool(*)(void*,const char*,bool);
    unsigned char runtimeIid[16]={0};
    const bool runtimeIidReadable=readableNative(moduleBase+0x7794438,sizeof(runtimeIid));
    if(runtimeIidReadable)memcpy(runtimeIid,moduleBase+0x7794438,sizeof(runtimeIid));
    fputs("\"context_candidates\":[",f);
    int candidatesTested=0,candidatesMatching=0,candidatesUsable=0,candidatesEmitted=0;
    bool contextSearchTruncated=false;
    if(runtimeIidReadable){
        using Iterator=BridgeUnknown*(*)(void*);
        using End=bool(*)(void*);
        using Next=BridgeUnknown*(*)(void*);
        BridgeUnknown* root=nullptr;
        if(project->query(genericEventID,reinterpret_cast<void**>(&root))==OK&&root){
            BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
            if(iterator){
                // The project itself, then every top-level object and its elements: the same bounded
                // two-level walk the tempo finder uses.
                BridgeUnknown* owners[128];int ownerCount=0;
                owners[ownerCount++]=project;
                while(ownerCount<128&&!slot<End>(iterator,4)(iterator)){
                    BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
                    if(!child)break;
                    owners[ownerCount++]=child;
                }
                for(int i=0;i<ownerCount;++i){
                    // "level" says where the object came from, so a hit is reproducible.
                    for(int level=0;level<2;++level){
                        BridgeUnknown* owner=owners[i];
                        BridgeUnknown* elementRoot=nullptr;
                        if(level==0){
                            if(!owner)continue;
                        }else{
                            if(owner->query(genericEventID,
                                            reinterpret_cast<void**>(&elementRoot))!=OK||
                               !elementRoot)continue;
                        }
                        BridgeUnknown* elementIterator=nullptr;
                        if(level==1){
                            elementIterator=slot<Iterator>(elementRoot,28)(elementRoot);
                            if(!elementIterator){elementRoot->release();continue;}
                        }
                        int elementIndex=0;
                        do{
                            if(candidatesEmitted>=24){contextSearchTruncated=true;break;}
                            BridgeUnknown* subject=owner;
                            if(level==1){
                                if(elementIndex>=16){contextSearchTruncated=true;break;}
                                subject=slot<Next>(elementIterator,3)(elementIterator);
                                if(!subject)break;
                                ++elementIndex;
                            }
                            if(!subject){if(level==0)break;else continue;}
                            BridgeUnknown* hit=nullptr;
                            if(subject->query(runtimeIid,reinterpret_cast<void**>(&hit))==OK&&hit){
                                ++candidatesTested;
                                bool isContext=slot<Pred>(hit,7)(hit,"MContext",true);
                                if(isContext){
                                    ++candidatesMatching;
                                    size_t hitVtable=0;vtableOf(hit,&hitVtable);
                                    void* slotEntry=nullptr;size_t slotEntryRva=0;
                                    if(hitVtable&&nativePointerAt(moduleBase+hitVtable,
                                           tempoNativeContextAuxSlot*sizeof(void*),&slotEntry)&&
                                       slotEntry){
                                        auto bytes=reinterpret_cast<unsigned char*>(slotEntry);
                                        if(bytes>=moduleBase&&
                                           (size_t)(bytes-moduleBase)<0x8000000)
                                            slotEntryRva=(size_t)(bytes-moduleBase);
                                    }
                                    const bool usable=slotEntryRva&&
                                        slotEntryRva!=tempoNativePurecallRva;
                                    if(usable)++candidatesUsable;
                                    if(candidatesEmitted<24){
                                        if(candidatesEmitted)fputc(',',f);
                                        fprintf(f,"{\"level\":%d,\"owner_index\":%d,"
                                                  "\"element_index\":%d,\"vtable_rva\":\"%zx\","
                                                  "\"slot_d0_entry_rva\":",
                                                level,i,elementIndex,hitVtable);
                                        if(slotEntryRva)fprintf(f,"\"%zx\"",slotEntryRva);
                                        else fputs("null",f);
                                        fprintf(f,",\"slot_d0_is_purecall\":%s,\"usable\":%s}",
                                                slotEntryRva==tempoNativePurecallRva?"true":"false",
                                                usable?"true":"false");
                                        ++candidatesEmitted;
                                    }else contextSearchTruncated=true;
                                }
                                hit->release();
                            }
                            if(level==0)break;
                        }while(true);
                        if(elementIterator)elementIterator->release();
                        if(elementRoot)elementRoot->release();
                    }
                }
                iterator->release();
            }
            root->release();
        }
    }
    fprintf(f,"],\"context_candidates_tested\":%d,\"context_candidates_matching\":%d,"
              "\"context_candidates_usable\":%d,\"context_search_truncated\":%s,"
              "\"runtime_iid_readable\":%s",
            candidatesTested,candidatesMatching,candidatesUsable,
            contextSearchTruncated?"true":"false",runtimeIidReadable?"true":"false");

    // ---- SWEEP THE IMAGE'S OWN IID TABLE THROUGH THE BROKER -----------------------------------
    //
    // The MContext is NOT in the project's object graph (measured: 18 objects tested, none matches
    // the predicate). The host obtains it from elsewhere, and the most likely elsewhere is the
    // BROKER -- the same mechanism that produces the edit aggregate from `editAggregateID`, which is
    // proven live. So rather than guessing an IID, this walks the image's OWN table of IIDs.
    //
    // THE TABLE IS REAL AND ITS SHAPE IS MEASURED. Six IIDs this repository already uses were located
    // by exact byte search and every one lands in `.data` 0x74ed9a8..0x74edc78, stepping by exactly
    // 0x18 -- and `plugins-v2/plugin_insert_probe.inc:3-4` already carries
    // `static_assert(sizeof(NativePluginUID)==24)` for that layout. The 8 trailing bytes of each
    // record are NOT a name (they are one shared pointer, 0x5dec5b8, in 95 of 96 records), so the
    // records have to be RESOLVED rather than read: each GUID is offered to the broker, and only the
    // ones that come back are examined.
    //
    // Only proven calls plus pointer reads: `broker->slot3` (the query `currentProjectOwned` uses),
    // the class predicate at slot 7 (how the host itself tests a candidate at 0x31918da), and a read
    // of the slot-0xd0 vtable entry. Slot 0xd0 is NEVER called.
    fputs(",\"broker_context_candidates\":[",f);
    int brokerTested=0,brokerResolved=0,brokerMatching=0,brokerUsable=0,brokerEmitted=0;
    int brokerRecordsSeen=0;
    // The sweep is RANGE-LIMITED, and the range comes from the caller. Measured reason: one full pass
    // hung the mailbox, and a hang costs a deploy to recover -- so a caller must be able to walk the
    // table in windows small enough that a single hang is attributable, rather than in one call that
    // can only say "something in here".
    int fromIndex=0,toIndex=128;
    if(argument){
        const char* from=nullptr;const char* to=nullptr;
        if((from=strstr(argument,"iid_from="))!=nullptr)fromIndex=atoi(from+9);
        if((to=strstr(argument,"iid_to="))!=nullptr)toIndex=atoi(to+7);
        if(fromIndex<0)fromIndex=0;
        if(toIndex>128)toIndex=128;
        if(toIndex<=fromIndex)toIndex=fromIndex+1;
    }
    fprintf(f,"\"iid_from\":%d,\"iid_to\":%d,",fromIndex,toIndex);
    for(int index=fromIndex;index<toIndex;++index){
        const size_t recordRva=tempoNativeIidTableRva+(size_t)index*tempoNativeIidRecordSize;
        unsigned char guid[16]={0};
        if(!readableNative(moduleBase+recordRva,sizeof(guid)))break;
        memcpy(guid,moduleBase+recordRva,sizeof(guid));
        ++brokerRecordsSeen;
        // THE PARENTHESES ARE LOAD-BEARING. In C++ `!=` binds TIGHTER than `&`, so
        // `guid[7]&0xF0!=0x40` parses as `guid[7] & (0xF0!=0x40)`, i.e. `guid[7] & 1`. Measured cost
        // of writing it the Python way: the sweep terminated after TWO records and reported
        // `broker_iids_tested: 2`, which reads exactly like "the table is not there" -- the
        // instrument-failure-looks-like-a-negative pattern this repository keeps paying for. The
        // prototype in find_iid_table.py is Python, where `&` does bind tighter, so a direct port
        // inverts the meaning.
        const bool shaped=(guid[7]&0xF0)==0x40&&(guid[8]&0xC0)==0x80;
        if(!shaped){
            unsigned char next[16]={0};
            if(!readableNative(moduleBase+recordRva+tempoNativeIidRecordSize,sizeof(next)))break;
            memcpy(next,moduleBase+recordRva+tempoNativeIidRecordSize,sizeof(next));
            const bool nextShaped=(next[7]&0xF0)==0x40&&(next[8]&0xC0)==0x80;
            if(!nextShaped)break;
            continue;
        }
        BridgeUnknown* resolved=nullptr;
        tempoNativeStage("iid_query_begin",index);
        const Result r=slot<Lookup>(liveBroker,3)(liveBroker,guid,
                                                  reinterpret_cast<void**>(&resolved));
        tempoNativeStage("iid_query_done",index);
        ++brokerTested;
        if(r!=OK||!resolved){
            if(resolved)resolved->release();
            continue;
        }
        ++brokerResolved;
        // NO CLASS PREDICATE HERE, and that is a measured decision rather than an omission.
        //
        // The predicate at slot 7 is safe on the 18 objects the project graph hands out -- it was
        // called on all of them without incident. Called on an object that came back from the BROKER
        // for an arbitrary IID it WEDGES the mailbox: measured, the sweep hung immediately after
        // index 0's successful query, with the stage log's last two lines being
        // `iid_query_begin`/`iid_query_done` and nothing after, so the predicate was the next call.
        // The repository already warns that a predicate on the wrong object gives a confidently wrong
        // answer; this shows it can also never return.
        //
        // Identity is therefore established WITHOUT calling the object: its vtable RVA, and whether
        // the vtable's slot 0xd0 entry is a real function or `_purecall`. The host's second argument
        // must have a REAL slot 0xd0, so a resolved object whose 0xd0 is purecall is excluded and the
        // rest are the candidate set -- decided by pointer reads alone.
        {
            size_t hitVtable=0;vtableOf(resolved,&hitVtable);
            tempoNativeStage("iid_vtable_read",index);
            void* slotEntry=nullptr;size_t slotEntryRva=0;
            if(hitVtable&&nativePointerAt(moduleBase+hitVtable,
                   tempoNativeContextAuxSlot*sizeof(void*),&slotEntry)&&slotEntry){
                auto bytes=reinterpret_cast<unsigned char*>(slotEntry);
                if(bytes>=moduleBase&&(size_t)(bytes-moduleBase)<0x8000000)
                    slotEntryRva=(size_t)(bytes-moduleBase);
            }
            const bool usable=slotEntryRva&&slotEntryRva!=tempoNativePurecallRva;
            if(usable)++brokerUsable;
            if(usable){
                if(brokerEmitted<24){
                    if(brokerEmitted)fputc(',',f);
                    fprintf(f,"{\"table_index\":%d,\"iid_rva\":\"%zx\",\"iid_hex\":\"",index,recordRva);
                    for(int i=0;i<16;++i)fprintf(f,"%02x",guid[i]);
                    fprintf(f,"\",\"vtable_rva\":\"%zx\",\"slot_d0_entry_rva\":",hitVtable);
                    if(slotEntryRva)fprintf(f,"\"%zx\"",slotEntryRva);else fputs("null",f);
                    fprintf(f,",\"slot_d0_is_purecall\":%s,\"usable\":%s}",
                            slotEntryRva==tempoNativePurecallRva?"true":"false",
                            usable?"true":"false");
                    ++brokerEmitted;
                }else contextSearchTruncated=true;
            }
        }
        resolved->release();
    }
    fprintf(f,"],\"broker_iids_tested\":%d,\"broker_iids_resolved\":%d,"
              "\"broker_contexts_matching\":%d,\"broker_contexts_usable\":%d,"
              "\"broker_emitted\":%d,\"iid_table_rva\":\"%zx\",\"iid_record_size\":%d,"
              "\"iid_records_seen\":%d,\"sweep_ran\":%s,"
              // NO TRAILING COMMA: the `aux_mode` emitter at :444 opens with `,` and nothing between
              // here and there writes anything, so a comma here emits `...object",,"aux_mode"` --
              // invalid JSON. `marker_commands.inc:1145`+`:1152` is the same defect and it DID reach
              // a caller, producing the `cycle_marker_locate` reply that was not valid JSON. This one
              // is latent (the live caller returns earlier), which is exactly why it is worth fixing
              // now rather than diagnosing later.
              "\"broker_identity_method\":\"vtable RVA + slot 0xd0 entry, no call on the object\"",
            brokerTested,brokerResolved,brokerMatching,brokerUsable,brokerEmitted,
            tempoNativeIidTableRva,(int)tempoNativeIidRecordSize,brokerRecordsSeen,
            brokerTested>=32?"true":"false");
    const bool slotD0Usable=auxEntryRva!=0&&auxEntryRva!=tempoNativePurecallRva;
    // With `aux=context` the command needs no MContext at all, so the search results stop being a
    // precondition. That is the whole point of the simplification: the blocker was never the command,
    // it was the host's choice of source for one field.
    const bool canBuild=contextVtable!=0&&(slotD0Usable||auxFromContext);
    fprintf(f,",\"aux_mode\":\"%s\",\"slot_d0_usable\":%s",
            auxFromContext?"context_itself":"context_slot_d0",slotD0Usable?"true":"false");
    if(!canBuild){
        fprintf(f,",\"can_build\":false,\"why\":\"%s\"}",
                contextVtable==0
                  ?"the edit context has no readable vtable, so no aux source is available"
                  :"the edit context's slot 0xd0 is VCRUNTIME140!_purecall and `aux=context` was not "
                   "requested, so the command could not be constructed with the host's own argument");
        context->release();edit->release();tempo->release();project->release();
        return;
    }
    fputs(",\"can_build\":true",f);
    if(!apply){
        fputs(",\"note\":\"preflight only; pass apply=1:bpm=<value> to build and apply\"}",f);
        context->release();edit->release();tempo->release();project->release();
        return;
    }
    // ---- the mutation ------------------------------------------------------------------------
    wchar_t journalPath[1024];
    swprintf_s(journalPath,L"%lstempo-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){
        context->release();edit->release();tempo->release();project->release();
        controlError(f,"journal_unavailable");
        return;
    }
    fprintf(journal,"{\"request\":0,\"phase\":\"native_before\",\"edit_vtable_rva\":\"%zx\","
                    "\"context_aux_entry_rva\":\"%zx\",\"before_bpm\":%.9g,\"requested_bpm\":%.9g}\n",
            editVtable,auxEntryRva,before>0?60.0/(double)before:0.0,requested);
    fflush(journal);_commit(_fileno(journal));
    using Mode=Result(*)(void*,int32_t);
    using SlotAux=void*(*)(void*);
    using Alloc=void*(*)(size_t);
    using Ctor=void*(*)(void*,void*,void*,float,float,float,float);
    using Apply=void(*)(void*,void*);
    const Result mode=slot<Mode>(edit,3)(edit,0);
    void* aux=nullptr;
    if(auxFromContext)aux=context;                                     // borrowed either way
    else aux=slot<SlotAux>(context,(int)tempoNativeContextAuxSlot)(context);
    // THE GUARD BEFORE THE CALL, not after. Whatever `aux` turned out to be, the command's execute is
    // going to call its slots 0xe8 and 0xf8, so BOTH entries are read first and a `_purecall` on
    // either refuses the whole attempt. This is the check whose absence, on slot 0xd0, is the reason
    // the host's own expression cannot be used here.
    size_t auxVtable=0,auxE8=0,auxF8=0;
    vtableOf(aux,&auxVtable);
    if(auxVtable){
        void* entry=nullptr;
        if(nativePointerAt(moduleBase+auxVtable,0xe8,&entry)&&entry){
            auto bytes=reinterpret_cast<unsigned char*>(entry);
            if(bytes>=moduleBase&&(size_t)(bytes-moduleBase)<0x8000000)
                auxE8=(size_t)(bytes-moduleBase);
        }
        entry=nullptr;
        if(nativePointerAt(moduleBase+auxVtable,0xf8,&entry)&&entry){
            auto bytes=reinterpret_cast<unsigned char*>(entry);
            if(bytes>=moduleBase&&(size_t)(bytes-moduleBase)<0x8000000)
                auxF8=(size_t)(bytes-moduleBase);
        }
    }
    const bool auxSafe=aux&&auxVtable&&auxE8&&auxF8&&auxE8!=tempoNativePurecallRva&&
                       auxF8!=tempoNativePurecallRva;
    fprintf(f,",\"aux_source\":\"%s\",\"aux_vtable_rva\":\"%zx\",\"aux_slot_e8_rva\":",
            auxFromContext?"edit_context_itself":"context_slot_d0",auxVtable);
    if(auxE8)fprintf(f,"\"%zx\"",auxE8);else fputs("null",f);
    fputs(",\"aux_slot_f8_rva\":",f);
    if(auxF8)fprintf(f,"\"%zx\"",auxF8);else fputs("null",f);
    fprintf(f,",\"aux_slots_safe\":%s",auxSafe?"true":"false");
    if(!auxSafe){
        fputs(",\"applied\":false,\"error\":\"aux_slots_not_callable\"}",f);
        fclose(journal);
        context->release();edit->release();tempo->release();project->release();
        return;
    }
    auto alloc=reinterpret_cast<Alloc>(moduleBase+tempoNativeAllocRva);
    auto ctor=reinterpret_cast<Ctor>(moduleBase+tempoNativeCtorRva);
    auto applyFn=reinterpret_cast<Apply>(moduleBase+tempoNativeApplyRva);
    auto tempoBase=reinterpret_cast<unsigned char*>(tempo)-spbOffset+objectProbeTempoEventSpbOffset;
    void* command=nullptr;
    int built=0;
    if(aux&&tempoBase){
        auto memory=alloc(tempoNativeObjectSize);
        if(memory){++built;command=ctor(memory,tempoBase,aux,0.0f,0.0f,0.0f,(float)requested);}
    }
    if(built&&command)applyFn(edit,command);
    // Verified the same way the direct store is: the target is RESOLVED AGAIN from the project and
    // read through that second pointer, and both must land on the same address.
    float after=0;int verifyMatches=0;size_t verifyVtable=0,verifyOffset=0;
    BridgeUnknown* verify=objectProbeFindTempoInterface(project,moduleBase,&verifyVtable,&after,
                                                        &verifyOffset,&verifyMatches);
    const bool sameObject=verify&&
        (reinterpret_cast<unsigned char*>(verify)-verifyOffset)==
        (reinterpret_cast<unsigned char*>(tempo)-spbOffset);
    const bool accepted=built!=0&&command&&sameObject&&verifyMatches==1&&_finite(after);
    float finalValue=after;
    if(!accepted){
        // The command path may or may not have written anything. Put the field back through the path
        // that is known to work, so a failed native attempt cannot leave a half-changed tempo.
        auto store=reinterpret_cast<unsigned char*>(tempo)+spbOffset;
        MEMORY_BASIC_INFORMATION region={};
        if(VirtualQuery(store,&region,sizeof(region))&&region.State==MEM_COMMIT&&
           !(region.Protect&(PAGE_NOACCESS|PAGE_GUARD|PAGE_READONLY))){
            memcpy(store,bridgeTrivialBytes(&before),sizeof(before));
        }
        float restored=0;
        if(readableNative(store,sizeof(restored)))memcpy(&restored,store,sizeof(restored));
        finalValue=restored;
    }
    if(verify)verify->release();
    fprintf(journal,"{\"request\":0,\"phase\":\"native_complete\",\"edit_mode_result\":%d,"
                    "\"aux_present\":%s,\"built\":%d,\"command_present\":%s,\"accepted\":%s,"
                    "\"after_spb\":%.9g,\"final_spb\":%.9g,\"verify_matches\":%d}\n",
            (int)mode,aux?"true":"false",built,command?"true":"false",accepted?"true":"false",
            (double)after,(double)finalValue,verifyMatches);
    fclose(journal);
    context->release();edit->release();tempo->release();project->release();
    if(!accepted){
        // The command object is deliberately NOT freed on the failure path. `apply` may already have
        // taken ownership of it, and the exact ownership rule for this constructor is not established;
        // a 0x40-byte leak in a diagnostic path is a smaller risk than a double free, and that choice
        // is stated rather than hidden.
        controlError(f,(_finite(finalValue)&&fabs(finalValue-before)<1e-6f)
                       ?"native_command_failed_compensated"
                       :"native_command_failed_and_compensation_failed");
        return;
    }
    fprintf(f,"\"ok\":true,\"native_command_applied\":true,\"edit_mode_result\":%d,"
              "\"built\":1,\"before_bpm\":%.9g,\"after_bpm\":%.9g,"
              "\"verification\":\"re_resolved_interface_read_at_the_same_address\","
              "\"undo_kind\":\"native_history_pending_caller_check\","
              "\"cubase_history_undo_verified\":false,\"project_saved\":false}",
            (int)mode,before>0?60.0/(double)before:0.0,after>0?60.0/(double)after:0.0);
}
