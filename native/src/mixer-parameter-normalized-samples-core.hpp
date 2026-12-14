#pragma once
#include <array>
#include <cmath>
#include <cstdint>
namespace mixer_normalized_samples {
struct Row{double requested=NAN,plain=NAN;std::array<char16_t,128>display{};int formatResult=-1;bool ok=false;const char*error=nullptr;};
template<class Plain,class Format>Row read(uint32_t id,double n,Plain plain,Format format){
 Row r;r.requested=n;
 if(!std::isfinite(n)||n<0||n>1){r.error="finite_normalized_sample_zero_to_one_required";return r;}
 r.plain=plain(id,n);r.formatResult=format(id,n,r.display.data());
 if(!std::isfinite(r.plain)){r.error="SDK_sample_plain_unavailable";return r;}
 if(r.formatResult!=0){r.error="SDK_sample_formatter_rejected";return r;}
 bool terminated=false;for(auto c:r.display)if(!c){terminated=true;break;}
 if(!terminated){r.error="SDK_sample_display_unterminated";return r;}
 if(!r.display[0]){r.error="SDK_sample_display_empty";return r;}
 r.ok=true;return r;
}
inline bool same(const Row&a,const Row&b){return a.ok&&b.ok&&a.requested==b.requested&&a.plain==b.plain&&a.display==b.display&&a.formatResult==b.formatResult;}
}
