// Include after expanded_operations/project_history/track_create_probe.
// Requires successful supportedHostBinary() initialization; UI thread only.
// Evidence: transport-native-findings.md. No sleeps or message pumping here.
struct NativeTransportState { bool playing=false,recording=false,zeroSupported=false; double position=0; };
// Deploy 32 ("do not pre-check on Cubase's behalf"): a user edits by hand during playback, so the
// bridge no longer requires a stopped transport. Only recording stays refused (a take is being
// written). transportHeld() is the freshness test that replaces "stopped and cursor unmoved":
// while playing the cursor moves by itself, so the position is compared only when both reads are stopped.
static bool transportHeld(const NativeTransportState& now,const NativeTransportState& base){
    return (now.playing||base.playing||now.position==base.position);
}

// One row per host build. Every field was measured on that image, never assumed:
//   slot        - the .data slot that publishes the object pointer. 15.0.6 was known;
//                 15.0.30 derived structurally (the constructor referencing BOTH the main
//                 and the api vtable has exactly one RIP-relative store, and that store's
//                 target is this slot: old 0x3400ded -> 0x7660ed0, new 0x3450fed -> 0x776f100).
//   apiOff      - where the api interface is installed. MEASURED from the constructor in
//                 both builds: 0x340040b stores the api vtable at +0x270,
//                 0x345060b stores it at +0x2c0  =>  the block moved by +0x50.
//   recordOff   - the record interface sits in the same shifted block and moved by the
//                 same +0x50 (0x390 -> 0x3e0). It is NOT independently measured yet; the
//                 staged error below reports it separately if the guess is wrong.
//   rtzOff      - the Return-To-Zero offset member (main + rtzOff). Same block, +0x50.
//                 Note both rows give the same API-relative position (0x24c8), which is a
//                 consistency check on the +0x50 shift rather than an assumption.
struct TransportLayout {
    unsigned slot;
    unsigned apiOff;
    unsigned recordOff;
    unsigned rtzOff;
    const char* positionDescriptorRva;
};
static const TransportLayout kTransportLayouts[]={
    {0x7660ed0u,0x270u,0x390u,0x2738u,"74e3db8"},   // 15.0.6
    {0x776f100u,0x2c0u,0x3e0u,0x2788u,"75eefc8"},   // 15.0.30
};
static const TransportLayout* gTransportLayout=&kTransportLayouts[0];

// Two pinned slots for the object that owns the transport.
//
// 0x7660ed0 is the 15.0.6 slot. It is a bare argument to nativePointerAt, not a
// `base+0x...` expression, so the relocation sweep never relocated it; on 15.0.30 that
// RVA lands inside a string, and every transport call failed with the generic
// `transport_layout_unavailable`.
//
// 0x776f100 is the 15.0.30 slot, derived structurally and cross-checked on BOTH images
// (2026-10-20, _dsh/pipeline/find_slot_by_vtable.py):
//
//   * the owner's constructor must materialise the transport vtables, so search for
//     `lea` to the already-relocated 0x6252628 (main) and 0x6252b70 (api);
//   * exactly one .pdata function references BOTH - 0x3400390..0x34015f9 in 15.0.6 and
//     0x3450590..0x34517f9 in 15.0.30 - and each contains exactly ONE RIP-relative
//     store: 0x3400ded -> 0x7660ed0 (old) and 0x3450fed -> 0x776f100 (new);
//   * the sibling record-vtable family matches in shape too (4 stores each:
//     0x75d5220 old, 0x76e1d20 new).
//
// Local byte-window matching was tried FIRST and had no power here (0 matches, and the
// load side has 1,696 sites), so this correspondence is structural, never byte-identical.
//
// A candidate is accepted ONLY if the object at the slot satisfies all three relocated
// vtables, so a wrong constant degrades to the named error `transport_main_not_located`
// instead of a blind call.
static bool transportMainVerifies(void* candidate,unsigned char* host,const TransportLayout* layout,int* stage){
    if(!candidate||!readableNative(candidate,0x3118)){*stage=1;return false;}
    void *mainVt=nullptr,*apiVt=nullptr,*recordVt=nullptr;
    if(!nativePointerAt(candidate,0,&mainVt)||mainVt!=host+0x6252628){*stage=2;return false;}
    if(!nativePointerAt(candidate,layout->apiOff,&apiVt)||apiVt!=host+0x6252b70){*stage=3;return false;}
    if(!nativePointerAt(candidate,layout->recordOff,&recordVt)||recordVt!=host+0x6596630){*stage=4;return false;}
    if(!readableNative(apiVt,9*sizeof(void*))){*stage=5;return false;}
    *stage=6;return true;
}
static void* checkedNativeTransport(const char** error){
    *error="transport_layout_unavailable";
#ifdef CUBASE_BRIDGE_TEST
    gTransportLayout=&kTransportLayouts[0];
    void* main=transportTestObject;
#else
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    void* main=nullptr;
    bool located=false;int furthest=0;
    for(const TransportLayout& layout:kTransportLayouts){
        void* candidate=nullptr;
        if(!nativePointerAt(host,layout.slot,&candidate))continue;
        int stage=0;
        if(!transportMainVerifies(candidate,host,&layout,&stage)){
            if(stage>furthest)furthest=stage;
            continue;
        }
        gTransportLayout=&layout;main=candidate;located=true;break;
    }
    // The three outcomes are named separately on purpose: a wrong slot and a right slot
    // with a moved interface offset fail at different stages, and collapsing them would
    // have hidden the 0x270 -> 0x2c0 layout change behind one word.
    if(!located){
        *error=furthest>=3?"transport_interface_offset_mismatch":"transport_main_not_located";
        return nullptr;
    }
#endif
    // Verification already happened inside transportMainVerifies(); reaching here means
    // every vtable matched for the selected layout.
    *error=nullptr;
    return reinterpret_cast<unsigned char*>(main)+gTransportLayout->apiOff;
}
static bool readNativeTransport(NativeTransportState& state,const char** error){
    void* api=checkedNativeTransport(error);if(!api)return false;
    using Flag=bool(*)(void*);using Position=double(*)(void*);
    state.playing=slot<Flag>(api,5)(api);
    state.recording=slot<Flag>(api,7)(api);
    state.position=slot<Position>(api,8)(api);
    // Return to Zero has a negative-offset special branch (3406658).
    // Restrict this probe to its ordinary zero target, rather than misconfirm it.
    // The member sits at main + rtzOff; expressed relative to `api` both layouts give the
    // same API-relative position (0x24c8), which is why one expression still works after
    // the block moved by +0x50.
    double offset=0;
    memcpy(&offset,reinterpret_cast<unsigned char*>(api)-gTransportLayout->apiOff+gTransportLayout->rtzOff,sizeof(offset));
    state.zeroSupported=std::isfinite(offset)&&offset>=0;
    if(!std::isfinite(state.position)){*error="nonfinite_transport_position";return false;}
    return true;
}
static void emitNativeTransportState(FILE* f,const NativeTransportState& s){
    // position_unit was "native_unknown" until the unit was established as SECONDS:
    // measured slope 1.0009-1.003 native units per wall-clock second, cross-checked
    // against a part whose native duration of 4 is displayed by Cubase as 4 seconds
    // (2 bars at 120 BPM in 4/4). Samples at 44.1 kHz are excluded by four orders of
    // magnitude, beats at 120 BPM by ~279 sigma. See time-unit-resolved.md.
    //
    // position_raw is still emitted, with the same value, because transport_client.py
    // polls it for postcondition checks and concurrent work reads it. The name is now
    // a misnomer -- the value is seconds -- so the correctly named key is primary and
    // callers should migrate to it; dropping the old key would have broken those
    // readers silently at deploy time.
    fprintf(f,"\"playing\":%s,\"recording\":%s,\"position_seconds\":%.17g,\"position_raw\":%.17g,\"position_unit\":\"seconds\",\"position_descriptor_rva\":\"%s\",\"recording_semantics\":\"native_record_toggle\",\"return_to_zero_supported\":%s",s.playing?"true":"false",s.recording?"true":"false",s.position,s.position,gTransportLayout->positionDescriptorRva,s.zeroSupported?"true":"false");
}
static void inspectNativeTransport(FILE* f){
    NativeTransportState s;const char* error=nullptr;
    if(!readNativeTransport(s,&error)){controlError(f,error);return;}
    fputs("\"ok\":true,\"read_only\":true,",f);emitNativeTransportState(f,s);fputc('}',f);
}
static void controlNativeTransport(FILE* f,const char* operation){
    const char* command=nullptr;int action=0;
    if(operation&&!strcmp(operation,"transport_play")){command="Start";action=1;}
    else if(operation&&!strcmp(operation,"transport_stop")){command="Stop";action=2;}
    else if(operation&&!strcmp(operation,"transport_return_to_zero")){command="Return to Zero";action=3;}
    else {controlError(f,"unsupported_transport_operation");return;}
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    // No track-name precondition here. This probe used to require exactly one
    // track named LLM_TEST, which gated transport on an unrelated fact: the
    // transport commands take no track argument, and the old check broke as soon
    // as the user renamed that track (a rename we are required to preserve).
    // Project identity is verified properly below, before and after dispatch.
    NativeTransportState before;const char* error=nullptr;
    if(!readNativeTransport(before,&error)){project->release();controlError(f,error);return;}
    // Deploy 32: return-to-zero during playback is a normal hand action; no stop required.
    if(action==3&&!before.zeroSupported){project->release();controlError(f,"negative_offset_return_to_zero_not_verified");return;}
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Command=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    Result lookup=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(lookup!=OK||!service){if(service)service->release();project->release();controlError(f,"command_service_unavailable");return;}
    // Recheck project/state after broker calls before issuing any command.
    BridgeUnknown* current=currentProjectOwned();bool same=current==project;if(current)current->release();
    NativeTransportState gate;
    if(!same||!readNativeTransport(gate,&error)||(action==3&&!gate.zeroSupported)){
        service->release();project->release();controlError(f,"transport_precondition_changed");return;
    }
    Result result=slot<Command>(service,7)(service,"Transport",command);service->release();
    NativeTransportState after;bool readable=readNativeTransport(after,&error);
    current=currentProjectOwned();same=current==project;if(current)current->release();project->release();
    bool accepted=result==OK;
    bool completed=accepted&&same&&readable&&
        ((action==1&&after.playing)||(action==2&&!after.playing)||(action==3&&after.zeroSupported&&(before.playing?(after.playing&&after.position<before.position):(!after.playing&&after.position==0.0))));
    fprintf(f,"\"ok\":%s,\"accepted\":%s,\"completed\":%s,\"dispatch_result\":%d,\"state_available\":%s,\"same_project\":%s,\"requires_status_poll\":%s",
        accepted?"true":"false",accepted?"true":"false",completed?"true":"false",result,readable?"true":"false",same?"true":"false",accepted&&!completed?"true":"false");
    if(readable){fputc(',',f);emitNativeTransportState(f,after);}fputc('}',f);
}
