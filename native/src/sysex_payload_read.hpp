#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <cstring>
namespace sysex_payload {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Observation{bool available=false,framed=false,midi1Data7=false;uintptr_t main=0,chunk=0,data=0;std::vector<unsigned char>bytes;const char*error="not_read";};
static bool binary(Read read,void*rc,uintptr_t host,size_t imageSize){
 {static constexpr const auto& expected = ::compat_pins::tokens.k1260;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1bb5a7d;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1261;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1bb5df0;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1262;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1bb5e00;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k263;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1cf1e70;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1263;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1bb5f00;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1264;unsigned char actual[sizeof(expected)]{};constexpr uintptr_t rva=0x1cf1f80;if(rva>imageSize||sizeof(expected)>imageSize-rva||!read(rc,host+rva,actual,sizeof(actual))|| compat_pins::compare(actual,expected,sizeof(actual)))return false;}
 return true;
}
static Observation capture(Read read,void*rc,uintptr_t host,size_t imageSize,uintptr_t generic,size_t limit=65536){
 Observation out;auto fail=[&](const char*e){out.error=e;return out;};if(!read||generic<0x20||generic>UINTPTR_MAX-0x80||limit<2||limit>65536||!binary(read,rc,host,imageSize))return fail("exact_sysex_read_binary_and_bounded_limit_required");out.main=generic-0x20;
 uintptr_t mainvt=0,genericvt=0,datavt=0,chunkvt=0;unsigned char status=0;int count=-1;
 if(!read(rc,out.main,&mainvt,8)||mainvt!=host+0x5f3dbf8||!read(rc,generic,&genericvt,8)||genericvt!=host+0x5f3dfc8||!read(rc,out.main+0x98,&datavt,8)||datavt!=host+0x5f3e160||!read(rc,out.main+0x60,&status,1)||status!=0xf0)return fail("exact_Sysex_primary_generic_data_identity_required");
 if(!read(rc,out.main+0xa0,&out.chunk,8)||!out.chunk||out.chunk>UINTPTR_MAX-0x28||!read(rc,out.chunk,&chunkvt,8)||chunkvt!=host+0x5ef0320||!read(rc,out.chunk+0x24,&count,4)||count<0||(size_t)count>limit)return fail("bounded_original_PSysexChunk_required");
 if(!read(rc,out.chunk+0x18,&out.data,8)||(count&&!out.data))return fail("sysex_chunk_byte_span_unavailable");
 out.bytes.resize((size_t)count);if(count&&!read(rc,out.data,out.bytes.data(),out.bytes.size()))return fail("complete_sysex_bytes_unreadable");
 out.available=true;out.framed=count>=2&&out.bytes.front()==0xf0&&out.bytes.back()==0xf7;out.midi1Data7=out.framed;
 if(out.framed)for(size_t i=1;i+1<out.bytes.size();++i)out.midi1Data7=out.midi1Data7&&out.bytes[i]<128;
 out.error=nullptr;return out;
}
}
