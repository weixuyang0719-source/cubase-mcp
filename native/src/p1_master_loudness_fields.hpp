#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "p1_master_loudness_bindings.hpp"

namespace p1_master_loudness_fields {
using namespace p1_master_loudness_bindings;
constexpr uintptr_t unitTable=0x617e1f8, unitParamTable=0x617e5e8;
constexpr uintptr_t childrenTable=0x6595b28, leafTable=0x617d5d0, leafNormTable=0x617d9f0;
struct NativeCell {
    uintptr_t leaf{}, unit{}, controller{};
    uint32_t hostId{}, paramId{}, parameterFlags{}, shapeFlags{};
    double normalized{};
    bool known{};
};
struct NativeFrame { std::array<NativeCell,Count> fields{}; };

inline constexpr struct { uintptr_t rva; const char* hex; } layoutPins[] = {
    {0x2c5af00,::compat_pins::tokens.k1752}, // normalized scalar on leaf secondary interface
    {0x455e690,::compat_pins::tokens.k1753},
    {0x455e6b0,::compat_pins::tokens.k1754},
    {0x19b73c0,::compat_pins::tokens.k1755},
    {0x19af0a0,::compat_pins::tokens.k1756},
    {0x2c5ef30,::compat_pins::tokens.k1757},
};

template<class Read> bool binary(Read& rd,uintptr_t host) {
    if (!host || host > UINTPTR_MAX-0x6600000) return false;
    const auto digit=[](char c) { return c<='9' ? c-'0' : c-'a'+10; };
    for (const auto& pin:layoutPins) {
        std::array<uint8_t,24> bytes{};
        const auto n=compat_pins::length(pin.hex);
        if (!n || n>bytes.size() || !rd(host+pin.rva,bytes.data(),n)) return false;
        if (!n || compat_pins::compare(bytes.data(), pin.hex, n)) return false;
    }
    return pointer(rd,host+internalEffectTable,0xf8,host+0x455e690) &&
           pointer(rd,host+internalEffectTable,0x100,host+0x455e6b0) &&
           pointer(rd,host+unitTable,0xf8,host+0x455e690) &&
           pointer(rd,host+unitTable,0x100,host+0x455e6b0) &&
           pointer(rd,host+childrenTable,0xd0,host+0x19b73c0) &&
           pointer(rd,host+childrenTable,0x108,host+0x19af0a0) &&
           pointer(rd,host+unitParamTable,0x28,host+0x2c5ef30) &&
           pointer(rd,host+leafTable,0x228,host+0x2c5a190) &&
           pointer(rd,host+leafNormTable,0x20,host+0x2c5af00);
}

template<class Read> bool read(Read& rd, uintptr_t host, uintptr_t effect,
                               const std::array<int,Count>& ids, NativeFrame& out) {
    out={};
    if (!binary(rd,host) || !pointer(rd,effect,0,host+internalEffectTable)) return false;
    for (std::size_t i=0;i<Count;++i) {
        if (ids[i]<missing || ids[i]>INT32_MAX-int(nativeBindingOffset)) return false;
        if (ids[i]==missing) continue;
        for (std::size_t j=0;j<i;++j) if (ids[j]==ids[i]) return false;
    }
    NativeFrame local{};
    std::array<uintptr_t,128> work{{effect}};
    std::size_t num=1, budget=4096;
    for (std::size_t n=0; n<num; ++n) {
        const auto obj=work[n];
        const auto type=n ? unitTable : internalEffectTable;
        if (!pointer(rd,obj,0,host+type)) return false;
        if (n) {
            uintptr_t first=0,end=0,limit=0;
            int32_t count=-1,count2=-1;
            if (!pointer(rd,obj,0x48,host+unitParamTable) ||
                !value(rd,obj,0x250,first) || !value(rd,obj,0x258,end) ||
                !value(rd,obj,0x260,limit) || !value(rd,obj,0x268,count) ||
                count<0 || std::size_t(count)>budget || (first%sizeof(uintptr_t)) ||
                end<first || limit<end || (first==0 && limit!=0) ||
                end-first!=std::size_t(count)*sizeof(uintptr_t)) return false;
            budget-=std::size_t(count);
            for (int32_t i=0;i<count;++i) {
                uintptr_t leaf=0,actual=0;
                if (!value(rd,first,std::size_t(i)*sizeof(uintptr_t),leaf) ) return false;
                if (!leaf) continue; // stock index permits an empty entry
                if (!value(rd,leaf,0,actual)) return false;
                if (actual!=host+leafTable) continue;
                uint32_t id=0;
                if (!value(rd,leaf,0x24,id)) return false;
                for (std::size_t j=0;j<Count;++j) if (ids[j]!=missing && id==uint32_t(ids[j]+nativeBindingOffset)) {
                    auto &c=local.fields[j];
                    if (c.known || !pointer(rd,leaf,0x78,host+leafNormTable) ||
                        !value(rd,leaf,0x20,c.parameterFlags) ||
                        !value(rd,leaf,0x88,c.controller) ||
                        !value(rd,leaf,0xc0,c.paramId) || c.paramId!=id ||
                        !value(rd,leaf,0xcc,c.shapeFlags) ||
                        !value(rd,leaf,0xd0,c.normalized) || !std::isfinite(c.normalized) ||
                        !value(rd,leaf,0x24,c.hostId) || c.hostId!=id ||
                        !pointer(rd,first,std::size_t(i)*sizeof(uintptr_t),leaf) ||
                        !pointer(rd,leaf,0,host+leafTable) ||
                        !pointer(rd,leaf,0x78,host+leafNormTable)) return false;
                    c.leaf=leaf;
                    c.unit=obj;
                    c.known=true;
                }
            }
            if (!pointer(rd,obj,0x250,first) || !pointer(rd,obj,0x258,end) ||
                !pointer(rd,obj,0x260,limit) || !value(rd,obj,0x268,count2) || count2!=count) return false;
        }
        uintptr_t collection=0;
        if (!value(rd,obj,0x38,collection)) return false;
        if (collection) {
            uintptr_t array=0;
            int32_t count=-1,count2=-1,capacity=-1;
            if (!pointer(rd,collection,0,host+childrenTable) ||
                !value(rd,collection,0x10,capacity) || !value(rd,collection,0x1c,count) ||
                count<0 || count>capacity || count>128 ||
                !value(rd,collection,0x20,array) || (count && !array) || (array%sizeof(uintptr_t))) return false;
            for (int32_t i=0;i<count;++i) {
                uintptr_t child=0,actual=0;
                if (!value(rd,array,std::size_t(i)*sizeof(uintptr_t),child) ) return false;
                if (!child) continue;
                if (!value(rd,child,0,actual)) return false;
                if (actual!=host+unitTable) continue;
                if (num==work.size()) return false;
                for (std::size_t j=0;j<num;++j) if (work[j]==child) return false;
                work[num++]=child;
            }
            if (!pointer(rd,collection,0,host+childrenTable) ||
                !pointer(rd,collection,0x20,array) ||
                !value(rd,collection,0x1c,count2) || count2!=count) return false;
        }
        if (!pointer(rd,obj,0x38,collection) || !pointer(rd,obj,0,host+type)) return false;
    }
    // A requested ID missing its typed leaf is not an observed measurement.
    for (std::size_t j=0;j<Count;++j) if (ids[j]!=missing && !local.fields[j].known) return false;
    out=local;
    return true;
}
}




