#pragma once
#include "p1_master_loudness_core.hpp"
#include "p1_master_loudness_fields.hpp"
#include "p1_master_loudness_projection_pins.hpp"

namespace p1_master_loudness_projection {
using namespace p1_master_loudness_bindings;
using p1_master_loudness_core::Frame;
namespace fields = p1_master_loudness_fields;

constexpr std::array<int,Count> expectedIds{{1,2,3,8,9,10,11,71,13,104,74}};
constexpr uintptr_t descriptorStride=0x1c8;
struct Diagnostic {
    int id=-1;
    double normalized=0,plainMin=0,plainMax=0;
    bool observed=false,physical=false;
};
struct Diagnostics {
    std::array<Diagnostic,Count> parameters{};
    bool exactConverter=false;
    const char* failedStep=nullptr; // fifth round: first failing projection step
};
inline bool decodePhysical(double low,double high,double normalized,double& out) {
    if(!std::isfinite(low)||!std::isfinite(high)||!std::isfinite(normalized) ||
       low>=high || low<-1024.0 || high>1024.0 || normalized<0 || normalized>1)return false;
    // Preserve the original explicit x64 operations (subs, multiply, add).
    // MSVC's default /fp:precise must not fuse this expression.
    const double scale=high-low;
    const double local=scale*normalized;
    out=local+low;
    return std::isfinite(out);
}
template<class Read> bool lowerBinary(Read& rd,uintptr_t base) {
    uint16_t dos=0,machine=0,magic=0;
    uint32_t nt=0,sig=0,stamp=0,size=0;
    if(!base || base>UINTPTR_MAX-vstImageSize || !value(rd,base,0,dos)||dos!=0x5a4d ||
       !value(rd,base,0x3c,nt)||nt<0x40||nt>0x1000 ||
       !value(rd,base,nt,sig)||sig!=0x4550 ||
       !value(rd,base,nt+4,machine)||machine!=0x8664 ||
       !value(rd,base,nt+8,stamp)||stamp!=vstTimestamp ||
       !value(rd,base,nt+24,magic)||magic!=0x20b ||
       !value(rd,base,nt+0x50,size)||size!=vstImageSize)return false;
    const auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
    unsigned char buf[512]{};
    for(const auto& pin:lowerPins) {
        const auto n=compat_pins::length(pin.bytes);
        if(!n || n>sizeof(buf) || !rd(base+pin.rva,buf,n))return false;
        if (!n || compat_pins::compare(buf, pin.bytes, n)) return false;
    }
    return pointer(rd,base+vstController,0x60,base+0x4b84b40) &&
           pointer(rd,base+vstConverter,0x20,base+0x4b825e0) &&
           pointer(rd,base+vstConverter,0x30,base+0x4b823d0);
}
template<class Read> bool physicalRanges(Read& rd,uintptr_t host,uintptr_t effect,Frame& f,Diagnostics& diag) {
    uintptr_t adapter=0,controller=0,vt=0,converter=0,data=0;
    uint32_t count=0,count2=0;
    diag.failedStep="physical_converter_owner_unqualified";
    if(!pointer(rd,host+internalEffectTable,0x248,host+0x2c13280) ||
       !value(rd,effect,0x5b0,adapter)||!value(rd,adapter,0x28,controller) ||
       !value(rd,controller,0,vt)||vt<=vstController)return false;
    const uintptr_t base=vt-vstController;
    diag.failedStep="physical_converter_profile_or_layout_unqualified";
    if(!lowerBinary(rd,base)||!value(rd,controller,0xf0,converter) ||
       !pointer(rd,converter,0,base+vstConverter) ||
       !pointer(rd,converter,8,base+0x5aafa50) ||
       !value(rd,converter,0x18,count) || !count || count>1024 ||
       !value(rd,converter,0x20,data) || !data ||
       data>UINTPTR_MAX-descriptorStride*count)return false;
    // Profiles use plugin ParamID, never registration order or channel UI index.
    std::array<bool,p1_master_loudness_core::meterCount> matched{};
    diag.failedStep="physical_converter_descriptor_unqualified";
    for(size_t i=0;i<count;++i) {
        const auto at=data+i*descriptorStride;
        uint32_t id=UINT32_MAX;
        if(!value(rd,at,0,id))return false;
        for(size_t j=0;j<matched.size();++j) if(id==unsigned(expectedIds[j])) {
            auto& d=diag.parameters[j];
            if(matched[j] || !d.observed || !value(rd,at,0x188,d.plainMin) ||
               !value(rd,at,0x190,d.plainMax))return false;
            auto& out=f.metrics[j];
            if(!decodePhysical(d.plainMin,d.plainMax,d.normalized,out.plain))return false;
            out.known=true;
            out.normalized=d.normalized;
            // The stock formatter uses its explicit no-signal floor instead
            // of treating the floor/invalid reading as 0 dB.
            out.finiteSignal=j==Range ? out.plain>=0 : out.plain> -80.0;
            d.physical=true;
            matched[j]=true;
        }
    }
    diag.failedStep="physical_converter_metric_descriptor_missing";
    for(bool m:matched)if(!m)return false;
    diag.failedStep="physical_converter_changed_during_read";
    if(!pointer(rd,effect,0x5b0,adapter)||!pointer(rd,adapter,0x28,controller) ||
       !pointer(rd,controller,0,vt)||!pointer(rd,controller,0xf0,converter) ||
       !pointer(rd,converter,0x20,data)||!value(rd,converter,0x18,count2)||count2!=count)return false;
    diag.exactConverter=true;
    diag.failedStep=nullptr;
    return true;
}
template<class Read> bool exactLowerOwner(Read& rd,uintptr_t host,uintptr_t effect) {
    uintptr_t adapter=0,controller=0,vt=0;
    if(!pointer(rd,host+internalEffectTable,0x248,host+0x2c13280) ||
       !value(rd,effect,0x5b0,adapter)||!value(rd,adapter,0x28,controller) ||
       !value(rd,controller,0,vt)||vt<=vstController)return false;
    return lowerBinary(rd,vt-vstController) &&
           pointer(rd,effect,0x5b0,adapter) && pointer(rd,adapter,0x28,controller) &&
           pointer(rd,controller,0,vt);
}
static bool formatCell(const fields::NativeCell& cell,uintptr_t effect,size_t role,Diagnostic& d) {
    if(!cell.known || cell.controller!=effect || (cell.shapeFlags&0x10) ||
       cell.paramId!=cell.hostId || cell.hostId!=uint32_t(expectedIds[role]+nativeBindingOffset))return false;
    d.id=expectedIds[role];
    d.normalized=cell.normalized;
    d.observed=true;
    return true;
}
template<class Read> bool read(Read& rd,uintptr_t host,const KeyMap& map,Frame& f,Diagnostics& diag) {
    diag.failedStep="registry_key_param_id_differs_from_stock_profile";
    for(size_t i=0;i<Count;++i)
        if(map.id[i]!=missing&&map.id[i]!=expectedIds[i])return false;
    diag.failedStep="loudness_on_key_missing";
    if(map.id[Enabled]!=expectedIds[Enabled])return false;
    diag.failedStep="lower_loudness_owner_unqualified";
    if(!exactLowerOwner(rd,host,map.effect))return false;
    diag.failedStep="enabled_field_unqualified";
    // A pre-existing Enable delegate can be known even when the metric leaves
    // are not bound. Do not report "enabled" from a missing flag or a default.
    std::array<int,Count> controls{};
    controls.fill(missing);controls[Enabled]=map.id[Enabled];
    fields::NativeFrame initial;
    if(!fields::read(rd,host,map.effect,controls,initial) ||
       !formatCell(initial.fields[Enabled],map.effect,Enabled,diag.parameters[Enabled]))return false;
    const auto& enabled=diag.parameters[Enabled];
    if(enabled.normalized<0||enabled.normalized>1)return false;
    f.enabledKnown=true;
    f.enabled=enabled.normalized>=0.5; // exact stock DSP ID13 threshold
    if(!f.enabled) {diag.failedStep=nullptr;return true;}
    diag.failedStep="metric_registry_key_missing";
    for(size_t i=0;i<Enabled;++i)if(map.id[i]!=expectedIds[i])return false;
    diag.failedStep="metric_fields_unqualified";
    fields::NativeFrame from;
    if(!fields::read(rd,host,map.effect,map.id,from) ||
       from.fields[Enabled].normalized!=initial.fields[Enabled].normalized)return false;
    for(size_t i=0;i<Count;++i) {
        const auto& cell=from.fields[i];
        if(!cell.known)continue;
        // Never interpret the structured external-unit format (shape flag 0x10).
        if(!formatCell(cell,map.effect,i,diag.parameters[i]))return false;
    }
    const auto& hold=diag.parameters[Hold];
    if(hold.observed) {
        if(hold.normalized<0||hold.normalized>1)return false;
        f.holdKnown=true;
        f.hold=hold.normalized>=0.5;
    }
    const auto& gate=diag.parameters[Gate];
    diag.failedStep="gate_state_field_unobserved";
    if(!gate.observed)return false;
    f.gateKnown=true;
    f.gate=gate.normalized; // DSP emits ID71 directly; no invented enum.
    return physicalRanges(rd,host,map.effect,f,diag);
}
inline void emit(FILE* f,const Diagnostics& diag) {
    fputs("{\"exact_physical_converter_bound\":",f);
    fputs(diag.exactConverter?"true":"false",f);
    fputs(",\"fields\":[",f);
    for(size_t i=0;i<Count;++i) {
        if(i)fputc(',',f);
        const auto& d=diag.parameters[i];
        fprintf(f,"{\"role\":\"%.*s\",\"param_id\":",int(keys[i].size()),keys[i].data());
        if(d.observed)fprintf(f,"%d,\"native_value\":%.12g",d.id,d.normalized);
        else fputs("null,\"native_value\":null",f);
        if(d.physical)fprintf(f,",\"native_converter_min\":%.12g,\"native_converter_max\":%.12g",d.plainMin,d.plainMax);
        fputc('}',f);
    }
    fputs("]}",f);
}
} // namespace p1_master_loudness_projection
