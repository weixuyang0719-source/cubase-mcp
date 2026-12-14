// Stored MMidiController payloads only. The CC constructor/accessor chain was
// decoded independently; sharing the note's conversion is a measured code identity,
// not an inference from field names or a note velocity declaration.
static bool midiControllerRawLayout(const unsigned char* host){
    struct Signature{size_t rva;const char* bytes;size_t size;};
    const Signature signatures[]={
        {0x1bb4d72,::compat_pins::tokens.k423,32},
        {0x1bb2250,::compat_pins::tokens.k424,5},
        {0x1bb2260,::compat_pins::tokens.k425,21},
        {0x431be90,::compat_pins::tokens.k426,54},
    };
    if(!host)return false;
    for(const auto&s:signatures)if(!readableNative(host+s.rva,s.size)|| compat_pins::compare(host+s.rva,s.bytes,s.size))return false;
    const int indices[]={6,8};const size_t functions[]={0x1bb2250,0x1bb2260};
    for(int i=0;i<2;++i){void* pointer=nullptr;if(!nativePointerAt((void*)(host+0x5f3d550),indices[i]*8,&pointer)||pointer!=host+functions[i])return false;}
    const size_t rvas[]={0x5eccf38,0x5f0e960,0x5f0e958};const double expected[]={0.5,128.0,126.0};
    for(int i=0;i<3;++i){double actual=0;if(!readableNative(host+rvas[i],8))return false;memcpy(&actual,host+rvas[i],8);if(actual!=expected[i])return false;}
    return true;
}
static bool midiControllerRawFields(void* child,const unsigned char* host,bool confirmed,
        int* controller,int* value,double* normalized,const char** error=nullptr){
    auto refuse=[error](const char* why){if(error)*error=why;return false;};
    if(error)*error="";
    if(!child||!host||!confirmed)return refuse("unsupported_controller_layout_or_null_object");
    uintptr_t address=reinterpret_cast<uintptr_t>(child);
    if(address<0x20||address>UINTPTR_MAX-0x50)return refuse("controller_object_address_out_of_range");
    auto main=reinterpret_cast<unsigned char*>(address-0x20);
    if(!readableNative(main,0x70))return refuse("controller_payload_unreadable");
    void *mv=nullptr,*iv=nullptr,*tv=nullptr;
    memcpy(&mv,main,8);memcpy(&iv,main+0x20,8);memcpy(&tv,main+0x40,8);
    if(mv!=host+0x5f3d078||iv!=host+0x5f3d448||tv!=host+0x5f3d550)return refuse("concrete_controller_vtable_triple_mismatch");
    unsigned short number=0;double raw=0;memcpy(&number,main+0x62,2);memcpy(&raw,main+0x68,8);
    if(number>127||!std::isfinite(raw)||raw<0||raw>1)return refuse("controller_payload_out_of_range");
    // The actual CC typed getter at slot8 is 0x1bb2260 -> 0x429d200. Exact branch
    // and truncation constants above are guarded before this pure byte conversion.
    int converted=raw<=0.5?static_cast<int>(raw*128.0):static_cast<int>((raw-0.5)*126.0+0.5)+64;
    if(converted<0||converted>127)return refuse("controller_value_out_of_range");
    *controller=number;*value=converted;*normalized=raw;return true;
}
