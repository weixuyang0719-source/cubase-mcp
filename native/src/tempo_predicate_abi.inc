// ABI RESOLUTION for the class-predicate slot, because the control experiment's own verdict is void.
//
// THE CHAIN OF REASONING, and each link is a measurement:
//
//   1. `inspect_tempo_self` called `slot<Predicate>(project,7)(project, name, false)` for nine tempo
//      class names and got nine YES answers. Written up as "the object IS a tempo class".
//   2. That cannot be right: nine single-inheritance names cannot all match one object with
//      includeDerived=false, and the object's vtable RVA (`0x60f6970`) is documented elsewhere in
//      this repository as the MIDI edit aggregate.
//   3. `inspect_tempo_self_verify` fed the same slot a name nothing can be (`ZZ_NoSuchClass_9f2c`)
//      and got TRUE, then declared the predicate a RUBBER STAMP.
//   4. But the control used the SAME declared ABI as the thing it was testing. So if the ABI is
//      wrong, both readings are garbage and the control proves nothing. This probe resolves that.
//
// WHAT THE CODE AT THE SLOT ACTUALLY IS. `inspect_tempo_self_slots` returned the predicate slot's
// RVA as `0x3175050` and its first bytes as
//
//     4883ec28            sub  rsp,0x28
//     488b8990000000      mov  rcx,[rcx+0x90]      <- a MEMBER, not the object
//     4885c9              test rcx,rcx
//     740f                jz   +0xf
//     488b01              mov  rax,[rcx]
//     ff5008              call qword ptr [rax+8]
//     f20f...             movss/movsd xmm0,[rip+..]   <- returns in XMM0
//
// two facts follow, and they are the reason for this probe:
//
//   * The function returns in XMM0 (a float or double), NOT in AL. Declaring it `bool(*)(...)` means
//     the caller reads `al`, which this function never writes -- so the "answer" was whatever
//     garbage happened to be in AL. A constant garbage value would produce exactly the observed
//     nine-of-nine and the observed true-for-an-impossible-name.
//   * The function IGNORES its second argument for the member lookup: it reads `[rcx+0x90]` before
//     anything else. If the class name is only used inside the virtual call, then this slot is not a
//     class predicate at all, and the whole `slot(...,7)` convention in this repository is wrong.
//
// SO THIS PROBE MEASURES THE ABI INSTEAD OF ASSUMING IT:
//
//   * calls the slot as a BOOL-returning function and records AL;
//   * calls it as a DOUBLE-returning function and records XMM0;
//   * repeats both with the SAME name, because a stable answer means a real return value while a
//     fluctuating one means uninitialised register garbage;
//   * also records RAX, which is where a structure-return or a pointer-return would put its result.
//
// Read-only. The calls are the same single call the earlier probes made, on the same object.

static void inspectTempoPredicateAbi(FILE* f){
    BridgeUnknown* project=currentProjectOwned();
    if(!project){controlError(f,"no_current_project");return;}
    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));

    void* vtable=nullptr;
    if(!nativePointerAt(project,0,&vtable)||!vtable){
        project->release();controlError(f,"project_vtable_unreadable");return;
    }
    const size_t vtableRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(vtable)-host);
    void* slotAddress=nullptr;
    if(!nativePointerAt(vtable,7*sizeof(void*),&slotAddress)||!slotAddress){
        project->release();controlError(f,"predicate_slot_unreadable");return;
    }
    const size_t slotRva=static_cast<size_t>(reinterpret_cast<unsigned char*>(slotAddress)-host);

    // The member the function reads before it looks at anything else. Reading it is a plain memory
    // read at a known offset; if it is null the function short-circuits, which is itself the answer
    // to "why does this always return the same thing".
    void* member=nullptr;
    const bool memberReadable=nativePointerAt(project,0x90,&member);

    fprintf(f,"\"ok\":true,\"read_only\":true,"
              "\"method\":\"resolve the class-predicate slot's real ABI by calling it through two "
              "different declared return types and comparing, plus a repeat for determinism\","
              "\"object\":\"%p\",\"vtable_rva\":\"%zx\",\"slot_rva\":\"%zx\","
              "\"vtable_is_known_midi_edit_aggregate\":%s,"
              "\"declared_abi_used_by_every_earlier_probe\":\"bool(*)(void*,const char*,bool) -- "
              "reads the return value from AL\","
              "\"observed_body\":\"sub rsp,0x28 ; mov rcx,[rcx+0x90] ; test rcx,rcx ; jz ; "
              "mov rax,[rcx] ; call [rax+8] ; movss xmm0,[rip+..] -- returns in XMM0 and never "
              "writes AL\","
              "\"member_0x90\":",
            (void*)project,vtableRva,slotRva,
            vtableRva==0x60f6970?"true":"false");
    if(memberReadable)fprintf(f,"\"%p\"",member);else fputs("null",f);
    fputc(',',f);

    static const char* names[]={"ZZ_NoSuchClass_9f2c","MTempoTrackEvent","CWnd"};
    static const int nameCount=3;
    // Declared as returning DOUBLE, because the body was measured to leave its result in XMM0 and
    // to never write AL. A double-returning declaration reads XMM0, which is the register the
    // function actually uses; the bool declaration that every earlier probe used reads AL, which
    // this function never touches. The bool form is still called ONCE per name as a control, so the
    // two declarations are compared under identical conditions.
    using DoubleForm=double(*)(void*,const char*,bool);
    using BoolForm=bool(*)(void*,const char*,bool);
    DoubleForm asDoubleForm=slot<DoubleForm>(project,7);
    BoolForm asBoolForm=slot<BoolForm>(project,7);

    fputs("\"calls\":[",f);
    bool first=true;
    for(int index=0;index<nameCount;++index){
        for(int repeat=0;repeat<2;++repeat){
            const double asDouble=asDoubleForm(project,names[index],false);
            const bool asBool=asBoolForm(project,names[index],false);
            if(!first)fputc(',',f);
            first=false;
            fprintf(f,"{\"name\":\"%s\",\"repeat\":%d,\"as_double\":%.10g,\"as_bool\":%s,"
                      "\"as_double_is_a_truth_value\":%s}",
                    names[index],repeat,asDouble,asBool?"true":"false",
                    (asDouble==0.0||asDouble==1.0)?"true":"false");
        }
    }
    fputc(']',f);

    fputs(",\"how_to_read_this\":\"If as_bool is constant across all six calls while as_double is 0 "
          "or 1 depending on the NAME, then the slot returns a double and every earlier bool-typed "
          "reading of it was garbage -- which would mean the nine-of-nine result and the "
          "impossible-name result are BOTH artefacts of the wrong ABI, and the predicate cannot be "
          "pronounced a rubber stamp from either. If as_double is constant and as_bool fluctuates, "
          "the reverse. If both are constant regardless of name, the slot genuinely ignores its "
          "argument.\"",f);
    fprintf(f,"}");
    project->release();
}
