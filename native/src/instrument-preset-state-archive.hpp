#pragma once
#include "instrument-preset-state-core.hpp"
#include <cstdio>
#include <io.h>
#include <string>
// Explicit fresh caller-owned archive directory, outside original preset path.
// Each transition uses a new file, never overwrites original state. No archive reload
// or post-restart host identity authority is inferred from these opaque byte records.
namespace instrument_preset_state {
struct DurableArchive {
 std::wstring directory;unsigned sequence=0;bool failed=false;std::vector<std::wstring>paths;
 explicit DurableArchive(std::wstring d):directory(std::move(d)){}
 bool operator()(const Receipt&r){
  if(failed||directory.empty()||!r.number)return false;
  std::wstring path=directory+L"/state-"+std::to_wstring(r.number)+L"-"+std::to_wstring(sequence++)+L".bin";
  FILE*f=nullptr;if(_wfopen_s(&f,path.c_str(),L"wbx")||!f){failed=true;return false;}
  bool good=true;auto raw=[&](const void*p,size_t n){if(good&&n)good=fwrite(p,1,n,f)==n;};
  auto num=[&](uint64_t v){unsigned char b[8];for(unsigned i=0;i<8;++i)b[i]=(unsigned char)(v>>(i*8));raw(b,8);};
  auto text=[&](const std::string&s){num(s.size());raw(s.data(),s.size());};
  auto frame=[&](const Frame&x){auto&i=x.identity;num(i.pid);num(i.project);num(i.track);num(i.channel);num(i.device);num(i.component);num(i.controller);text(i.processorFuid);num(i.formalFuidMappingVerified);num(x.state.complete);num(x.state.comp.size());raw(x.state.comp.data(),x.state.comp.size());num(x.state.cont.size());raw(x.state.cont.data(),x.state.cont.size());};
  raw("IPSTv1\0",8);num(r.number);num((unsigned)r.phase);num(r.expectedKnown);num(r.everSetter);num(r.applyAttempts);num(r.restoreAttempts);text(r.presetSha256);frame(r.original);frame(r.expected);
  bool committed=good&&fflush(f)==0&&_commit(_fileno(f))==0;bool closed=fclose(f)==0;
  if(!committed||!closed){failed=true;return false;}paths.push_back(path);return true;
 }
};
}
