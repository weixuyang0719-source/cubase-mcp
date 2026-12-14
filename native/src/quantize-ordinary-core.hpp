#pragma once
#include <vector>
namespace quantize_ordinary {
struct Row{uintptr_t binding=0,record=0,vt=0;int id=0,type=0,value=0,min=0,max=0;bool known=false,range=false;std::string key;};
using Frame=std::vector<Row>;
inline bool same(const Frame&a,const Frame&b,int except=-1){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i){auto&x=a[i];auto&y=b[i];if(x.binding!=y.binding||x.record!=y.record||x.vt!=y.vt||x.id!=y.id||x.type!=y.type||x.key!=y.key||x.known!=y.known||x.range!=y.range||x.min!=y.min||x.max!=y.max||(x.id!=except&&x.value!=y.value))return false;}return true;}
inline const Row*find(const Frame&f,int id){const Row*r=nullptr;for(auto&x:f)if(x.id==id){if(r)return nullptr;r=&x;}return r;}
inline bool allowed(const Frame&f,uintptr_t base){auto a=find(f,30009),v=find(f,30020);return a&&v&&a->key=="autoapply"&&v->key=="includecontroller"&&a->vt==base+0x6596630&&v->vt==a->vt&&a->known&&v->known&&a->value==0&&v->value>=0&&v->value<=1&&a->range&&v->range&&a->min==0&&a->max==1&&v->min==0&&v->max==1;}
struct Result{bool ok=false,set=false,restore=false,restored=false;int before=-1,after=-1;const char*error=nullptr;Frame original,changed,final;};
template<class Capture,class Set>Result run(uintptr_t b,int expected,int target,bool restore,Capture capture,Set set){Result r;Frame check;if(!capture(r.original)||!capture(check)||!same(r.original,check)||!allowed(check,b)){r.error="stable_Quantize_full_frame_and_AutoApply_false_required";return r;}r.before=find(check,30020)->value;if(r.before!=expected){r.error="expected_includecontroller_mismatch";return r;}if(target<0||target>1){r.error="boolean_target_required";return r;}if(target==r.before){r.changed=r.final=check;r.after=target;r.ok=true;r.restored=true;return r;}r.set=true;set(30020,target);if(!capture(r.changed)||!allowed(r.changed,b)||!same(r.original,r.changed,30020)||find(r.changed,30020)->value!=target){r.error="whole_known_integer_frame_after_set_unverified_no_blind_restore";return r;}r.after=target;
 if(!restore){r.final=r.changed;r.ok=true;return r;}
 if(!capture(check)||!same(check,r.changed)||!allowed(check,b)){r.error="fresh_expected_after_frame_changed_no_restore";return r;}r.restore=true;set(30020,r.before);if(!capture(r.final)||!same(r.original,r.final)||!allowed(r.final,b)){r.error="ordinary_panel_value_compensation_unverified";return r;}r.restored=true;r.ok=true;return r;}
}
