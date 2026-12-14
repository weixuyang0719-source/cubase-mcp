static bool selectionListBinary(const unsigned char* host){
    static constexpr const auto& gate0 = ::compat_pins::tokens.k1178;
    if(!selectionSpan(host+0x478dbd7,sizeof(gate0))|| compat_pins::compare(host+0x478dbd7,gate0,sizeof(gate0)))return false;
    static constexpr const auto& gate1 = ::compat_pins::tokens.k1074;
    if(!selectionSpan(host+0x4587800,sizeof(gate1))|| compat_pins::compare(host+0x4587800,gate1,sizeof(gate1)))return false;
    static constexpr const auto& gate2 = ::compat_pins::tokens.k1179;
    if(!selectionSpan(host+0x4587940,sizeof(gate2))|| compat_pins::compare(host+0x4587940,gate2,sizeof(gate2)))return false;
    return true;
}
