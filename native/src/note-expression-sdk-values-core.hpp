#pragma once
#include "note-expression-sdk-catalog-core.hpp"
namespace note_expression_sdk_values {
struct Request{int index=0;uint32_t type=0;double normalized=0;std::array<char16_t,128>text{};};
struct Value{bool ok=false,accepted=false,within=false,parseCalled=false,formatCalled=false;double normalized=0;int parseResult=-1,formatResult=-1;std::array<char16_t,128>display{};const char*error="unobserved";};
static bool textSame(const char16_t*a,const char16_t*b){for(unsigned i=0;i<128;++i){if(a[i]!=b[i])return false;if(!a[i])return true;}return false;}
static bool same(const Value&a,const Value&b){return a.parseCalled==b.parseCalled&&a.formatCalled==b.formatCalled&&a.ok==b.ok&&a.accepted==b.accepted&&a.within==b.within&&! compat_pins::compare(&a.normalized,&b.normalized,8)&&a.parseResult==b.parseResult&&a.formatResult==b.formatResult&&textSame(a.display.data(),b.display.data());}
template<class Parse,class Format>static Value convert(bool parse,const Request&r,const note_expression_sdk::TypeInfo&i,Parse fromText,Format toText,unsigned&callbacks){
 Value v;v.normalized=r.normalized;
 if(parse){v.parseCalled=true;++callbacks;v.parseResult=fromText(r.type,r.text.data(),v.normalized);v.accepted=v.parseResult==0;if(!v.accepted){v.error="official_SDK_text_parser_refused";return v;}}
 else v.accepted=true;
 if(!std::isfinite(v.normalized)||v.normalized<0||v.normalized>1){v.error="SDK_normalized_result_nonfinite_or_outside0to1";return v;}
 v.within=v.normalized>=i.valueDesc.minimum&&v.normalized<=i.valueDesc.maximum;
 v.formatCalled=true;++callbacks;v.formatResult=toText(r.type,v.normalized,v.display.data());
 if(v.formatResult!=0||!note_expression_sdk::text(v.display.data())){v.error="official_SDK_formatter_failed_or_unterminated";return v;}
 if(!v.within){v.error="normalized_value_outside_current_type_descriptor_range";return v;}
 v.ok=true;v.error=nullptr;return v;
}
}
