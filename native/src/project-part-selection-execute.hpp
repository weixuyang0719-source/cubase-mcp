#pragma once
#include <vector>
#include <algorithm>
#include <cstdint>
namespace project_part_selection_edit {
struct Outcome {bool began=false,ended=false,transport=true;unsigned attempted=0;};
template<class Ops>Outcome run(const std::vector<uintptr_t>&before,const std::vector<uintptr_t>&desired,Ops&ops){
 Outcome r;auto a=before,b=desired;std::sort(a.begin(),a.end());std::sort(b.begin(),b.end());if(a==b)return r;
 if(!ops.validate()||!ops.begin()){r.transport=false;return r;}r.began=true;
 auto change=[&](uintptr_t id,bool value){if(!ops.validate())return false;++r.attempted;return ops.change(id,value);};
 for(auto id:before)if(!std::binary_search(b.begin(),b.end(),id)&&!change(id,false)){r.transport=false;break;}
 if(r.transport)for(auto id:desired)if(!std::binary_search(a.begin(),a.end(),id)&&!change(id,true)){r.transport=false;break;}
 r.ended=ops.end();if(!r.ended)r.transport=false;return r;
}
}
