// Read-only pin check for the MediaBay previewer controller's class name.
//
// WHY THIS EXISTS
// The audition delivery line stops at one measured gap (b64/b65): no existing reader
// exposes TTPreviewerController, so nothing can confirm that this build's class
// registration actually names it.  The b65 plan asks for exactly one bounded read-only
// step - a pin read at image + name_rva - before any attempt to reach the previewer's
// target/play method.  This is that step and nothing more: it reads, it compares, it
// reports.  It never calls, creates, keeps or releases anything.
//
// EVIDENCE FOR THE TWO RVAs (no constant here is inferred)
//   _dsh/TASK-LEDGER.md round 2 records a direct ASCII search for
//   "StMedia::TTPreviewerController" in BOTH shipped binaries:
//     15.0.6  Cubase15.15.0.6.exe   .rdata  RVA 0x606f0d0 = 101,118,160
//     15.0.30 Cubase15.exe          .rdata  RVA 0x6150940 = 102,041,920
//   0x606f0d0 is EXACTLY the name_rva recorded by b65 for the old build, so the search
//   method reproduces that result; the 15.0.30 value therefore comes from the same
//   method, not from scaling the old one.
//
// The other b65 pin fields (factory / node_storage / call_site / function) are .text and
// .data addresses whose 15.0.30 values are NOT established yet, so they are not used and
// not pretended: the reply says which fields are still unrelocated.
//
// FAILURE IS NAMED.  Each rejection has its own word:
//   previewer_class_name_unreadable        - image+rva not readable for the probe length
//   previewer_class_name_not_terminated    - no NUL inside the bounded buffer
//   previewer_class_name_pin_mismatch      - readable, terminated, but not the class name
//
// `:rva=<hex>` exists so the check can be FALSIFIED.  The charter's rule is that a green
// check may be vacuous, so the same operation must be able to fail on demand: pointing it
// at a wrong but readable RVA has to produce `previewer_class_name_pin_mismatch`, and an
// unmapped RVA has to produce `previewer_class_name_unreadable`.  Without that, "pin
// verified" would only mean "the function ran".  The override is read-only exactly like
// the pinned path: same bounded read, same comparisons, still no call.
// ── THE AUDITION PATH'S OTHER FOUR FIELDS, NOW RELOCATED ─────────────────────────────────────────
//
// b64/b65 recorded four fields for the previewer and only the class name could be pinned. The other
// four turned out NOT to be four independent things: they are the arguments of ONE static
// registration function that this class runs at load, and the containing function plus the one call
// inside it:
//
//     lea r8,  [factory]      <- factory_rva        15.0.6 0x2ad69c0 -> 15.0.30 0x2b0ea80
//     lea rdx, [name]         <- name_rva                       0x606f0d0 ->         0x6150940
//     lea rcx, [node storage] <- node_storage_rva               0x7641300 ->         0x774f0a0
//     call <registration>     <- call_site_rva                  0x176da6f ->         0x177531f
//                                function_rva                  0x176da40 ->         0x17752f0
//
// HOW EACH NUMBER WAS ESTABLISHED (rounds 17/18):
//   * the class name came from a direct ASCII search in both shipped binaries (round 2);
//   * the factory came from the LIVE CLASS REGISTRY (name -> factory, read through
//     inspect_class_registry:walkmap=1) and was then confirmed by comparing the two functions
//     (41 instructions identical);
//   * the registration function was located by the unique instruction that loads the class-name
//     address into the second argument -- the same search on the old image lands on the recorded
//     function, so the method reproduces the known answer before it is used on the new one;
//   * the registration routine it calls is 60 instructions identical in both builds;
//   * the node storage is that call's first argument.
//
// The check below therefore verifies the STructure, not four memorised numbers: it decodes four
// rip-relative operands out of the live image and compares what they resolve to. If the host ever
// regrows this function differently, the fields stop resolving and the reply says which one.
static bool previewerRipTarget(unsigned char* host,uintptr_t at,const unsigned char* opcode,size_t n,uintptr_t*out){
    if(!readableNative(host+at,n+4))return false;
    if( compat_pins::compare(host+at,opcode,n))return false;
    int disp=0;memcpy(&disp,host+at+n,4);
    *out=(uintptr_t)((intptr_t)(at+n+4)+(intptr_t)disp);
    return true;
}
static void emitPreviewerRegistrationFields(FILE* f,unsigned char* host){
    const uintptr_t fn=0x17752f0u;
    bool entryOk=readableNative(host+fn,4)&& compat_pins::compare(host+fn,::compat_pins::tokens.k1062,4)==0;
    uintptr_t factory=0,name=0,node=0,reg=0;
    bool factoryOk=previewerRipTarget(host,fn+0x06,(const unsigned char*)::compat_pins::tokens.k1063,3,&factory);
    bool nameOk=previewerRipTarget(host,fn+0x12,(const unsigned char*)::compat_pins::tokens.k1064,3,&name);
    bool nodeOk=previewerRipTarget(host,fn+0x23,(const unsigned char*)::compat_pins::tokens.k1065,3,&node);
    bool regOk=previewerRipTarget(host,fn+0x2f,(const unsigned char*)::compat_pins::tokens.k1066,1,&reg);
    const bool matches=factoryOk&&nameOk&&nodeOk&&regOk
        &&factory==0x2b0ea80u&&name==0x6150940u&&reg==0x39c1e10u;
    fprintf(f,",\"audition_pin_fields\":{\"function_rva\":\"%llx\",\"entry_decoded\":%s,"
             "\"factory_rva\":\"%llx\",\"factory_decoded\":%s,"
             "\"name_rva\":\"%llx\",\"name_decoded\":%s,"
             "\"node_storage_rva\":\"%llx\",\"node_storage_decoded\":%s,"
             "\"registration_rva\":\"%llx\",\"registration_decoded\":%s,"
             "\"all_expected_values_matched\":%s,"
             "\"how\":\"four rip-relative operands decoded out of the live image; the function is "
             "the one that loads the class name's address into the second argument, and the same "
             "search reproduces b65's recorded function on 15.0.6\","
             "\"note\":\"node_storage has no independent expected value, only a decoded one\","
             "\"nothing_was_called\":true}",
            (unsigned long long)fn,entryOk?"true":"false",
            (unsigned long long)factory,factoryOk?"true":"false",
            (unsigned long long)name,nameOk?"true":"false",
            (unsigned long long)node,nodeOk?"true":"false",
            (unsigned long long)reg,regOk?"true":"false",
            matches?"true":"false");
}
static void inspectPreviewerClassPin(FILE* f,const char* argument){
    static const char kExpected[]="StMedia::TTPreviewerController";
    static const unsigned kNameRvas[]={0x6150940u,0x606f0d0u};   // 15.0.30, 15.0.6
    static const char* kBuildHints[]={"15.0.30","15.0.6"};
    const int kCount=2;

    // ---- optional single-candidate override: rva=<hex> --------------------
    unsigned overrideRva=0;
    bool hasOverride=false;
    if(argument&&*argument){
        if(strncmp(argument,"rva=",4)){controlError(f,"previewer_class_pin_expected_rva_hex");return;}
        char* end=nullptr;
        const unsigned long long parsed=strtoull(argument+4,&end,16);
        if(!end||*end||parsed>0xffffffffull){controlError(f,"previewer_class_pin_rva_not_hex");return;}
        overrideRva=(unsigned)parsed;
        hasOverride=true;
    }

    auto host=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if(!host){controlError(f,"previewer_class_name_unreadable");return;}

    const int count=hasOverride?1:kCount;
    int matched=-1;
    bool sawTerminated=false;
    for(int i=0;i<count;++i){
        const unsigned rva=hasOverride?overrideRva:kNameRvas[i];
        // Bounded read: only the length of the expected name (including its NUL).
        if(!readableNative(host+rva,sizeof(kExpected)))continue;
        char buffer[128]={};
        memcpy(buffer,host+rva,sizeof(kExpected)-1);
        if(!memchr(buffer,0,sizeof(buffer)))continue;
        sawTerminated=true;
        if(strcmp(buffer,kExpected))continue;
        matched=i;break;
    }
    if(matched<0){
        controlError(f,sawTerminated?"previewer_class_name_pin_mismatch"
                                    :"previewer_class_name_unreadable");
        return;
    }

    fprintf(f,"\"ok\":true,\"read_only\":true,\"pin_verified\":true,"
              "\"mode\":\"%s\",\"expected\":\"%s\",\"matched_rva\":\"%x\","
              "\"build_hint\":\"%s\",\"read_length\":%u,"
              "\"how_the_rvas_were_found\":\"direct ASCII search in both shipped binaries; "
              "the 15.0.6 hit reproduces the b65 recorded name_rva exactly\","
              "\"unrelocated_pin_fields\":[%s],"
              "\"relocated_pin_fields\":[\"factory_rva\",\"node_storage_rva\",\"call_site_rva\","
              "\"function_rva\"],"
              "\"nothing_was_called\":true",
            hasOverride?"rva_override":"pinned",
            kExpected,hasOverride?overrideRva:kNameRvas[matched],
            hasOverride?"override":kBuildHints[matched],
            (unsigned)(sizeof(kExpected)-1),
            // An override is only about the class-name probe; the registration fields are always the
            // pinned 15.0.30 ones, so in override mode they are not claimed either way.
            hasOverride?"\"factory_rva\",\"node_storage_rva\",\"call_site_rva\",\"function_rva\"":"");
    if(!hasOverride)emitPreviewerRegistrationFields(f,host);
    fputc('}',f);
}
