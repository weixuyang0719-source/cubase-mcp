// Cubase 15.0.6.139, proven by disassembly of both QI thunks and typed getters.
// The iterator child is main+0x20; typed note is main+0x40. No virtual calls.
static bool midiNoteRawLayout(const unsigned char* host) {
    struct Signature { size_t rva; const char* bytes; size_t size; };
    const Signature signatures[] = {
        // Concrete constructor installs main / iterator / typed vtables at +0/+0x20/+0x40.
        {0x1bb2560,::compat_pins::tokens.k456,32},
        {0x1babdb4,::compat_pins::tokens.k457,9},
        {0x1babdc0,::compat_pins::tokens.k458,9},
        {0x1bb2250,::compat_pins::tokens.k424,5},
        {0x1bb2260,::compat_pins::tokens.k425,21},
        {0x431be90,::compat_pins::tokens.k426,54},
    };
    if (!host) return false;
    for (const auto& s : signatures)
        if (!readableNative(host+s.rva,s.size) ||  compat_pins::compare(host+s.rva,s.bytes,s.size)) return false;
    const size_t rvas[] = {0x5eccf38,0x5f0e960,0x5f0e958};
    const double values[] = {0.5,128.0,126.0};
    for (int i=0;i<3;++i) {
        double value=0;
        if (!readableNative(host+rvas[i],sizeof(value))) return false;
        memcpy(&value,host+rvas[i],sizeof(value));
        if (value!=values[i]) return false;
    }
    return true;
}

// Production identity has no project fixture dependency. Unknown binaries refuse.
// 0x5f3bcc8 is the ITERATOR/stored-child vtable, not the main one. Three independent readings agree:
//   1. in-host: inspect_midi_notes on part [3,0] and [6,0] read offset-0 of the object the part hands
//      out as 0x5f3bcc8 (first_child_vtable_rva, diagnostic build aa5306c78d2a3755);
//   2. block-relative: 0x5e5f498 sits at offset 0xaf0 inside a 1942-slot code-pointer block in the
//      15.0.6 image, and 0x5f3bcc8 sits at the same 0xaf0 in the 15.0.30 image;
//   3. the 15.0.6 source of this function returned 0x5e5f498, and data-ref-relocation.json records
//      0x5e5f498 -> 0x5f3bcc8. The sibling 0x5f3b8f8 is 0x5e5f0c8 (block offset 0x720), the
//      registry-created MMidiNote main vtable, which midiNoteRawFields checks separately below.
static void* midiNoteRawIdentity(const unsigned char* host) {
    return midiNoteRawLayout(host) ? const_cast<unsigned char*>(host)+0x5f3bcc8 : nullptr;
}

static bool midiNoteRawFields(void* child, const unsigned char* host,
                             bool layoutConfirmed, int* pitch, int* velocity,
                             double* velocityNormalized, const char** error=nullptr) {
    auto refuse=[error](const char* why) { if(error)*error=why; return false; };
    if(error)*error="";
    if (!layoutConfirmed || !child || !host) return refuse("unsupported_note_layout_or_null_object");
    const uintptr_t address=reinterpret_cast<uintptr_t>(child);
    if (address<0x20 || address>UINTPTR_MAX-0x50) return refuse("object_address_out_of_range");
    unsigned char* base=reinterpret_cast<unsigned char*>(address-0x20);
    if (!readableNative(base,0x70)) return refuse("note_field_span_unreadable");
    void *mainVt=nullptr,*childVt=nullptr,*typedVt=nullptr;
    memcpy(&mainVt,base,sizeof(mainVt));
    memcpy(&childVt,base+0x20,sizeof(childVt));
    memcpy(&typedVt,base+0x40,sizeof(typedVt));
    if (mainVt!=host+0x5f3b8f8) return refuse("concrete_main_vtable_mismatch");
    if (childVt!=host+0x5f3bcc8) return refuse("iterator_vtable_mismatch");
    if (typedVt!=host+0x5f3bdd0) return refuse("typed_note_vtable_mismatch");
    unsigned short rawPitch=0;
    double rawVelocity=0;
    memcpy(&rawPitch,base+0x62,sizeof(rawPitch));
    memcpy(&rawVelocity,base+0x68,sizeof(rawVelocity));
    if (rawPitch>127) return refuse("pitch_word_out_of_range");
    if (!std::isfinite(rawVelocity) || rawVelocity<0 || rawVelocity>1) return refuse("normalized_velocity_out_of_range");
    // Exact native getter: CVTTSD2SI truncates; the upper branch adds 64 in AL.
    const int converted=rawVelocity<=0.5 ? static_cast<int>(rawVelocity*128.0)
        : static_cast<int>((rawVelocity-0.5)*126.0+0.5)+64;
    if (converted<0 || converted>127) return refuse("converted_velocity_out_of_range");
    *pitch=rawPitch; *velocity=converted; *velocityNormalized=rawVelocity;
    return true;
}
