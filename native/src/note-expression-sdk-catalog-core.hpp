#pragma once
#include <cstdint>
#include <array>
#include <vector>
#include <cmath>
#include <cstring>
#include <cstddef>
// Official VST3 ivstnoteexpression.h, Windows x64 ABI; no ordinary ParamID API.
namespace note_expression_sdk {
struct ValueDescription{double defaultValue=0,minimum=0,maximum=0;int32_t stepCount=0;};
struct TypeInfo{uint32_t typeId=0;char16_t title[128]{},shortTitle[128]{},units[128]{};int32_t unitId=0;ValueDescription valueDesc;uint32_t associatedParameterId=0;int32_t flags=0;};
static_assert(sizeof(ValueDescription)==32&&sizeof(TypeInfo)==816,"official x64 NE descriptor ABI");
static_assert(offsetof(TypeInfo,valueDesc)==776&&offsetof(TypeInfo,associatedParameterId)==808&&offsetof(TypeInfo,flags)==812,"official NE descriptor layout");
static const unsigned char iid[16]={0x59,0xf8,0xf8,0xb7,0x23,0x41,0x72,0x48,0x91,0x16,0x95,0x81,0x4f,0x37,0x21,0xa3};
static bool text(const char16_t*x){for(unsigned i=0;i<128;++i)if(!x[i])return true;return false;}
static bool valid(const TypeInfo&i){auto&v=i.valueDesc;return i.typeId!=0xffffffffu&&text(i.title)&&text(i.shortTitle)&&text(i.units)&&std::isfinite(v.defaultValue)&&std::isfinite(v.minimum)&&std::isfinite(v.maximum)&&v.minimum>=0&&v.maximum<=1&&v.minimum<=v.defaultValue&&v.defaultValue<=v.maximum&&v.stepCount>=0;}
// VST3 labels end at NUL. The plug-in does not own a contract for the remaining bytes.
template <size_t N, size_t M> static bool sameLabel(const char16_t (&a)[N],const char16_t (&b)[M]) noexcept {
    for (size_t i=0; i<N && i<M; ++i) {
        if (a[i]!=b[i]) return false;
        if (a[i]==0) return true;
    }
    return N==M;
}
static bool equal(const TypeInfo&a,const TypeInfo&b){return a.typeId==b.typeId&&sameLabel(a.title,b.title)&&sameLabel(a.shortTitle,b.shortTitle)&&sameLabel(a.units,b.units)&&a.unitId==b.unitId&&! compat_pins::compare(&a.valueDesc.defaultValue,&b.valueDesc.defaultValue,8)&&! compat_pins::compare(&a.valueDesc.minimum,&b.valueDesc.minimum,8)&&! compat_pins::compare(&a.valueDesc.maximum,&b.valueDesc.maximum,8)&&a.valueDesc.stepCount==b.valueDesc.stepCount&&a.associatedParameterId==b.associatedParameterId&&a.flags==b.flags;}
struct Row{int index=0;TypeInfo info{};};
struct Page{int count=-1;std::vector<Row>rows;unsigned callbacks=0;bool complete=false;const char*error="unobserved";};
template<class Count,class Info>static Page read(int bus,int channel,int offset,int limit,Count count,Info info){
 Page p;if(bus<0||bus>63||channel<0||channel>15||offset<0||offset>4096||limit<1||limit>16){p.error="bounded_explicit_bus_channel_page_required";return p;}
 ++p.callbacks;p.count=count(bus,(int16_t)channel);if(p.count<0||p.count>4096||offset>p.count){p.error="SDK_count_or_page_out_of_bounds";return p;}
 int end=offset+limit;if(end>p.count)end=p.count;
 for(int index=offset;index<end;++index){Row r;r.index=index;++p.callbacks;if(info(bus,(int16_t)channel,index,r.info)!=0||!valid(r.info)){p.error="SDK_note_expression_info_failed_or_invalid";return p;}for(auto&prior:p.rows)if(prior.info.typeId==r.info.typeId){p.error="duplicate_SDK_type_ID_in_page";return p;}p.rows.push_back(r);}
 ++p.callbacks;if(count(bus,(int16_t)channel)!=p.count){p.error="SDK_type_count_changed";return p;}
 for(auto&r:p.rows){TypeInfo second{};++p.callbacks;if(info(bus,(int16_t)channel,r.index,second)!=0||!equal(r.info,second)){p.error="SDK_type_descriptor_changed";return p;}}
 p.complete=true;p.error=nullptr;return p;
}
static const char*category(uint32_t id){return id<=7?"SDK_predefined_type":id>=100000&&id<=200000?"SDK_plugin_custom_range":((id>=201000&&id<=201255)||(id>=202000&&id<=202255)||(id>=203000&&id<=203255)||(id>=204000&&id<=204255))?"SDK_MIDI2_reserved_range":"unclassified_SDK_type_ID";}
}
