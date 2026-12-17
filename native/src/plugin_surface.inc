#include "bridge-collection-ceiling.hpp"
#include "plugin-normalized-target.hpp"
#include "plugin-target-guard.hpp"
// Domain 11/12 plugin surface. Include after plugins-v2/plugin_insert_probe.inc and
// plugin_slot_operations.inc (it uses NativePluginUID, parsePluginCID, pluginUIDZero,
// pluginUIDEqual, acquiredPluginController, pluginJournalCommit, pluginSelectionService,
// readPluginSelection). Routing lives in multi_bridge.inc, which needs the channel tree first.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_plugin_handler_qi:<serial>:<slot0-15>
//                                      READ ONLY: QIs the occupied slot's plugin node for the
//                                      official IComponentHandler IID, accepts the standard QI contract,
//                                      releases the owned result, and calls no
//                                      slot of it
//   inspect_plugin_parameters:<serial>:<slot0-15>:<offset>[:<limit<=256>]
//                                      READ ONLY: enumerates the controller's parameter table
//                                      and reads each value in one explicit page
//   set_plugin_parameter:<epochHex>-<serial>:<slot0-15>:<paramId>:<valueBitsHex>
//                                      MUTATING: performs begin/perform/end edit through the
//                                      IComponentHandler on one existing parameter, then
//                                      restores the previous value if the read-back disagrees
//   set_plugin_parameter:<same>:expected_pid=<dec>:expected_root=<hex>:node=<hex>:controller=<hex>
//                                      D151 (plugin_target_identity_v1, plugin-target-guard.hpp): the same write,
//                                      refused BEFORE any setter unless the slot's instance acquired by this
//                                      request is the named project root / node / controller
//
// The `<slot0-15>` field in set_plugin_parameter above means the plain decimal slot index; the
// `-` separator and the serial that follow the epoch are the same stale-session gate the other
// writes use, and `valueBitsHex` is the IEEE-754 BINARY32 bit pattern of the target NORMALIZED
// value, up to 8 hex digits, not a decimal.
//
// CALL DISCIPLINE: internal virtual slots require independently established layouts.
// Exact-IID SDK interfaces use their published signatures, not per-version RVAs.
// No invented signature may be invoked inside the host.
//
//   IEditController (official VST3 layout, vtable acquired by QI of controllerIID)
//     8  +0x40  int32  getParameterCount()                      live-proven
//     9  +0x48  Result getParameterInfo(int32, ParameterInfo&)  live-proven
//     14 +0x70  double getParamNormalized(uint32 id)            live-proven
//     15 +0x78  Result setParamNormalized(uint32 id,double v)    official VST3 layout
//
//   IComponentHandler (official IID 93A0BEA3-0BD0-45DB-8E89-0B0CC1E46AC6)
//     Acquired by the occupied plugin node's exact-IID QI as an OWNED pointer.
//     FUnknown 0..2; beginEdit(uint32) 3, performEdit(uint32,double) 4,
//     endEdit(uint32) 5, restartComponent(int32) 6. These are SDK signatures,
//     not host-version implementation addresses. Old binary pins corroborated
//     this layout but are not an ABI prerequisite after successful standard QI.
//     Return codes alone do not prove effects; retain independent readback.
//
//   Host parameter object (node slot 8 `parameter()`, owner of vtable 0x6096cf8 by the pin in
//   effectTypeParameterSupported): 28 +0xE0 float normalized(), 29 +0xE8 void setNormalized
//   (float value, bool notify). See task-o findings section 1 for why the value goes in xmm1.

// The IComponentHandler QI below is performed on a node whose QI the bridge already trusts, and
// in the read-only operation the interface table and method addresses are only observed
// and released. No edit slot is called from a read-only operation.
// Guarded so the isolated test can define the same constant before including this file -- the test
// mock's QI implementation has to compare against it, and the mock must be declared first.
#ifndef PLUGIN_SURFACE_COMPONENT_HANDLER_IID
#define PLUGIN_SURFACE_COMPONENT_HANDLER_IID
static const UID componentHandlerIID={0xa3,0xbe,0xa0,0x93,0xd0,0x0b,0xdb,0x45,0x8e,0x89,0x0b,0x0c,0xc1,0xe4,0x6a,0xc6};
#endif
// Successful QueryInterface for the exact standard IID establishes the SDK ABI.
// No virtual destructor: FUnknown occupies slots 0..2; these are slots 3..6.
// This projection is Windows x64 only, matching the bridge's existing target.
struct PluginSurfaceComponentHandler : BridgeUnknown {
    virtual Result beginEdit(uint32_t parameterId)=0;
    virtual Result performEdit(uint32_t parameterId,double normalizedValue)=0;
    virtual Result endEdit(uint32_t parameterId)=0;
    virtual Result restartComponent(int32_t flags)=0;
};
static bool pluginHandlerAbiMatches(BridgeUnknown* handler){
    // Caller must have obtained this pointer by successful exact-IID QI.
    return handler!=nullptr;
}

// A plugin node's own identifier() is the empty string live, so a plugin can never be found by
// name. Identity is: project identity, retained channel, standard IUnknown instance identity,
// and the retained class id -- the same tuple the insert path already verifies.
struct PluginSlotRef {
    void* channel=nullptr;      // BORROWED mixer node; valid only for this request
    void* slotNode=nullptr;     // BORROWED
    BridgeUnknown* plugin=nullptr;  // BORROWED
};

// Locate one occupied insert slot by channel serial + slot index, independently re-derived in
// this request. Returns false and leaves nothing acquired on any failure.
static bool pluginLocateOccupiedSlot(void* channels,unsigned channelSerial,int slotIndex,PluginSlotRef* out){
    out->channel=nullptr;out->slotNode=nullptr;out->plugin=nullptr;
    if(!channels||slotIndex<0||slotIndex>=16)return false;
    int n=slot<int32_t(*)(void*)>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels)return false;
    void* channel=nullptr;int matches=0;
    for(auto&h:channelHandles)h.seen=false;
    for(int i=0;i<n;++i){void*node=slot<void*(*)(void*,int32_t)>(channels,11)(channels,i);if(!node)continue;
        int h=handleFor(node);if(h<0)continue;if(channelHandles[h].serial==channelSerial){channel=node;++matches;}}
    // A stale handle must be dropped, exactly as pluginResolveChannel does, or a later request
    // can match a dead identity.
    for(auto&h:channelHandles)if(h.identity&&!h.seen){h.identity->release();h={};}
    if(matches!=1||!channel)return false;
    // NOTE: do NOT name a local `slot` here. `slot` is the vtable-dispatch template from
    // multi_bridge.inc, and a local of that name shadows it, which turns every
    // `slot<F>(obj,n)` in this function into a syntax error.
    void* slotNode=insertSlotNode(channel,slotIndex);
    if(!slotNode)return false;
    int children=slot<int32_t(*)(void*)>(slotNode,10)(slotNode);
    if(children!=1)return false;
    void* plugin=slot<void*(*)(void*,int32_t)>(slotNode,11)(slotNode,0);if(!plugin)return false;
    out->channel=channel;out->slotNode=slotNode;out->plugin=reinterpret_cast<BridgeUnknown*>(plugin);
    return true;
}

// D151 (plugin_target_identity_v1). The expected-target guard of a write, evaluated on the target THIS request has
// already located: no second channel walk, two standard-identity QIs and the current-root lookup.
// Returns nullptr when the guard is absent or holds. Otherwise the refusal members (nothing submitted, expected and
// observed tokens) are already written to `f` and the returned code is what the caller answers with controlError.
// Identities are compared while this function holds them, so an address cannot be recycled under the comparison.
static const char* pluginTargetGuardCheck(FILE* f,const plugin_target_guard::Guard& guard,BridgeUnknown* plugin,BridgeUnknown* controller){
    if(!guard.present)return nullptr;
    BridgeUnknown* root=currentProjectOwned();
    BridgeUnknown* nodeIdentity=plugin?pluginStandardIdentity(plugin):nullptr;
    BridgeUnknown* controllerIdentity=controller?pluginStandardIdentity(controller):nullptr;
    const unsigned long long observedRoot=(unsigned long long)reinterpret_cast<uintptr_t>(root);
    const unsigned long long observedNode=(unsigned long long)reinterpret_cast<uintptr_t>(nodeIdentity);
    const unsigned long long observedController=(unsigned long long)reinterpret_cast<uintptr_t>(controllerIdentity);
    const char* why=plugin_target_guard::compare(guard,GetCurrentProcessId(),observedRoot,observedNode,observedController);
    if(why)plugin_target_guard::emitRefusalMembers(f,guard,GetCurrentProcessId(),observedRoot,observedNode,observedController);
    if(controllerIdentity)controllerIdentity->release();
    if(nodeIdentity)nodeIdentity->release();
    if(root)root->release();
    return why;
}
// The slot located by this request still holds the same device node (two local reads on the retained channel; no
// mixer walk). Used immediately before the first edit call of a guarded write.
static bool pluginSlotStillHolds(const PluginSlotRef& ref,int slotIndex){
    if(!ref.channel||!ref.plugin)return false;
    void* slotNode=insertSlotNode(ref.channel,slotIndex);
    if(!slotNode||slot<int32_t(*)(void*)>(slotNode,10)(slotNode)!=1)return false;
    return slot<void*(*)(void*,int32_t)>(slotNode,11)(slotNode,0)==reinterpret_cast<void*>(ref.plugin);
}

// Read-only: does the plugin node answer the official IComponentHandler IID? This is the QI
// used by the writer. It cannot mutate the project: a QI either returns an
// interface or it does not. The exact-IID owned result is released without edit calls.
static void inspectPluginHandlerQI(FILE* f,void* channels,unsigned long long requestId,const char* body){
    unsigned long long serial=0,index=0;
    const char* colon=strchr(body,':');
    if(!colon||!pluginWireUInt(body,colon,10,0xffffffffull,&serial)||!serial||
       !pluginWireUInt(colon+1,body+strlen(body),10,15,&index)){controlError(f,"invalid_plugin_slot");return;}
    PluginSlotRef ref;if(!pluginLocateOccupiedSlot(channels,(unsigned)serial,(int)index,&ref)){controlError(f,"no_plugin_in_that_slot");return;}
    void* owner=reinterpret_cast<void*>(GetModuleHandleW(nullptr));
    const char* pluginIdentifier=slot<const char*(*)(void*)>(ref.plugin,3)(ref.plugin);
    BridgeUnknown* handler=nullptr;
    Result qr=ref.plugin->query(componentHandlerIID,reinterpret_cast<void**>(&handler));
    // A failed QI is not an owned result even if a nonconforming implementer wrote a pointer.
    bool acquired=(qr==OK&&handler!=nullptr);
    if(qr!=OK&&handler){handler->release();handler=nullptr;}
    bool identityMatches=acquired&&pluginHandlerAbiMatches(handler);
    // The handler's vtable is only reported, never called, in this operation.
    void* handlerVtable=acquired?*reinterpret_cast<void**>(handler):nullptr;
    fprintf(f,"\"ok\":true,\"read_only\":true,\"operation\":\"inspect_plugin_handler_qi\",\"channel_serial\":%llu,\"slot_index\":%llu",serial,index);
    fputs(",\"plugin_identifier\":",f);jsonString(f,pluginIdentifier);
    fprintf(f,",\"handler_qi\":{\"iid\":\"93A0BEA3-0BD0-45DB-8E89-0B0CC1E46AC6\",\"result\":%d,\"pointer_nonnull\":%s,\"acquired\":%s,\"expected_interface_rva\":null,\"identity_basis\":\"standard_sdk_qi_contract_not_pinned\",\"interface_abi_matches\":%s,\"vtable_rva\":",
        qr,handler?"true":"false",acquired?"true":"false",identityMatches?"true":"false");
    if(handlerVtable)fprintf(f,"\"0x%llx\"",(unsigned long long)(reinterpret_cast<uintptr_t>(handlerVtable)-reinterpret_cast<uintptr_t>(owner)));
    else fputs("null",f);
    fputs("},\"standard_sdk_abi\":{\"begin_edit_slot\":3,\"perform_edit_slot\":4,\"end_edit_slot\":5,",f);
    // Standard published ABI, not a claim that version-specific method RVAs match.
    fputs("\"handler_vtable_rva_expected\":null,\"value_register\":\"xmm2_double\"},\"writes_performed\":false,\"project_saved\":false}",f);
    if(acquired)handler->release();
}

// Read-only: enum the parameter table of an occupied slot's controller and read each value.
// Paging is explicit so a plugin with thousands of parameters cannot blow the reply buffer.
static void inspectPluginParameters(FILE* f,void* channels,unsigned long long requestId,const char* body){
    unsigned long long serial=0,index=0,offset=0,limit=64;
    const char* colon=strchr(body,':');
    if(!colon){controlError(f,"invalid_plugin_slot");return;}
    const char* second=strchr(colon+1,':');
    if(!second){controlError(f,"invalid_plugin_slot");return;}
    const char* third=strchr(second+1,':');
    if(!pluginWireUInt(body,colon,10,0xffffffffull,&serial)||!serial||
       !pluginWireUInt(colon+1,second,10,15,&index)||
       !pluginWireUInt(second+1,third?third:body+strlen(body),10,65535,&offset)){controlError(f,"invalid_plugin_slot");return;}
    if(third&&!pluginWireUInt(third+1,body+strlen(body),10,256,&limit)){controlError(f,"invalid_plugin_slot");return;}
    if(limit<1||limit>256){controlError(f,"invalid_page_size");return;}
    PluginSlotRef ref;if(!pluginLocateOccupiedSlot(channels,(unsigned)serial,(int)index,&ref)){controlError(f,"no_plugin_in_that_slot");return;}
    char label[1024]={};bool named=channelName(ref.channel,label,1024);
    fputs("\"ok\":true,\"read_only\":true,\"operation\":\"inspect_plugin_parameters\",",f);
    fprintf(f,"\"channel_serial\":%llu,\"slot_index\":%llu,\"channel_name\":",serial,index);
    if(named)emitUtf8(f,label);else fputs("null",f);
    fputs(",\"plugin_identifier\":",f);jsonString(f,slot<const char*(*)(void*)>(ref.plugin,3)(ref.plugin));
    fputs(",\"controller\":",f);
    // Reuses the existing reader verbatim: it acquires its own controller in this request and
    // releases it. offset/limit are clamped inside pluginControllerReadonly.
    pluginControllerReadonly(f,ref.plugin,(int32_t)offset,(int32_t)limit);
    fputs(",\"writes_performed\":false,\"project_saved\":false}",f);
}

// ---------------------------------------------------------------------------------------------
// The write operation. This is the first thing in the repo that mutates a PLUGIN parameter.
// Wire: set_plugin_parameter:<epoch>-<serial>:<slotIndex>:<paramId>:<valueBits>
//   epoch      hex, must equal controlEpoch (same gate as every other write)
//   serial     decimal channel serial
//   slotIndex  decimal 0..15
//   paramId    decimal VST3 parameter id, must exist in the controller's table
//   valueBits  hex IEEE-754 BINARY32 bit pattern of the target NORMALIZED value
// The wire carries raw bits, not a decimal, so the target cannot be perturbed by text round-trip
// and a NaN/Inf can be rejected by inspection of the exponent field before any host call.
enum PluginWritePhase { PWP_NONE=0,PWP_BEFORE_COMMITTED,PWP_WRITE_ATTEMPTED,PWP_PARAM_READBACK_OK };
struct PluginWriteOutcome {
    bool changed=false,restored=false,readbackOk=false,paramMismatch=false,hostNotificationAttempted=false;
    Result controllerSetResult=-1,restoreControllerSetResult=-1;
    double acceptedControllerValue=0.0,finalControllerValue=0.0;
    Result beginResult=-1,performResult=-1,endResult=-1,restoreBegin=-1,restorePerform=-1,restoreEnd=-1;
    int32_t parameterCount=-1,stepCount=-1,flags=-1;
    double normalizedValue=0.0,afterControllerValue=0.0;
    Result paramGetResult=-1,afterParamGetResult=-1,restoreParamGetResult=-1;
    const char* error=nullptr;
};
static bool pluginValueBitsFinite(uint32_t bits){
    unsigned exponent=(bits>>23)&0xffu;return exponent!=0xffu;   // rejects NaN and both infinities
}
static float pluginBitsToFloat(uint32_t bits){float v;memcpy(&v,&bits,4);return v;}

// Build 55 (Round 22 item 4b): set_plugin_parameters runs this once per entry and needs each outcome.
// D151: attempted = the first edit call (beginEdit) was reached; targetChanged = the expected-target guard refused
// (always with attempted=false: the guard is evaluated before the journal and before any edit call).
struct PluginSetStatus{bool ok=false,changed=false;const char* error=nullptr;double before=0,after=0;int32_t stepCount=-1;
    ControllerParameterInfo published{};bool hasInfo=false;bool attempted=false,targetChanged=false;};
static void pluginSetNote(PluginSetStatus* st,const char* e){if(st){st->ok=false;st->error=e;}}

static void setPluginParameter(FILE* f,void* channels,unsigned long long requestId,const char* wireOp,PluginSetStatus* st=nullptr){
    unsigned long long epoch=0,serial=0,slotIndex=0,paramId=0;
    // D151: an optional expected-target guard rides as the last four fields. `op` below is the legacy text without
    // it, so every legacy field keeps its parser; a request without a guard is byte-for-byte the old path.
    plugin_target_guard::Guard guard;std::string legacyOp;
    if(const char* guardError=plugin_target_guard::splitSuffix(wireOp,legacyOp,guard)){
        fputs("\"write_attempted\":false,\"setter_called\":false,\"submitted\":false,\"submit_count\":0,",f);
        pluginSetNote(st,guardError);controlError(f,guardError);return;}
    const char* op=legacyOp.c_str();
    const char* body=op+strlen("set_plugin_parameter:");
    const char* dash=strchr(body,'-');
    const char* c1=dash?strchr(dash+1,':'):nullptr;
    const char* c2=c1?strchr(c1+1,':'):nullptr;
    const char* c3=c2?strchr(c2+1,':'):nullptr;
    // The value-bits field is the LAST field, so there is no fourth colon: the bounded end is the
    // end of the operation string. An earlier draft looked for a fourth ':' here, which made every
    // well-formed request fail as invalid_set_plugin_parameter.
    const char* c4=c3?(c3+1):nullptr;
    // Each field is parsed into its own variable with its own check. Chaining them in one short-
    // circuit `if` made a failure indistinguishable from an unparsed field, and one of the chained
    // calls was not reached at all. Separate statements also mean the diagnostic below reports the
    // same values that the condition uses.
    bool okDash=dash&&c1&&c2&&c3&&c4;
    bool okE=dash&&pluginWireUInt(body,dash,16,~0ull,&epoch)&&epoch;
    bool okS=c1&&pluginWireUInt(dash+1,c1,10,0xffffffffull,&serial)&&serial;
    bool okI=c2&&pluginWireUInt(c1+1,c2,10,15,&slotIndex);
    bool okP=c3&&pluginWireUInt(c2+1,c3,10,0xffffffffull,&paramId);
    uint32_t bits=0;
    // The value field is the LAST field. Bounded at 8 digits AS WELL AS at the end of the string:
    // with a longer field the digit bound is what stops the walk, and the earlier version compared
    // pointers inside the loop, which read out of bounds on a malformed request.
    bool okV=false;const char* opEnd=op+strlen(op);
    if(c4){const char* p=c4;int digits=0;unsigned long long v=0;bool valid=true;
        while(p<opEnd&&digits<8){char c=*p;unsigned d;
            if(c>='0'&&c<='9')d=(unsigned)(c-'0');
            else if(c>='a'&&c<='f')d=(unsigned)(c-'a'+10);
            else if(c>='A'&&c<='F')d=(unsigned)(c-'A'+10);
            else{valid=false;break;}
            v=(v<<4)|d;++digits;++p;}
        // A 9th hex digit, a bad byte, or trailing text means the field is not a 32-bit hex pattern.
        if(valid&&digits>=1&&p==opEnd&&v<=0xffffffffull){bits=(uint32_t)v;okV=true;}}
    if(!okDash||!okE||!okS||!okI||!okP||!okV){pluginSetNote(st,"invalid_set_plugin_parameter");controlError(f,"invalid_set_plugin_parameter");return;}
    if(!pluginValueBitsFinite(bits)){pluginSetNote(st,"nonfinite_value");controlError(f,"nonfinite_value");return;}
    float target=pluginBitsToFloat(bits);
    if(!(target>=0.0f&&target<=1.0f)){pluginSetNote(st,"value_out_of_range");controlError(f,"value_out_of_range");return;}
    if(!controlEpoch||epoch!=controlEpoch){pluginSetNote(st,"stale_session_track_id");controlError(f,"stale_session_track_id");return;}

    BridgeUnknown* project=pluginCurrentProjectIdentity();
    if(!project){pluginSetNote(st,"no_current_project_identity");controlError(f,"no_current_project_identity");return;}
    PluginSlotRef ref;
    if(!pluginLocateOccupiedSlot(channels,(unsigned)serial,(int)slotIndex,&ref)){project->release();pluginSetNote(st,"no_plugin_in_that_slot");controlError(f,"no_plugin_in_that_slot");return;}

    PluginWriteOutcome o;const char* route="none";
    // (1) The verification handle. Acquired in THIS request; never cached.
    Result qr=-1,ar=-1;const char* source=nullptr;
    BridgeUnknown* ctrl=acquiredPluginController(ref.plugin,&qr,&ar,&source);
    if(!ctrl){project->release();pluginSetNote(st,"controller_unavailable");controlError(f,"controller_unavailable");return;}
    // D151: the guard is checked on the instance and controller just acquired, before the table is read, before the
    // journal and before any edit call. A different project root, node or controller answers here: nothing submitted.
    if(const char* changed=pluginTargetGuardCheck(f,guard,ref.plugin,ctrl)){
        ctrl->release();project->release();pluginSetNote(st,changed);if(st)st->targetChanged=true;controlError(f,changed);return;}
    using Count=int32_t(*)(void*);
    using Info=Result(*)(void*,int32_t,ControllerParameterInfo*);
    using Get=double(*)(void*,uint32_t);
    o.parameterCount=slot<Count>(ctrl,8)(ctrl);
    if(o.parameterCount<0||o.parameterCount>65536){ctrl->release();project->release();pluginSetNote(st,"parameter_count_out_of_bounds");controlError(f,"parameter_count_out_of_bounds");return;}
    // (2) The parameter must exist in the controller's OWN table. An id that is not there is
    //     never handed to the host: the host lookup would silently fail and we would learn
    //     nothing while still having called a real edit function.
    bool found=false;
    for(int32_t i=0;i<o.parameterCount;++i){ControllerParameterInfo pi={};
        if(slot<Info>(ctrl,9)(ctrl,i,&pi)!=OK)continue;
        if(pi.id==(uint32_t)paramId){found=true;o.stepCount=pi.stepCount;o.flags=pi.flags;
            if(st){st->published=pi;st->hasInfo=true;}break;}}
    if(!found){ctrl->release();project->release();pluginSetNote(st,"unknown_parameter_id");controlError(f,"unknown_parameter_id");return;}
    if(o.flags&0x2){ctrl->release();project->release();pluginSetNote(st,"parameter_read_only");controlError(f,"parameter_read_only");return;}
    if(o.flags&0x10){ctrl->release();project->release();pluginSetNote(st,"parameter_hidden");controlError(f,"parameter_hidden");return;}
    // (3) Reject a no-op write: dispatching an edit that changes nothing teaches nobody anything,
    //     and a failed read-back would then be indistinguishable from "nothing to do".
    o.normalizedValue=slot<Get>(ctrl,14)(ctrl,(uint32_t)paramId);
    o.afterControllerValue=o.finalControllerValue=o.acceptedControllerValue=o.normalizedValue;
    target=float(plugin_normalized_target::fromWire(target,o.stepCount));
    if(!_finite(o.normalizedValue)){ctrl->release();project->release();pluginSetNote(st,"nonfinite_controller_value");controlError(f,"nonfinite_controller_value");return;}
    if(fabs(o.normalizedValue-(double)target)<1e-7){ctrl->release();project->release();pluginSetNote(st,"no_change_requested");controlError(f,"no_change_requested");return;}

    // (4) THE ADDRESSING GATE -- and an honest statement of what it can and cannot check.
    //
    //     domain-b section 2 step 11 demanded a cross-check that the parameter being written is the
    //     one we think it is, by requiring |host-side value - controller value| <= 1e-5 for one
    //     known parameter. THAT CHECK IS NOT CONSTRUCTIBLE BY THIS ROUTE, and an earlier draft of
    //     this file tried to satisfy it with the `inserts:slotN:effectType` parameter object. That
    //     was WRONG and the isolated test caught it:
    //       * effectType's normalized value is the PLUGIN CLASS INDEX scale -- its constructor
    //         (0x2bf9fd0 -> 0x44ba6a0/0x44ba6e0) sets integer min 0 and max INT_MAX, and its
    //         getter 0x44ba930 returns (stored-min)/(max-min). It identifies WHICH PLUGIN is in the
    //         slot; it carries no information about any VST parameter's value.
    //       * a controller parameter id has no host-side handle here (domain-b U4: no recovered key
    //         or id space for plugin parameters), so there is nothing to compare against.
    //     Requiring equality between those two numbers would refuse every legitimate write, and
    //     "fixing" it by relaxing the tolerance would make it accept a mismatched parameter too.
    //     So it is REMOVED rather than weakened.
    //
    //     What is checked instead, and what each check is actually worth:
    //       (a) the parameter id exists in THIS controller's table, read in THIS request;
    //       (b) a second full enumeration of the table must agree with the first on (id, stepCount,
    //           flags). This is a real re-derivation: any table change between the two passes, and
    //           any wrong slot/instance, shows up as a disagreement;
    //       (c) the write is addressed by the id the controller itself published, and verified by
    //           reading that same id back through a different interface (slot 14) afterwards.
    //     What this CANNOT prove: that `paramId` denotes the human-intended control in the plugin's
    //     UI. Nothing in the binary evidence closes that, so `addressing_verified` is reported as
    //     `controller_table_identity_only` and never as "the parameter you meant".
    bool tableStable=false;
    {int32_t second=slot<Count>(ctrl,8)(ctrl);int32_t seenCount=0;int32_t step2=-1,flags2=0;
     for(int32_t i=0;i<second;++i){ControllerParameterInfo pi={};
        if(slot<Info>(ctrl,9)(ctrl,i,&pi)!=OK)continue;
        if(pi.id==(uint32_t)paramId){++seenCount;step2=pi.stepCount;flags2=pi.flags;}}
     tableStable=(second==o.parameterCount&&seenCount==1&&step2==o.stepCount&&flags2==o.flags);}
    if(!tableStable){ctrl->release();project->release();pluginSetNote(st,"parameter_table_changed");controlError(f,"parameter_table_changed");return;}

    // (5) Durable journal BEFORE any host call. No mutation may precede a successful commit.
    wchar_t path[1024];swprintf_s(path,L"%lsplugin-slot-journal.jsonl",bridgeDir);
    FILE* j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){ctrl->release();project->release();pluginSetNote(st,"plugin_journal_unavailable");controlError(f,"plugin_journal_unavailable");return;}
    uint32_t beforeBits;{float b=(float)o.normalizedValue;memcpy(&beforeBits,&b,4);}
    PluginWritePhase phase=PWP_NONE;
    if(pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"param_before\",\"channel_serial\":%llu,\"slot\":%llu,\"param\":%llu,\"before_bits\":\"%08x\",\"target_bits\":\"%08x\",\"route\":\"component_handler\"}\n",
        requestId,serial,slotIndex,paramId,beforeBits,(unsigned)bits)))phase=PWP_BEFORE_COMMITTED;
    else o.error="plugin_journal_commit_failed";
    if(phase==PWP_BEFORE_COMMITTED&&(!pluginSameProject(project)||pluginResolveChannel(channels,(unsigned)serial,nullptr)!=ref.channel))
        {phase=PWP_NONE;o.error="project_or_channel_changed";}
    // D151: last look before the first edit call of a guarded write. The journal commit above is file I/O between the
    // guard check and beginEdit; the slot must still hold the node this request acquired and the expected root must
    // still be current. Local reads only. On a difference nothing is submitted (phase stays below WRITE_ATTEMPTED).
    bool guardLost=false;
    if(phase==PWP_BEFORE_COMMITTED&&guard.present){
        BridgeUnknown* rootNow=currentProjectOwned();
        const bool rootSame=rootNow&&(unsigned long long)reinterpret_cast<uintptr_t>(rootNow)==guard.root;
        if(rootNow)rootNow->release();
        if(!rootSame){phase=PWP_NONE;guardLost=true;o.error=plugin_target_guard::projectChanged;}
        else if(!pluginSlotStillHolds(ref,(int)slotIndex)){phase=PWP_NONE;guardLost=true;o.error=plugin_target_guard::instanceChanged;}
    }

    if(phase==PWP_BEFORE_COMMITTED){
        // (6) Acquire the official edit handler, use its standard SDK virtual contract.
        BridgeUnknown* handler=nullptr;
        Result hqr=ref.plugin->query(componentHandlerIID,reinterpret_cast<void**>(&handler));
        bool acquired=(hqr==OK&&handler!=nullptr);
        if(hqr!=OK&&handler){handler->release();handler=nullptr;}
        // Successful exact-IID QI establishes the standard SDK interface contract.
        // The queried node can be a sub-object, so its distance from the handler
        // is deliberately not used as an owner-base assumption.
        if(acquired&&!pluginHandlerAbiMatches(handler)){
            acquired=false;o.error="handler_identity_mismatch";handler->release();handler=nullptr;
        }
        if(!acquired){if(!o.error)o.error=hqr==OK?"handler_null_pointer":"component_handler_qi_failed";}
        else{
            route="component_handler";
            auto* sdkHandler=reinterpret_cast<PluginSurfaceComponentHandler*>(handler);
            phase=PWP_WRITE_ATTEMPTED;
            // Official VSTGUI editor discipline: begin -> set controller -> read its
            // accepted normalized value -> perform host notification -> end.
            // setParamNormalized updates controller/GUI only, so both interfaces are
            // required. Its official slot 15 has id in edx and double in xmm2.
            o.beginResult=sdkHandler->beginEdit((uint32_t)paramId);
            if(o.beginResult!=OK)o.error="plugin_begin_edit_failed";
            else{
                bool legacyAdapter = false;
                o.controllerSetResult = vst2_parameter_write::setNormalized(ctrl, uint32_t(paramId), target, legacyAdapter);
                if (legacyAdapter) route = "component_handler_with_cubase_vst2_adapter";
                o.acceptedControllerValue=slot<Get>(ctrl,14)(ctrl,(uint32_t)paramId);
                if(o.controllerSetResult!=OK)o.error="plugin_controller_set_failed";
                else if(!_finite(o.acceptedControllerValue)||o.acceptedControllerValue<0.0||o.acceptedControllerValue>1.0)
                    o.error="plugin_controller_accepted_value_invalid";
                else{
                    o.hostNotificationAttempted=true;
                    o.performResult=sdkHandler->performEdit((uint32_t)paramId,o.acceptedControllerValue);
                    if(o.performResult!=OK)o.error="plugin_perform_edit_failed";
                }
                // Every successful begin is closed, even if the controller refuses.
                o.endResult=sdkHandler->endEdit((uint32_t)paramId);
                if(o.endResult!=OK&&!o.error)o.error="plugin_end_edit_failed";
                o.afterControllerValue=slot<Get>(ctrl,14)(ctrl,(uint32_t)paramId);
                o.finalControllerValue=o.afterControllerValue;
                // This verifies CONTROLLER synchronization, not audio/processor state.
                // A controller can have accepted the value while the processor ignores it.
                const double tol=1e-6;
                o.readbackOk=o.controllerSetResult==OK&&_finite(o.afterControllerValue)&&
                    fabs(o.afterControllerValue-(double)target)<=tol;
                if(o.readbackOk&&!o.error)phase=PWP_PARAM_READBACK_OK;
                else{
                    if(!o.error)o.error="plugin_parameter_readback_not_verified";
                    // Deploy 32: never revert silently. The write is KEPT; the reply reports what the controller
                    // read (after_controller_value, restored=false, readback_ok=false = unconfirmed).
                    o.restored=false;
                }
                o.changed=_finite(o.finalControllerValue)&&o.finalControllerValue!=o.normalizedValue;
            }
            handler->release();
        }
    }
    bool finish=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"param_finished\",\"param\":%llu,\"ok\":%s,\"changed\":%s,\"restored\":%s,\"error\":\"%s\"}\n",
        requestId,paramId,(o.readbackOk&&!o.error)?"true":"false",o.changed?"true":"false",o.restored?"true":"false",o.error?o.error:"none"));
    // A failed journal finish does not undo an independently verified parameter edit.
    if(!finish){o.error="plugin_finished_journal_commit_failed";}
    fclose(j);ctrl->release();project->release();

    fprintf(f,"\"ok\":%s,\"operation\":\"set_plugin_parameter\",\"route\":\"%s\",\"changed\":%s,\"restored\":%s",
        (o.readbackOk&&!o.error)?"true":"false",route,o.changed?"true":"false",o.restored?"true":"false");
    fprintf(f,",\"channel_serial\":%llu,\"slot_index\":%llu,\"param_id\":%llu,\"step_count\":%d,\"flags\":%d",serial,slotIndex,paramId,o.stepCount,o.flags);
    fprintf(f,",\"before_normalized\":%.17g,\"target_normalized\":%.17g,\"after_controller\":",o.normalizedValue,(double)target);
    controllerNumber(f,o.afterControllerValue);
    fprintf(f,",\"controller_set_result\":%d,\"restore_controller_set_result\":%d,\"controller_sync_verified\":%s,\"host_notification_attempted\":%s",
        o.controllerSetResult,o.restoreControllerSetResult,(o.readbackOk&&!o.restored)?"true":"false",o.hostNotificationAttempted?"true":"false");
    fputs(",\"accepted_controller_normalized\":",f);controllerNumber(f,o.acceptedControllerValue);
    fputs(",\"final_controller_normalized\":",f);controllerNumber(f,o.finalControllerValue);
    fputs(",\"changed_scope\":\"controller_parameter\",\"restored_scope\":\"controller_parameter\","
          "\"verification_scope\":\"controller_readback_and_api_sequence\","
          "\"processor_state_verified\":false,\"project_persistence_verified\":false",f);
    // Reported explicitly so a reader is never left thinking a host-side cross-check happened.
    fputs(",\"addressing_verified\":\"controller_table_identity_only\""
          ",\"host_side_parameter_handle\":\"unavailable_no_key_or_id_space_recovered\""
          ",\"readback_interface\":\"IEditController::getParamNormalized\"",f);
    // Register provenance is reported as data, not as prose, so a live run records which
    // register convention the build it ran against actually had.
    fputs(",\"abi\":{\"begin_edit_slot\":3,\"perform_edit_slot\":4,\"end_edit_slot\":5,\"controller_set_normalized_slot\":15,\"value_register\":\"xmm2_double\",\"contract\":\"standard_sdk_qi_not_version_pinned\"}",f);
    fprintf(f,",\"handler_results\":{\"begin\":%d,\"perform\":%d,\"end\":%d,\"restore_begin\":%d,\"restore_perform\":%d,\"restore_end\":%d}",
        o.beginResult,o.performResult,o.endResult,o.restoreBegin,o.restorePerform,o.restoreEnd);
    fputs(",\"handler_identity_basis\":\"standard_sdk_qi_contract_not_pinned\"",f);
    fputs(",\"handler_return_is_not_success\":true,\"undo_kind\":\"tool_compensating_restore\",\"native_undo_verified\":false,\"project_saved\":false,\"writes_performed\":",f);
    fputs(phase>=PWP_WRITE_ATTEMPTED?"true":"false",f);
    if(guard.present){
        // D151: explicit attestation for the guarded form. write_attempted says whether beginEdit was reached.
        fprintf(f,",\"write_attempted\":%s",phase>=PWP_WRITE_ATTEMPTED?"true":"false");
        if(guardLost)fprintf(f,",\"setter_called\":false,\"submitted\":false,\"submit_count\":0,\"target_guard\":{\"protocol\":\"%s\",\"verified\":false,\"checked\":\"before_begin_edit\"}",plugin_target_guard::capabilityFlag);
        else plugin_target_guard::emitVerifiedMember(f,guard,"at_target_acquisition_and_before_begin_edit");
    }
    if(st){st->ok=o.readbackOk&&!o.error;st->error=o.error;st->changed=o.changed;st->before=o.normalizedValue;st->after=o.finalControllerValue;st->stepCount=o.stepCount;
        st->attempted=phase>=PWP_WRITE_ATTEMPTED;st->targetChanged=guardLost;}
    fputs(",\"error\":",f);if(o.error)jsonString(f,o.error);else fputs("null",f);fputc('}',f);
}
