#pragma once
#include <array>
#include <cmath>
#include <cstdint>
namespace mixer_display_values {
struct Row {
 std::array<char16_t,128>requested{},display{};
 double normalized=NAN,plain=NAN;
 int parseResult=-1,formatResult=-1;
 bool ok=false;const char*error=nullptr;
};
template<class Parse,class Plain,class Format>
Row convert(uint32_t id,const std::array<char16_t,128>&text,Parse parse,Plain plain,Format format){
 Row r;r.requested=text;auto writable=text;
 r.parseResult=parse(id,writable.data(),&r.normalized);
 if(r.parseResult!=0){r.error="SDK_display_text_parser_rejected";return r;}
 if(!std::isfinite(r.normalized)||r.normalized<0||r.normalized>1){r.error="SDK_parsed_normalized_unavailable_or_out_of_range";return r;}
 r.plain=plain(id,r.normalized);
 if(!std::isfinite(r.plain)){r.error="SDK_reverse_plain_unavailable";return r;}
 r.formatResult=format(id,r.normalized,r.display.data());
 if(r.formatResult!=0){r.error="SDK_display_formatter_rejected";return r;}
 bool terminated=false;for(auto c:r.display)if(!c){terminated=true;break;}
 if(!terminated){r.error="SDK_formatted_text_unterminated";return r;}
 r.ok=true;return r;
}
inline bool same(const Row&a,const Row&b){return a.ok&&b.ok&&a.requested==b.requested&&a.display==b.display&&a.normalized==b.normalized&&a.plain==b.plain&&a.parseResult==b.parseResult&&a.formatResult==b.formatResult;}
}
