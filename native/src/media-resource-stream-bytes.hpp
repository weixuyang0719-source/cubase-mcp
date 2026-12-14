#pragma once
#include <cstdint>
#include <vector>
#include <limits>
namespace preset_resource_bytes_candidate {
using Result=int32_t;
struct Ops {Result(*query)(void*,const unsigned char*,void**);void(*release)(void*);Result(*read)(void*,void*,int32_t,int32_t*);Result(*seek)(void*,int64_t,int32_t,int64_t*);};
// SDK IBStream Windows TUID, also existing production strip_state_stream.inc.
static const unsigned char iid[16]={0xa2,0x6e,0xbf,0xc3,0x99,0x30,0x52,0x47,0x9b,0x6b,0xf9,0x90,0x1e,0xe3,0x3e,0x9b};
// Caller owns fresh native open(mode5) result; this function owns only successful QI ref.
// No write/setState/native reader allocation or virtual-base offset copied.
inline bool readBounded(void*opened,const Ops&o,std::vector<unsigned char>&bytes){
 bytes.clear();if(!opened||!o.query||!o.release||!o.read||!o.seek)return false;void*s=nullptr;
 if(o.query(opened,iid,&s)!=0||!s)return false;
 struct Lease{void*p;const Ops&o;~Lease(){o.release(p);}}lease{s,o};
 int64_t end=-1,pos=-1;constexpr int64_t bound=64ll*1024*1024;
 if(o.seek(s,0,2,&end)!=0||end<48||end>bound||o.seek(s,0,0,&pos)!=0||pos!=0)return false;
 std::vector<unsigned char>out(static_cast<size_t>(end));int64_t offset=0;
 while(offset<end){int32_t want=static_cast<int32_t>((end-offset)>65536?65536:end-offset),got=-1;if(o.read(s,out.data()+offset,want,&got)!=0||got<=0||got>want)return false;offset+=got;}
 int64_t after=-1;if(o.seek(s,0,2,&after)!=0||after!=end)return false;
 bytes.swap(out);return true;
}
}
