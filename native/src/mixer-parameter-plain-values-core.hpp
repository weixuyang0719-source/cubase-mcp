#pragma once
#include <cmath>
#include <cstdint>
#include <array>
#include <cstring>
namespace mixer_plain_values {
struct Row {
    double requested=0,normalized=NAN,roundtrip=NAN;
    std::array<char16_t,128>display{};
    int formatResult=-1;
    bool ok=false;
    const char*error=nullptr;
};
// All three callbacks are formal IEditController queries. In particular this
// helper has no setter, heuristic Hz/dB formula, or invented step quantization.
template<class ToNormalized,class ToPlain,class Format>
Row convert(uint32_t id,double value,ToNormalized toNormalized,ToPlain toPlain,Format format){
    Row row;row.requested=value;
    if(!std::isfinite(value)){row.error="finite_plugin_plain_value_required";return row;}
    row.normalized=toNormalized(id,value);
    if(!std::isfinite(row.normalized)||row.normalized<0||row.normalized>1){row.error="SDK_normalized_value_unavailable_or_out_of_range";return row;}
    row.roundtrip=toPlain(id,row.normalized);
    if(!std::isfinite(row.roundtrip)){row.error="SDK_reverse_plain_value_unavailable";return row;}
    row.formatResult=format(id,row.normalized,row.display.data());
    if(row.formatResult!=0){row.error="SDK_formatted_value_unavailable";return row;}
    row.ok=true;return row;
}
inline bool same(const Row&a,const Row&b){
    return a.ok&&b.ok&&a.requested==b.requested&&a.normalized==b.normalized&&
        a.roundtrip==b.roundtrip&&a.formatResult==b.formatResult&&a.display==b.display;
}
}
