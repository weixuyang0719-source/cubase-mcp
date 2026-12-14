#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
namespace ne_native_sdk_mapping_profile {
static constexpr const char* id="798475d5f7059f2d664326d302ab9fa0940cafdaf0ad0a2f9a1e5e8bad21a8cd";
static constexpr const auto& bytes0 = ::compat_pins::tokens.k550;
static constexpr const auto& bytes1 = ::compat_pins::tokens.k551;
static constexpr const auto& bytes2 = ::compat_pins::tokens.k552;
static constexpr const auto& bytes3 = ::compat_pins::tokens.k553;
static constexpr const auto& bytes4 = ::compat_pins::tokens.k554;
static constexpr const auto& bytes5 = ::compat_pins::tokens.k555;
struct Site{uintptr_t rva;const unsigned char* bytes;size_t size;};
static constexpr Site sites[]={{0x19c8c10,bytes0,sizeof(bytes0)},{0x19b85f0,bytes1,sizeof(bytes1)},{0x199ce8a,bytes2,sizeof(bytes2)},{0x1b6e880,bytes3,sizeof(bytes3)},{0x1b6ea2c,bytes4,sizeof(bytes4)},{0x1bb8780,bytes5,sizeof(bytes5)}};
struct Result{bool first=false,second=false;bool matched()const{return first&&second;}};
template<class Read>static Result verify(uintptr_t image,Read read){Result r;unsigned char observed[512]{};auto pass=[&](){for(auto&s:sites)if(s.size>sizeof(observed)||!read(image+s.rva,observed,s.size)|| compat_pins::compare(observed,s.bytes,s.size))return false;return true;};r.first=pass();if(r.first)r.second=pass();return r;}
template<class Read>static void emit(FILE*f,uintptr_t image,Read read){auto r=verify(image,read);fprintf(f,"\"native_sdk_parameter_identity_profile\":{\"profile_id\":\"%s\",\"loaded_mapping_sites_match\":%s,\"two_code_passes_match\":%s,\"reference_pe_sha256\":\"8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763\",\"whole_loaded_PE_sha256_observed\":false,\"relation\":\"MNoteChangeEvent.native_parameter_u32_equals_SDK_type_id\",\"note_delivery_route_proven\":false},",id,r.matched()?"true":"false",r.matched()?"true":"false");}
}
