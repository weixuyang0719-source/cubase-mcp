#pragma once
#include <cstdint>
namespace import_options_values {
struct Values{int copy=0,rate=0,format=0;};
inline bool equal(const Values&a,const Values&b){return a.copy==b.copy&&a.rate==b.rate&&a.format==b.format;}
inline bool valid(const Values&v){return v.copy>=0&&v.copy<=1&&v.rate>=0&&v.rate<=1&&v.format>=0&&v.format<=1&&(!(v.rate||v.format)||v.copy);}
struct Snapshot{Values values;uintptr_t bindings[12]{};bool present[12]{};int ids[6]{1000,1006,1008,1004,1001,1010};int ancillary[4]{};int ask=0,split=0,multiple=0;};
inline bool identity(const Snapshot&a,const Snapshot&b){for(int i=0;i<12;++i)if(a.bindings[i]!=b.bindings[i]||a.present[i]!=b.present[i])return false;return true;}
inline bool context(const Snapshot&a,const Snapshot&b){for(int i=0;i<4;++i)if(a.ancillary[i]!=b.ancillary[i])return false;return identity(a,b)&&a.ask==b.ask&&a.split==b.split&&a.multiple==b.multiple;}
struct Result{bool beforeKnown=false,afterKnown=false,finalKnown=false;bool ok=false,setAttempted=false,targetReadback=false,restoreAttempted=false,restored=false,identityChanged=false;Snapshot before,after,final;const char*error=nullptr;};
// Native notifications couple conversion->copy, copy=false->converters=false. Apply conversions first.
template<class Ops>Result run(const Values&v,bool restore,Ops&ops){Result r;if(!valid(v)){r.error="copy_required_when_converting";return r;}r.beforeKnown=ops.capture(r.before);if(!r.beforeKnown||r.before.multiple||r.before.split){r.error="fresh_single_file_unsplit_typed_import_snapshot_required";return r;}
 auto apply=[&](const Values&x){Snapshot fresh;if(!ops.capture(fresh)||!identity(r.before,fresh)){r.identityChanged=true;return false;}ops.set(r.before.ids[1],x.rate);if(!ops.capture(fresh)||!identity(r.before,fresh)){r.identityChanged=true;return false;}ops.set(r.before.ids[2],x.format);if(!ops.capture(fresh)||!identity(r.before,fresh)){r.identityChanged=true;return false;}ops.set(r.before.ids[0],x.copy);return true;};
 r.setAttempted=true;bool applied=apply(v);r.afterKnown=applied&&ops.capture(r.after);bool read=r.afterKnown&&context(r.before,r.after);r.targetReadback=read&&equal(v,r.after.values);if(!r.targetReadback)r.error="typed_import_requested_values_or_context_readback_failed";
 if(restore||!r.targetReadback){if(!r.identityChanged){r.restoreAttempted=true;bool done=apply(r.before.values);r.finalKnown=done&&ops.capture(r.final);r.restored=r.finalKnown&&context(r.before,r.final)&&equal(r.before.values,r.final.values);}if(!r.restored)r.error="import_dialog_compensation_not_verified";}else {r.final=r.after;r.finalKnown=r.afterKnown;}
 r.ok=r.targetReadback&&(!restore||r.restored);return r;}
}
