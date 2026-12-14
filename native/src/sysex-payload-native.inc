#pragma once
#include "sysex_payload_read.hpp"
static bool sysexNativeRead(void*,uintptr_t a,void*out,size_t n){if(!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;}
static sysex_payload::Observation sysexNativeCapture(uintptr_t generic,const unsigned char*h){return sysex_payload::capture(sysexNativeRead,nullptr,(uintptr_t)h,midiCensusImage().size,generic);}
static bool sysexMessageHex(const std::string&s,std::vector<unsigned char>&out){out.clear();if(s.size()<4||s.size()>1024||s.size()%2)return false;auto n=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};for(size_t i=0;i<s.size();i+=2){int a=n(s[i]),b=n(s[i+1]);if(a<0||b<0)return false;out.push_back((unsigned char)(a*16+b));}if(out.front()!=0xf0||out.back()!=0xf7)return false;return true;}
static void emitSysexHex(FILE*f,const std::vector<unsigned char>&b){fputc('"',f);for(auto v:b)fprintf(f,"%02x",(unsigned)v);fputc('"',f);}

static bool sysexNativeFactoryBinary(const unsigned char*h){
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5f3dbf8),0,&fn)||fn!=h+0x1bbf170)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5f3dbf8),8,&fn)||fn!=h+0x1bbd1b0)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5f3dbf8),16,&fn)||fn!=h+0x1bbf4a0)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5ef0320),0,&fn)||fn!=h+0x39c1910)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5ef0320),8,&fn)||fn!=h+0x39c19a0)return false;}
 {void*fn=nullptr;if(!nativePointerAt((void*)(h+0x5ef0320),16,&fn)||fn!=h+0x39c19c0)return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k234;if(!readableNative(h+0x1bbcf50,sizeof(b))|| compat_pins::compare(h+0x1bbcf50,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k235;if(!readableNative(h+0x1bb5a60,sizeof(b))|| compat_pins::compare(h+0x1bb5a60,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1258;if(!readableNative(h+0x1bbf170,sizeof(b))|| compat_pins::compare(h+0x1bbf170,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k237;if(!readableNative(h+0x1bbd1b0,sizeof(b))|| compat_pins::compare(h+0x1bbd1b0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k238;if(!readableNative(h+0x1bbf4a0,sizeof(b))|| compat_pins::compare(h+0x1bbf4a0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k239;if(!readableNative(h+0x1bb5ea0,sizeof(b))|| compat_pins::compare(h+0x1bb5ea0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k240;if(!readableNative(h+0x1cf1ec0,sizeof(b))|| compat_pins::compare(h+0x1cf1ec0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1259;if(!readableNative(h+0x39c1910,sizeof(b))|| compat_pins::compare(h+0x39c1910,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k281;if(!readableNative(h+0x39c19a0,sizeof(b))|| compat_pins::compare(h+0x39c19a0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k282;if(!readableNative(h+0x39c19c0,sizeof(b))|| compat_pins::compare(h+0x39c19c0,b,sizeof(b)))return false;}
 return true;
}
