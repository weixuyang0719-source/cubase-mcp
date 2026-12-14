#pragma once
#include "instrument-preset-state-core.hpp"
#include <algorithm>
#include <cstring>
namespace instrument_preset_state {
inline bool parseContainer(const Bytes&b,Preset&out,std::string&error){
 auto fail=[&](const char*s){error=s;return false;};
 auto u32=[&](size_t p){uint32_t v=0;for(unsigned j=0;j<4;++j)v|=(uint32_t)b[p+j]<<(8*j);return v;};
 auto u64=[&](size_t p){uint64_t v=0;for(unsigned j=0;j<8;++j)v|=(uint64_t)b[p+j]<<(8*j);return v;};
 if(b.size()<48||b.size()>64*1024*1024|| compat_pins::compare(b.data(),"VST3",4)||u32(4)!=1)return fail("bounded_version1_VST3_header_required");
 std::string cid((const char*)b.data()+8,32);for(char&c:cid)if(c>='a'&&c<='f')c-=32;if(!validFuid(cid))return fail("processor_FUID_ASCII_required");
 uint64_t table=u64(40);if(table<48||table>b.size()-8|| compat_pins::compare(b.data()+(size_t)table,"List",4))return fail("bounded_List_required");
 uint32_t n=u32((size_t)table+4);if(!n||n>128||n>(b.size()-(size_t)table-8)/20)return fail("complete_bounded_chunk_table_required");
 struct Span{std::string id;uint64_t offset=0,size=0;};std::vector<Span>spans;
 for(unsigned i=0;i<n;++i){size_t p=(size_t)table+8+20*i;Span s;s.id.assign((const char*)b.data()+p,4);for(unsigned char c:s.id)if(c<32||c>126)return fail("ASCII_chunk_ID_required");for(auto&old:spans)if(old.id==s.id)return fail("duplicate_chunk_ID");s.offset=u64(p+4);s.size=u64(p+12);if(s.offset<48||s.offset>table||s.size>table-s.offset)return fail("chunk_outside_data_area");if((s.id=="Comp"||s.id=="Cont")&&s.size>16*1024*1024)return fail("state_limit16MiB");spans.push_back(s);}
 for(size_t i=0;i<spans.size();++i)for(size_t k=i+1;k<spans.size();++k)if(spans[i].size&&spans[k].size&&spans[i].offset<spans[k].offset+spans[k].size&&spans[k].offset<spans[i].offset+spans[i].size)return fail("overlapping_chunks");
 Preset next;next.processorFuid=cid;for(auto&s:spans)if(s.id=="Comp"||s.id=="Cont"){Bytes bytes(b.begin()+(size_t)s.offset,b.begin()+(size_t)(s.offset+s.size));if(s.id=="Comp"){next.hasComp=true;next.comp=std::move(bytes);}else{next.hasCont=true;next.cont=std::move(bytes);}}
 if(!next.hasComp)return fail("component_chunk_required");out=std::move(next);return true;
}
}
