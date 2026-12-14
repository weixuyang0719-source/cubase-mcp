#pragma once
#include "bridge-collection-ceiling.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <unordered_set>
#include <vector>

// Read-only bounds and import-placement projections. Never use a wire ID as a pointer.
// Walk only requested paths and their ancestors, checking every leaf against host IDs.
namespace audio_bound_page {
struct Key {std::vector<int> path;uintptr_t track=0,id=0;};
using Keys=std::vector<Key>;
struct Page {unsigned pid=0;uintptr_t root=0;bool placement=false;Keys keys;};
static bool take(std::string_view& v,std::string_view marker){
 if(v.substr(0,marker.size())!=marker)return false;
 v.remove_prefix(marker.size());return true;
}
template<class T> static bool number(std::string_view& v,T& out,int base){
 if(v.empty())return false;
 auto s=v.data();auto r=std::from_chars(s,s+v.size(),out,base);
 if(r.ec!=std::errc{}||(r.ptr-s>1&&s[0]=='0'))return false;
 if(base==16)for(auto p=s;p<r.ptr;++p)if(*p>='A'&&*p<='F')return false;
 v.remove_prefix(size_t(r.ptr-s));return true;
}
static bool parse(std::string_view v,Page& out){
 out=Page{};
 if(!take(v,"expected_pid=")||!number(v,out.pid,10)||!out.pid||
    !take(v,":expected_root=")||!number(v,out.root,16)||!out.root)return false;
 out.placement=take(v,":placement=");
 if(!out.placement&&!take(v,":bounds="))return false;
 std::unordered_set<uintptr_t> ids;
 do{
  if(out.keys.size()>=size_t(bridge_ceiling::kRequestItems))return false;
  Key k;
  do{
   unsigned i=0;
   if(k.path.size()>=bridge_ceiling::kNestingDepth||!number(v,i,10)||i>=bridge_ceiling::kChildrenPerNode)return false;
   k.path.push_back(int(i));
  }while(take(v,"."));
  if(k.path.size()<2||!take(v,"@")||!number(v,k.track,16)||!k.track||
     !take(v,"@")||!number(v,k.id,16)||!k.id||!ids.insert(k.id).second)return false;
  out.keys.push_back(std::move(k));
 }while(!out.placement&&take(v,","));
 if(!v.empty())return false;
 std::sort(out.keys.begin(),out.keys.end(),[](const Key&a,const Key&b){return a.path<b.path;});
 for(size_t i=1;i<out.keys.size();++i){
  const auto&a=out.keys[i-1].path;const auto&b=out.keys[i].path;
  if(a.size()<=b.size()&&std::equal(a.begin(),a.end(),b.begin()))return false;
 }
 return true;
}
// Subranges reference only the immutable request. All children of one parent share a single iterator.
struct Span{
 const Key *first=nullptr,*last=nullptr;
 explicit operator bool()const{return first!=nullptr;}
 bool done()const{return first==last;}
 bool leaf(size_t depth)const{return !done()&&first->path.size()==depth;}
 Span child(size_t depth,int index){
  auto start=first;
  while(!done()&&depth<first->path.size()&&first->path[depth]==index)++first;
  return {start,first};
 }
};
}
