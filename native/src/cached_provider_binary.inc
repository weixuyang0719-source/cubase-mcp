static bool cachedSelectionProviderBinary(const unsigned char* host){
 static constexpr const auto& gate0 = ::compat_pins::tokens.k145;
 if(!selectionSpan(host+0x478b220,sizeof(gate0))|| compat_pins::compare(host+0x478b220,gate0,sizeof(gate0)))return false;
 static constexpr const auto& gate1 = ::compat_pins::tokens.k146;
 if(!selectionSpan(host+0x3969e30,sizeof(gate1))|| compat_pins::compare(host+0x3969e30,gate1,sizeof(gate1)))return false;
 static constexpr const auto& gate2 = ::compat_pins::tokens.k147;
 if(!selectionSpan(host+0x3970350,sizeof(gate2))|| compat_pins::compare(host+0x3970350,gate2,sizeof(gate2)))return false;
 static constexpr const auto& gate3 = ::compat_pins::tokens.k148;
 if(!selectionSpan(host+0x47d2220,sizeof(gate3))|| compat_pins::compare(host+0x47d2220,gate3,sizeof(gate3)))return false;
 return true;
}
