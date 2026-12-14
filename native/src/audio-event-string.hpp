#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
// Audio primary+a8 is a second inline native String, copied by1e28659..75,
// serialized by1e2cc1d..47. Generic name10 dispatches to primary55, which can
// combine base name with this text; that display name is not an injective field
// representation. Never invoke native string getter3 to snapshot:1931a40 can
// convert narrow storage to wide in place. Read typed value storage instead.
namespace audio_event_string {
using Read=bool(*)(void*,uintptr_t,void*,size_t);
struct Snapshot{uintptr_t vt=0,data=0;uint32_t flags=0,count=0;bool wide=false,complete=false;std::vector<unsigned char>bytes;const char*error="not_read";};
static Snapshot capture(Read read,void*ctx,uintptr_t value,uintptr_t image){Snapshot s;auto field=[&](size_t off,void*out,size_t n){return value&&value<=UINTPTR_MAX-off&&read(ctx,value+off,out,n);};if(!read||!image||!field(0,&s.vt,8)||s.vt!=image+0x5ec8c78||!field(8,&s.data,8)||!field(0x10,&s.flags,4)){s.error="Audio_own_text_native_String_class_or_header_unavailable";return s;}s.count=s.flags&0x3fffffff;s.wide=(s.flags&0x40000000)!=0;if(s.count>4096||(s.count&&!s.data)){s.error="Audio_own_text_bounded_complete_storage_required";return s;}size_t n=size_t(s.count)*(s.wide?2:1);if(n){s.bytes.resize(n);if(s.data>UINTPTR_MAX-n||!read(ctx,s.data,s.bytes.data(),n)){s.error="Audio_own_text_content_unreadable";return s;}}
 uintptr_t vt=0,data=0;uint32_t flags=0;if(!field(0,&vt,8)||!field(8,&data,8)||!field(0x10,&flags,4)||vt!=s.vt||data!=s.data||flags!=s.flags){s.error="Audio_own_text_header_changed_during_read";return s;}if(n){std::vector<unsigned char>check(n);if(!read(ctx,s.data,check.data(),n)||check!=s.bytes){s.error="Audio_own_text_content_changed_during_read";return s;}}s.complete=true;s.error=nullptr;return s;}
// Native bit30 is the storage code-unit width. Narrow means native8-bit with
// unknown codepage, NOT UTF8; snapshot preservation needs no transcoding.
// Bit31 is not interpreted; immutable/allocation flag and pointer relocation are
// diagnostic facts, never substituted for stored string value. Both nonempty
// representations are exact opaque typed code units. Empty caches are equivalent.
static bool same(const Snapshot&a,const Snapshot&b){return a.complete&&b.complete&&a.vt==b.vt&&a.count==b.count&&(!a.count||(a.wide==b.wide&&a.bytes==b.bytes));}
static bool binary(Read read,void*ctx,uintptr_t image){
{static constexpr const auto& expected = ::compat_pins::tokens.k62;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x1b72cb0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k63;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x1e28b00,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k64;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x192e480,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k65;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x192e430,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k66;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x1e2843c,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k67;unsigned char got[sizeof(expected)]{};if(!read(ctx,image+0x1e2ca0d,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
return true;}
}
