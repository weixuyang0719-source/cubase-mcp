#pragma once
#include <array>
#include <cmath>
#include <cstdint>
namespace mixer_parameter_options {
struct Row{int index=0;double normalized=NAN,plain=NAN;std::array<char16_t,128>display{};int formatResult=-1;bool ok=false;const char*error=nullptr;};
template<class Plain,class Format>Row read(uint32_t id,int index,int steps,Plain plain,Format format){
 Row r;r.index=index;if(steps<=0||steps>255||index<0||index>steps){r.error="bounded_discrete_option_required";return r;}
 r.normalized=(double)index/steps;r.plain=plain(id,r.normalized);
 if(!std::isfinite(r.plain)){r.error="SDK_option_plain_unavailable";return r;}
 r.formatResult=format(id,r.normalized,r.display.data());
 if(r.formatResult!=0){r.error="SDK_option_formatter_rejected";return r;}
 bool terminated=false;for(auto c:r.display)if(!c){terminated=true;break;}
 if(!terminated){r.error="SDK_option_display_unterminated";return r;}
 if(!r.display[0]){r.error="SDK_option_display_empty";return r;}
 r.ok=true;return r;
}
inline bool same(const Row&a,const Row&b){return a.ok&&b.ok&&a.index==b.index&&a.normalized==b.normalized&&a.plain==b.plain&&a.display==b.display&&a.formatResult==b.formatResult;}
}
