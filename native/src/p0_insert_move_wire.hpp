#pragma once
#include "p0_insert_move_permutation.hpp"
#include <charconv>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string_view>

namespace p0_insert_move_wire {
using p0_insert_move_permutation::Frame;
enum class Action { Empty, Reorder, Retain, Undo, Reconcile };
struct Request {
    unsigned pid=0,serial=0;
    uintptr_t root=0,epoch=0;
    int from=-1,to=-1;
    Frame expected{};
    unsigned long long receipt=0;
};
inline bool resolution(Action a) { return a!=Action::Empty && a!=Action::Reorder; }
template<class T> inline bool number(std::string_view s,T& value,int base) {
    if (s.empty() || (s.size()>1 && s.front()=='0')) return false;
    for(char c:s) if (!((c>='0'&&c<='9') || (base==16&&c>='a'&&c<='f'))) return false;
    const auto r=std::from_chars(s.data(),s.data()+s.size(),value,base);
    return r.ec==std::errc{} && r.ptr==s.data()+s.size();
}
inline bool field(std::string_view& wire,std::string_view key,std::string_view& value,bool last=false) {
    if(wire.substr(0,key.size())!=key) return false;
    wire.remove_prefix(key.size());
    const auto end=wire.find(':');
    if((end==wire.npos)!=last) return false;
    value=wire.substr(0,end);
    wire=last?std::string_view{}:wire.substr(end+1);
    return !value.empty();
}
inline bool frame(std::string_view wire,Frame& f) {
    for(size_t i=0;i<f.size();++i) {
        const auto pos=wire.find(',');
        if((pos==wire.npos)!=(i+1==f.size()) || !number(wire.substr(0,pos),f[i],16)) return false;
        if(f[i]) for(size_t j=0;j<i;++j) if(f[i]==f[j]) return false;
        if(pos!=wire.npos) wire.remove_prefix(pos+1);
    }
    return true;
}
inline bool parse(const char* body,Action a,Request& r) {
    if(!body || std::strlen(body)>700) return false;
    std::string_view w(body),v;
    if(!field(w,"expected_pid=",v) || !number(v,r.pid,10) || !r.pid ||
       !field(w,"expected_root=",v) || !number(v,r.root,16) || !r.root ||
       !field(w,"track_id=",v)) return false;
    const auto dash=v.find('-');
    if(dash==v.npos || !number(v.substr(0,dash),r.epoch,16) || !r.epoch ||
       !number(v.substr(dash+1),r.serial,10) || !r.serial) return false;
    if(!field(w,"from_slot=",v) || !number(v,r.from,10) || r.from<0 || r.from>15 ||
       !field(w,"to_slot=",v) || !number(v,r.to,10) || r.to<0 || r.to>15 || r.to==r.from ||
       !field(w,"expected_instances=",v,!resolution(a)) || !frame(v,r.expected)) return false;
    return !resolution(a) || (field(w,"receipt=",v,true) && number(v,r.receipt,10) && r.receipt);
}
inline bool sameScope(const Request& a,const Request& b) {
    return a.pid==b.pid && a.root==b.root && a.epoch==b.epoch && a.serial==b.serial &&
        a.from==b.from && a.to==b.to && a.expected==b.expected;
}
inline bool project(const Frame& before, int from,int to,bool occupied,bool sourceAnchor,Frame& after) {
    if(from<0 || from>=16 || to<0 || to>=16 || from==to || !before[from] ||
        ((before[to]!=0)!=occupied)) return false;
    after=before;
    after[from]=0;
    if(!occupied) {
        after[to]=before[from];
        return true;
    }
    // 2R deliberately rejects a full rack even though the native helper can
    // create a vacancy by detaching the source first. Recovery requires a hole.
    bool hasVacancy=false;
    for(auto e:before) if(!e) hasVacancy=true;
    if(!hasVacancy)return false;
    int hole=from;
    if(!sourceAnchor) {
        // Stock generic vacancy arm searches right first, including a source
        // released by the same transfer, then searches left.
        hole=to;
        while(hole<16 && after[hole]) ++hole;
        if(hole==16) {
            hole=to-1;
            while(hole>=0 && after[hole]) --hole;
            if(hole<0) return false;
        }
    }
    const int dx=(hole<to) ? 1 : -1;
    for(int i=hole;i!=to;i+=dx) after[i]=after[i+dx];
    after[to]=before[from];
    return true;
}
} // namespace p0_insert_move_wire

