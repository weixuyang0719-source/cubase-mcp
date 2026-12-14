#pragma once
#include <vector>
#include <cstdint>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
namespace linked_time_geometry {
struct Item{uintptr_t id=0;int kind=0;uint64_t expectedStart=0,expectedLength=0;double start=0,end=0,nativeStart=0,nativeLength=0,stageDuration=0;bool changed=false;};
// Build 50: duplicate check by hash set (was O(n^2)); same verdicts.
static bool valid(const std::vector<Item>&v){if(v.empty()||v.size()>size_t(bridge_ceiling::kRequestItems))return false;std::unordered_set<uintptr_t>seen;seen.reserve(v.size()*2);for(auto&t:v){if(!t.id||t.kind<1||t.kind>5||!std::isfinite(t.start)||(t.kind==1&&(!std::isfinite(t.end)||t.end<=t.start)))return false;if(t.kind!=1&&(t.expectedLength||t.end!=0))return false;if(!seen.insert(t.id).second)return false;}return true;}
static bool parseCCProjectTicks(std::string_view suffix, uint64_t& before, uint64_t& after) {
 if(suffix.size()!=34||suffix[0]!=','||suffix[17]!=',')return false;
 auto hex=[](std::string_view text,uint64_t& result){
  result=0;
  for(char c:text){
   unsigned digit=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;
   if(digit>15)return false;
   result=(result<<4)|digit;
  }
  return true;
 };
 return hex(suffix.substr(1,16),before)&&hex(suffix.substr(18,16),after);
}
struct Stored{bool known=false;int kind=0;uint64_t start=0,length=0;};
template<class Members,class Read>static bool expectedNativeMatches(const std::vector<Item>&items,const Members&members,Read read,bool unshared=false){if(unshared?members.size()!=1:members.size()<2)return false;for(auto&t:items)for(auto id:members){auto s=read(id,t.id);if(!s.known||s.kind!=t.kind||s.start!=t.expectedStart||s.length!=t.expectedLength)return false;}return true;}
// Planned scalar projection is member-local; no affine ratio or reference scalar reuse.
template<class Map>static bool memberSpan(double local,double length,bool note,Map map,double&start,double&duration){
 if(!std::isfinite(local)||!std::isfinite(length)||(note&&length<=0))return false;if(!map(local,0,start))return false;duration=0;if(note){double end=0;if(!map(local,length,end))return false;duration=end-start;if(!std::isfinite(duration)||duration<=0)return false;}return true;
}
// Build 50: same predicate with hash sets (was O(n^2) over every event of the Part): equal sizes, every after id
// is a before id and appears once, and the ids that did not move keep their relative order.
template<class IDs,class Moved>static bool untouchedSubsequence(const IDs&before,const IDs&after,Moved moved){if(before.size()!=after.size())return false;std::unordered_set<uintptr_t>in(before.begin(),before.end()),seen;seen.reserve(after.size()*2);std::vector<uintptr_t>a,b;for(auto id:before)if(!moved(id))a.push_back(id);for(auto id:after){if(!in.count(id)||!seen.insert(id).second)return false;if(!moved(id))b.push_back(id);}return a==b;}
// The build-49 form, kept as the reference the build-50 test compares against.
template<class IDs,class Moved>static bool untouchedSubsequenceScan(const IDs&before,const IDs&after,Moved moved){if(before.size()!=after.size())return false;std::vector<uintptr_t>a,b;for(auto id:before)if(!moved(id))a.push_back(id);for(size_t i=0;i<after.size();++i){bool found=false;for(auto id:before)found|=id==after[i];if(!found)return false;for(size_t j=0;j<i;++j)if(after[i]==after[j])return false;if(!moved(after[i]))b.push_back(after[i]);}return a==b;}
}
