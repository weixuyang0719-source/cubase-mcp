#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
namespace mixdown_formal_values {
struct Snapshot {wchar_t name[512]{},path[1024]{};double start=0,end=0;uint64_t startNative=0,endNative=0;uintptr_t controller=0,nameBinding=0,startBinding=0,endBinding=0;};
inline bool identity(const Snapshot&a,const Snapshot&b){return a.controller==b.controller&&a.nameBinding==b.nameBinding&&a.startBinding==b.startBinding&&a.endBinding==b.endBinding;}
inline bool values(const Snapshot&a,const Snapshot&b){return !wcscmp(a.name,b.name)&&!wcscmp(a.path,b.path)&&a.start==b.start&&a.end==b.end&&a.startNative==b.startNative&&a.endNative==b.endNative;}
struct Request{const wchar_t*name=nullptr;double start=0,end=0;bool restore=true;};
struct Result{Snapshot before{},after{},final{};bool beforeKnown=false,afterKnown=false,finalKnown=false,setAttempted=false,restorationAttempted=false,restored=false,ok=false;const char*error=nullptr;};
template<class Ops> Result run(const Request&r,Ops&ops){Result o;
 if(!r.name||!*r.name||wcslen(r.name)>=512||!std::isfinite(r.start)||!std::isfinite(r.end)||r.start<0||r.end<r.start){o.error="invalid_finite_positive_export_range_or_name";return o;}
 if(!ops.capture(o.before)){o.error="initial_fresh_value_snapshot_unavailable";return o;}o.beforeKnown=true;
 auto apply=[&](const wchar_t*name,double start,double end){Snapshot f;if(!ops.capture(f)||!identity(o.before,f))return false;
  o.setAttempted=true;if(!ops.setTime(15,end))return false;
  if(!ops.capture(f)||!identity(o.before,f)||!ops.setTime(14,start))return false;
  if(!ops.capture(f)||!identity(o.before,f)||!ops.setName(name))return false;
  return true;};
 const bool applied=apply(r.name,r.start,r.end);o.afterKnown=ops.capture(o.after)&&identity(o.before,o.after);
 const bool observed=applied&&o.afterKnown&&!wcscmp(o.after.name,r.name)&&!wcscmp(o.after.path,o.before.path)&&std::isfinite(o.after.start)&&std::isfinite(o.after.end)&&o.after.end>=o.after.start&&o.after.start==r.start&&o.after.end==r.end;
 if(r.restore||!observed){o.restorationAttempted=o.setAttempted;
  if(o.setAttempted){const bool attempted=apply(o.before.name,o.before.start,o.before.end);o.finalKnown=ops.capture(o.final)&&identity(o.before,o.final);o.restored=attempted&&o.finalKnown&&values(o.before,o.final);}
  else{o.final=o.before;o.finalKnown=true;o.restored=true;}
 }else{o.final=o.after;o.finalKnown=o.afterKnown;}
 o.ok=observed&&(!r.restore||o.restored);if(!observed)o.error="formal_value_write_or_independent_target_readback_failed";else if(r.restore&&!o.restored)o.error="exact_native_value_compensation_not_verified";
 return o;
}
}
