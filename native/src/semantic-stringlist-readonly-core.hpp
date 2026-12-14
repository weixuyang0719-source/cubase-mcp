#pragma once
#include <cstdint>
#include <vector>
#include <string>
namespace semantic_stringlist {
struct Option{int32_t ordinal=0,nativeValue=0;std::u16string label;bool operator==(const Option&o)const{return ordinal==o.ordinal&&nativeValue==o.nativeValue&&label==o.label;}};
struct Snapshot{bool known=false,selectedMatched=false;int32_t current=0,minimum=0,maximum=0;std::vector<Option>items;const char*error=nullptr;};
template<class Ops>Snapshot capture(Ops&o){Snapshot s;uintptr_t pin=0;auto fail=[&](const char*e){s.error=e;return s;};
 if(!o.identity(s.current,s.minimum,s.maximum))return fail("stringlist_descriptor_identity_or_range_unverified");
 bool acquired=o.acquire(pin);if(!acquired||!pin){if(pin)o.release(pin);return fail("formal_stringlist_QI_failed");}
 auto done=[&](const char*e){o.release(pin);return fail(e);};
 if(!o.role(pin))return done("formal_stringlist_interface_role_unverified");
 int n=o.count(pin);if(n<0||n>128)return done("stringlist_count_invalid_or_capacity128_exceeded");
 // Native formatter44a6800 selects item at current-min, not a guessed independent option ID.
 if(n==0){if(s.current!=-1||s.minimum!=-1||s.maximum!=-1)return done("empty_stringlist_sentinel_unverified");}
 else if(int64_t(s.maximum)-s.minimum+1!=n)return done("stringlist_range_and_count_disagree");
 for(int i=0;i<n;++i){Option v;v.ordinal=i;v.nativeValue=s.minimum+i;if(!o.label(pin,i,v.label))return done("stringlist_label_unreadable_or_overlength");s.items.push_back(v);if(v.nativeValue==s.current)s.selectedMatched=true;}
 int32_t current=0,minimum=0,maximum=0;if(!o.identity(current,minimum,maximum)||current!=s.current||minimum!=s.minimum||maximum!=s.maximum||!o.role(pin)||o.count(pin)!=n)return done("stringlist_changed_during_snapshot");
 o.release(pin);s.known=true;return s;
}
inline bool same(const Snapshot&a,const Snapshot&z){return a.known&&z.known&&a.current==z.current&&a.minimum==z.minimum&&a.maximum==z.maximum&&a.items==z.items;}
}
