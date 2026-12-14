#include "bridge-edit-ambient.hpp"
#include <vector>
#include <string>
// Create a track through the ROOT FACTORY, by type string -- the route that bypasses the dialog.
//
// WHY THIS EXISTS: `AddTrack|Instrument` DOES NOT CREATE A TRACK. It opens Cubase's 添加轨道 dialog
// and waits. Measured: the command answered `queued: true`, no channel appeared, the undo history
// stayed empty, and a top-level window titled 添加轨道 was open afterwards. `dialog_controls_helper.py`
// then found that window has no addressable controls, so it cannot be driven. Every "AddTrack" style
// command in that observed Instrument path did not itself complete creation; this is not a claim
// about every AddTrack command or version.
//
// THE ROUTE THAT WORKS is the one `track_create_probe.inc` already uses live and verifiably:
//
//     created = slot<Factory>(project, 17)(project, "<type>");
//
// One string argument. Everything after it -- QI for `genericEventID` and `trackCompatibleID`,
// rename through slot 11, `slot<Add>(edit,5)(edit, context, created)`, `bridge_edit::submit(edit,
// project, label)`, then the project's OWN undo through `slot<Flag>(history,5)` -- is type-independent.
// `track_create_probe.inc` proves the whole chain for `"folder"`, and `domain-c-instrument-plan.md`
// establishes the instrument type string from the binary: `"Instrument"` at RVA `0x5e02520`,
// registered as a `"Track Class"` by `0x25ef490` with factory callback `0x25ef240`.
//
// WHY THE TYPE STRING IS NOT GUESSED. A wrong string makes the factory return null before
// `operator new`, so it is harmless but silent -- and this repository has already lost a whole
// investigation to a probe that reported a clean negative while measuring the wrong object. The
// string comes from the registration site in the pinned image, not from a list of plausible words.
//
// WHY THIS IS MORE DANGEROUS THAN THE FOLDER PROBE, and how that is handled. `domain-c` §7 U8: the
// instrument factory EAGERLY BUILDS a `VstInstrumentChannel` with a 0x9658-byte container and
// resolves `"All MIDI Inputs"`. Unlike `"folder"`, it must NOT be assumed side-effect-free. So the
// detachment check the folder probe performs is repeated here verbatim and the run ABORTS before
// renaming anything if the project's top-level enumeration, the history top, the inhibition flag or
// the current-project identity moved.
//
// The undo is the project's OWN (`history slot 5`), not an `Edit|Undo` dispatch, and it is gated on
// the history top being an entry this run owns and whose LABEL it set -- so the observed label gates reject undoing
// a differently labelled current edit under these observed identity/history gates. This is not
// a full human-concurrency proof. That distinction is the reason the folder probe uses it and this
// copy keeps it.
//
// WIRE: create_track_factory:<type>            e.g. create_track_factory:Instrument
//       create_track_factory:<type>:keep       leave it in place instead of undoing

static const char* const trackFactoryAllowedTypes[]={"folder","Instrument","instrument","MIDI",
                                                     "Drum","Sampler","Group Channel","FX Channel","Audio","Marker"};
static const int trackFactoryAllowedCount=10;

static bool trackFactoryTypeAllowed(const char* type){
    if(!type||!*type)return false;
    for(int index=0;index<trackFactoryAllowedCount;++index){
        if(!strcmp(type,trackFactoryAllowedTypes[index]))return true;
    }
    return false;
}

// A bounded count of the project's top-level objects, with pointer identity for one expected object.
// Copied from the folder probe's shape: `total` catches an object added behind our back, `identity`
// catches whether the object we asked about is present, `complete` says whether the walk finished --
// and an incomplete walk is reported as incomplete rather than as a count.
struct TrackFactoryCensus { int total=0,identity=0,named=0,usable=0; bool complete=false; };

static TrackFactoryCensus trackFactoryCensus(BridgeUnknown* project,const wchar_t* name,
                                             BridgeUnknown* expected){
    using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);
    TrackFactoryCensus result;BridgeUnknown* root=nullptr;
    if(project->query(genericEventID,reinterpret_cast<void**>(&root))!=OK||!root){
        if(root)root->release();return result;
    }
    BridgeUnknown* iterator=slot<Iterator>(root,28)(root);
    if(!iterator){root->release();return result;}
    int visited=0;bool valid=true;
    while(visited<512&&!slot<End>(iterator,4)(iterator)){
        ++visited;
        BridgeUnknown* child=slot<Next>(iterator,3)(iterator);
        if(!child){valid=false;break;}
        BridgeUnknown *event=nullptr,*track=nullptr;
        Result er=child->query(genericEventID,reinterpret_cast<void**>(&event));
        Result tr=child->query(trackCompatibleID,reinterpret_cast<void**>(&track));
        if(er!=OK||!event)valid=false;
        if(er==OK&&event&&tr==OK&&track){
            ++result.total;
            wchar_t text[256]={};
            if(copiedEventName(event,text)){
                if(name&&!wcscmp(text,name))++result.named;
                if(trackNameIsProbeHost(text))++result.usable;
            }else valid=false;
            // Pointer identity, not a display name: the user renamed the retained track once and a
            // name-based check went stale without anything being wrong.
            if(expected&&event==expected)++result.identity;
        }
        if(event)event->release();
        if(track)track->release();
    }
    result.complete=valid&&slot<End>(iterator,4)(iterator);
    iterator->release();root->release();return result;
}

struct TrackFactoryCommonOptions {const std::vector<std::wstring>*names=nullptr;bool(*fresh)(void*)=nullptr;void*context=nullptr;bool(*preflight)(void*,BridgeUnknown*)=nullptr;bool(*verify)(void*,BridgeUnknown*,const std::vector<BridgeUnknown*>&,const std::vector<std::wstring>&,bool)=nullptr;void(*emitObservation)(FILE*,void*)=nullptr;bool(*configureDetached)(void*,BridgeUnknown*)=nullptr;const std::vector<std::string>*types=nullptr;};   // build 46: per-item factory type (mixed kinds)
static void trackFactoryEmitWide(FILE*f,const wchar_t*text){if(!text){fputs("null",f);return;}fputc('"',f);for(const wchar_t*c=text;*c;++c){if(*c=='"'||*c=='\\'){fputc('\\',f);fputc((char)*c,f);}else if(*c>=32&&*c<127)fputc((char)*c,f);else fprintf(f,"\\u%04x",(unsigned)*c);}fputc('"',f);}

static void createTrackFactory(FILE* f,unsigned long long id,const char* argument,const TrackFactoryCommonOptions*options=nullptr){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Factory=BridgeUnknown*(*)(void*,const char*);
    using Context=BridgeUnknown*(*)(void*,void*);
    using Mode=Result(*)(void*,int32_t);
    using Rename=Result(*)(void*,void*,const wchar_t*,void*);
    using Add=Result(*)(void*,void*,void*);
    using Submit=void(*)(void*,void*,const wchar_t*);
    using Entry=void*(*)(void*);
    using Flag=bool(*)(void*);

    char type[48]={0};
    bool keep=false;
    if(argument&&*argument){
        const char* colon=strchr(argument,':');
        size_t length=colon?static_cast<size_t>(colon-argument):strlen(argument);
        if(length>=sizeof(type))length=sizeof(type)-1;
        memcpy(type,argument,length);type[length]=0;
        keep=colon&&!strcmp(colon+1,"keep");
    }
    // Build 46: with a per-item type list every entry must be a verified type string too (checked before any call).
    if(options&&options->types){for(const auto&t:*options->types)if(!trackFactoryTypeAllowed(t.c_str())){controlError(f,"mixed_kind_track_type_not_in_the_verified_list");return;}
        if(!options->names||options->types->size()!=options->names->size()){controlError(f,"mixed_kind_list_must_match_name_count");return;}}
    if(!trackFactoryTypeAllowed(type)){
        fprintf(f,"\"ok\":false,\"error\":\"track_type_not_in_the_verified_list\","
                  "\"requested\":\"%s\","
                  "\"allowed\":[\"folder\",\"Instrument\",\"instrument\",\"MIDI\",\"Drum\",\"Sampler\",\"Group Channel\",\"FX Channel\",\"Audio\",\"Marker\"],"
                  "\"why\":\"a wrong type string makes the factory return null HARMLESSLY but SILENTLY, "
                  "so an unlisted string produces a clean-looking negative that measures nothing. "
                  "`folder` is proven live; the rest come from the Track Class registration sites in "
                  "the pinned image.\"}",type[0]?type:"(empty)");
        return;
    }

    BridgeUnknown *project=currentProjectOwned(),*context=nullptr,*created=nullptr;
    BridgeUnknown *event=nullptr,*track=nullptr,*edit=nullptr;
    BridgeUnknown *beforeOwned=nullptr,*afterOwned=nullptr;
    std::vector<BridgeUnknown*> batchEvents,batchTracks;std::vector<std::wstring> batchNames;
    const size_t requestedCount=options&&options->names?options->names->size():1;
    // Deploy 32: Cubase allows duplicate track names, so explicit-name runs no longer require unique names;
    // targets are verified by object identity. The generated-name probe path keeps its uniqueness.
    const bool explicitNames=options&&options->names;
    if(!requestedCount||requestedCount>size_t(bridge_ceiling::kMixerChannels)){if(project)project->release();controlError(f,"one_to_" BRIDGE_CEILING_CHANNELS_TEXT "_tracks_per_exchange");return;}   // build 45: was 64
    bool cleanupDone=false;
    auto cleanup=[&](){
        if(cleanupDone)return;cleanupDone=true;
        if(edit)edit->release();
        if(afterOwned)afterOwned->release();
        if(beforeOwned)beforeOwned->release();
        for(auto*p:batchTracks)p->release();for(auto*p:batchEvents)p->release();
        if(track)track->release();
        if(event)event->release();
        if(created)created->release();
        if(context)context->release();
        if(project)project->release();
    };
    struct CleanupGuard {decltype(cleanup)&fn;~CleanupGuard(){fn();}} cleanupGuard{cleanup};
    auto fail=[&](const char* reason,const char* detail){
        if(options&&options->emitObservation)options->emitObservation(f,options->context);
        fprintf(f,"\"ok\":false,\"error\":\"%s\",\"track_type\":\"%s\",\"detail\":\"%s\","
                  "\"created\":false,\"project_saved\":false}",reason,options&&options->types?"per_item_see_kinds":type,detail);
        cleanup();
    };

    if(!project){fail("no_current_project","the project context service returned null");return;}
    const char* error=nullptr;
    void* history=checkedProjectHistory(project,&error);
    if(!history){fail("project_history_unavailable",error?error:"no detail");return;}
    if(bridge_edit::historyBusy(slot<Flag>(history,14)(history))){
        fail("project_history_inhibited_or_grouped",
             "the history is grouped or inhibited, so an undo could not be attributed to this run");
        return;
    }

    wchar_t name[256]={0},label[256]={0};
    swprintf_s(name,L"CODEX_%s_PROBE_%lu_%llu",
               !strcmp(type,"folder")?L"FOLDER":L"TRACK",GetCurrentProcessId(),id);
    swprintf_s(label,L"Codex %s track creation proof %lu %llu",
               !strcmp(type,"folder")?L"folder":L"track",GetCurrentProcessId(),id);

    if(options&&options->names){for(const auto&n:*options->names)if(n.empty()||n.size()>127){fail("bounded_explicit_track_name_required","one to127 UTF16 code units");return;}wcscpy_s(name,options->names->front().c_str());}
    TrackFactoryCensus before=trackFactoryCensus(project,name,nullptr);
    if(!before.complete){fail("project_enumeration_incomplete",
                             "a bounded walk of the top-level objects did not finish");return;}
    if(before.named&&!explicitNames){fail("probe_name_already_in_use",
                          "a track with this run's generated name already exists");return;}
    void* beforeTop=bridge_edit::top<Entry>(history);
    if(beforeTop){
        if(!supportedHistoryEntry(beforeTop)){
            fail("unsupported_previous_history_entry","the current history top is not a known entry");
            return;
        }
        beforeOwned=reinterpret_cast<BridgeUnknown*>(beforeTop);
        beforeOwned->addRef();
    }
    auto sameProject=[&](){
        BridgeUnknown* current=currentProjectOwned();
        const char* why=nullptr;
        const bool ok=current&&current==project&&checkedProjectHistory(current,&why)==history&&(!options||!options->fresh||options->fresh(options->context));
        if(current)current->release();
        return ok;
    };

    context=slot<Context>(project,16)(project,nullptr);
    if(!context){fail("root_edit_context_unavailable","slot 16 returned null");return;}
    if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,
                                  reinterpret_cast<void**>(&edit))!=OK||!edit){
        fail("edit_aggregate_unavailable","the broker did not return the edit aggregate");return;
    }
#ifndef CUBASE_BRIDGE_TEST
    void* editVt=nullptr;
    if(!nativePointerAt(edit,0,&editVt)||
       editVt!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+0x61d3c30){
        fail("unsupported_edit_aggregate_vtable",
             "the edit aggregate's vtable is not 0x61d3c30 on this build");return;
    }
#endif
    if(slot<Mode>(edit,3)(edit,0)!=OK){fail("edit_mode_zero_rejected","slot 3(0) did not return OK");return;}

    // build 56 (duplicate keys): a mixed-kind request names its tracks only in created_track_names (one per item, in order)
    fprintf(f,"\"track_type\":\"%s\",\"track_name\":",options&&options->types?"per_item_see_kinds":type);if(options&&options->types)fputs("null,\"track_names_see\":\"created_track_names\"",f);else trackFactoryEmitWide(f,name);
    fprintf(f,",\"keep_requested\":%s,\"objects_before\":%d,\"detached_before_factory\":true,",keep?"true":"false",before.total);

    Result added=OK;bool deferred=true;
    for(size_t batchIndex=0;batchIndex<requestedCount;++batchIndex){
        if(batchIndex){batchEvents.push_back(event);batchTracks.push_back(track);event=nullptr;track=nullptr;wcscpy_s(name,(*options->names)[batchIndex].c_str());}
        batchNames.emplace_back(name);
        TrackFactoryCensus unique=trackFactoryCensus(project,name,nullptr);
        if(!unique.complete||unique.total!=before.total||(unique.named&&!explicitNames)||(options&&options->preflight&&!options->preflight(options->context,project))||!sameProject()||bridge_edit::top<Entry>(history)!=beforeTop){fail("batch_pre_factory_context_or_name_conflict","no further factory call or Submit");return;}
    // ---- the factory call ---------------------------------------------------------------------
    created=slot<Factory>(project,17)(project,options&&options->types?(*options->types)[batchIndex].c_str():type);
    if(!created){
        // A null here is silent by construction, so it is reported with the list of strings this
        // operation is allowed to try: a second guess at a third spelling is how a probe turns into
        // a search and a search turns into a false negative.
        fail("factory_returned_null_for_a_known_type",
             "Project::createObject returned null. The type string is registered on this build, so "
             "the cause is a precondition (project state, history) rather than the spelling -- and it "
             "is reported instead of being retried with another string");
        return;
    }
    if(created->query(genericEventID,reinterpret_cast<void**>(&event))!=OK||!event||
       created->query(trackCompatibleID,reinterpret_cast<void**>(&track))!=OK||!track){
        fail("factory_object_interfaces_unavailable",
             "the created object did not answer genericEventID and trackCompatibleID");
        return;
    }

    // ---- the detachment check, which matters MORE here than for a folder ----------------------
    // `domain-c` U8: the instrument factory builds a 0x9658-byte VstInstrumentChannel and resolves
    // "All MIDI Inputs" inside the same call, so it is NOT assumed side-effect-free. Any movement in
    // the object count, the history top, the inhibition flag or the project identity aborts the run
    // BEFORE the name is set, so nothing of ours is left behind to attribute.
    TrackFactoryCensus detached=trackFactoryCensus(project,name,event);
    const bool stillSame=sameProject();
    const bool historyMoved=bridge_edit::top<Entry>(history)!=beforeTop;
    const bool inhibited=bridge_edit::historyBusy(slot<Flag>(history,14)(history));
    if((options&&options->preflight&&!options->preflight(options->context,project))||!stillSame||!detached.complete||detached.total!=before.total||detached.identity||
       inhibited||historyMoved){
        created->release();created=nullptr;
        fprintf(f,"\"ok\":false,\"error\":\"factory_not_side_effect_free_or_project_changed\","
                  "\"objects_now\":%d,\"objects_before\":%d,\"identity\":%d,\"complete\":%s,"
                  "\"same_project\":%s,\"history_top_moved\":%s,\"history_inhibited\":%s,"
                  "\"created\":true,\"undone\":false,\"project_saved\":false,"
                  "\"detail\":\"the factory allocated something that changed the project or the "
                  "history, so this run stopped before renaming or adding anything\"}",
                detached.total,before.total,detached.identity,detached.complete?"true":"false",
                stillSame?"true":"false",historyMoved?"true":"false",inhibited?"true":"false");
        cleanup();
        return;
    }

    // ---- name it, add it, submit it -- the identical chain the folder probe proves -------------
    if(slot<Rename>(event,11)(event,context,name,nullptr)!=OK){
        fail("detached_track_name_rejected","slot 11 refused the generated name on the detached object");
        return;
    }
    wchar_t observed[256]={0};
    if(!copiedEventName(event,observed)||wcscmp(observed,name)){
        fail("detached_track_name_readback_failed",
             "the name was accepted but did not read back, so the object is not ours to undo");
        return;
    }

    if(options&&options->configureDetached&&!options->configureDetached(options->context,event)){fail("detached_requested_configuration_failed","private aggregate cancelled without Submit; preserve configuration observation");return;}
    added=slot<Add>(edit,5)(edit,context,created);
    // Success transfers the factory's initial reference to the insertion command, so it must NOT be
    // released here. Releasing it after a successful add is a double free, which is why this is
    // spelled out rather than left to the cleanup path.
    if(added==OK)created=nullptr;

    TrackFactoryCensus queued=trackFactoryCensus(project,name,event);
    deferred=deferred&&queued.complete&&queued.total==before.total&&!queued.identity&&(explicitNames||!queued.named);
    if(added!=OK||!deferred){fail("batch_add_or_detachment_failed","aggregate released without Submit; no replay");return;}
    } // all detached objects queued in the SAME native aggregate
    auto allTargets=[&](bool present){if(options&&options->verify){auto refs=batchEvents;refs.push_back(event);return options->verify(options->context,project,refs,batchNames,present);}for(size_t i=0;i<batchNames.size();++i){auto*item=i<batchEvents.size()?batchEvents[i]:event;auto c=trackFactoryCensus(project,batchNames[i].c_str(),item);if(!c.complete||c.total!=before.total+(present?(int)requestedCount:0)||c.identity!=(present?1:0)||c.named!=(present?1:0))return false;}return true;};
    bool submitted=false,ownership=false,undoCalled=false,undoResult=false;
    TrackFactoryCensus inserted;
    if(added==OK&&deferred&&sameProject()&&(!options||!options->preflight||options->preflight(options->context,project))&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&
       bridge_edit::top<Entry>(history)==beforeTop){
        fprintf(f,"\"submit_intent\":{\"request_id\":%llu,\"requested_count\":%zu,\"owned_undo_label\":\"%ls\",\"history_before\":\"%llx\",\"recovery_requires_fresh_exact_history_top\":true},",id,requestedCount,label,(unsigned long long)(uintptr_t)beforeTop);fflush(f);
        bridge_edit::submit(edit,project,label);
        submitted=true;
        inserted=trackFactoryCensus(project,name,event);
        void* top=bridge_edit::top<Entry>(history);
        fprintf(f,"\"submit_observation\":{\"history_after\":\"%llx\",\"submit_returned\":true},",(unsigned long long)(uintptr_t)top);fflush(f);
        ownership=top&&top!=beforeTop&&ownedHistoryLabel(top,label);
        if(ownership){
            afterOwned=reinterpret_cast<BridgeUnknown*>(top);
            afterOwned->addRef();
        }
        const bool changed=(options&&options->verify)?allTargets(true):(inserted.complete&&inserted.total==before.total+(int)requestedCount&&inserted.identity==1&&inserted.named==1&&allTargets(true));
        if(!keep&&changed&&ownership&&sameProject()&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history))&&
           bridge_edit::top<Entry>(history)==afterOwned&&ownedHistoryLabel(afterOwned,label)){
            undoCalled=true;
            undoResult=bridge_edit::step<Flag>(history,5);
        }
    }

    TrackFactoryCensus finalState=trackFactoryCensus(project,name,event);
    const bool present=(options&&options->verify)?allTargets(true):(finalState.complete&&finalState.identity==1&&finalState.named==1&&allTargets(true));
    const bool absent=(options&&options->verify)?allTargets(false):(finalState.complete&&finalState.total==before.total&&!finalState.identity&&!finalState.named&&allTargets(false));
    const bool historyRestored=sameProject()&&bridge_edit::top<Entry>(history)==beforeTop;
    const bool ok=added==OK&&deferred&&submitted&&ownership&&sameProject()&&
                  (keep?present:absent)&&(keep?true:historyRestored);

    if(options&&options->emitObservation)options->emitObservation(f,options->context);
    if(options){fprintf(f,"\"requested_count\":%zu,\"observed_created_count\":%zu,\"observed_created_count_complete\":%s,\"created_track_refs\":[",requestedCount,present?requestedCount:0,present?"true":"false");for(size_t i=0;i<batchNames.size();++i){if(i)fputc(',',f);auto*item=i<batchEvents.size()?batchEvents[i]:event;fprintf(f,"\"%llx\"",(unsigned long long)(uintptr_t)item);}fputs("],\"created_track_names\":[",f);for(size_t i=0;i<batchNames.size();++i){if(i)fputc(',',f);trackFactoryEmitWide(f,batchNames[i].c_str());}fputs("],\"independent_type_role_verified\":false,",f);}
    fprintf(f,"\"ok\":%s,\"add_result\":%d,\"deferred_before_submit\":%s,\"submitted\":%s,"
              "\"history_label_verified\":%s,\"native_undo_called\":%s,\"native_undo_result\":%s,"
              "\"objects_after\":%d,\"track_present\":%s,\"track_absent\":%s,"
              "\"history_restored\":%s,\"created\":true,\"project_saved\":false,"
              "\"factory_contract\":\"no undo of any kind is attempted unless the history top is an "
              "entry this run labelled, the exact current owned label and project/history gates are required; this is not a full human-concurrency guarantee\"",
            ok?"true":"false",added,deferred?"true":"false",submitted?"true":"false",
            ownership?"true":"false",undoCalled?"true":"false",undoResult?"true":"false",
            finalState.total,present?"true":"false",absent?"true":"false",
            historyRestored?"true":"false");

    if(ok&&keep){
        // `undo_label` is RETURNED, not derivable by the caller: it embeds the request id this
        // operation was handed, which a caller cannot know in advance. `undo_bridge_track` takes it
        // back verbatim, and without it that operation could never match a history entry -- which is
        // exactly the defect its first version had.
        fputs(",\"kept_for_followup\":true",f);   // build 56: track_name is written once, above
        fprintf(f,",\"undo_label\":\"%ls\",\"undo_with\":\"undo_bridge_track:<percent-encoded undo_label>\",",label);
        if(options){fputs("\"next_step\":\"Independently inspect the exact returned track name/ref and current Mixer/routing state. Configuration/output are native defaults with unavailable qualified readers; do not infer mono/stereo/NoBus. For recovery use the exact returned undo_label with cubase_undo_created_tracks after fresh PID/root and history qualification. No Save or automatic replay.\"}",f);}
        else if(!strcmp(type,"MIDI")){
            fputs("\"next_step\":\"Call cubase_get_track_view_context with {} and resolve the intended fresh "
                  "Track target_ref using cubase_resolve_track_view_target with the returned snapshot and target_ref. "
                  "Use midi_part_creation_workflow for role-qualified empty MIDI Part preview, explicit commit, "
                  "independent readback and receipt retain or owned Undo. Supply explicit start_seconds/end_seconds, "
                  "name and overlap_policy to its preview; use only actual returned plan and receipt tokens. "
                  "Discovery does not create or save. Ordinary MIDI Part creation is separately verified; "
                  "Instrument role source eligibility is not runtime acceptance. Do not infer VST routing, "
                  "audio, playback or persistence from this track creation\"}",f);
        }else{
            fputs("\"next_step\":\"with the track in place, the instrument slot can be located "
                  "structurally: walk the channel's parameter tree and accept the parameter whose "
                  "vtable is base+0x6178cd8, which is the VstEffectTypeValue class Cubase itself "
                  "tests for at 0x219f4a3\"}",f);
        }
    }else{
        // Even when the track was undone in the same transaction, the label is reported, so a caller
        // that wants to redo or audit has the token.
        fprintf(f,",\"undo_label\":\"%ls\"}",label);
    }
    cleanup();
}
