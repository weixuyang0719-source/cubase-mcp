#pragma once
#include <cmath>
#include <algorithm>
namespace piano_note_trim_math {
struct Decision {bool valid=false,change=false;double cut=0;const char*error=nullptr;};
static Decision decide(bool head,double start,double end,double cut,bool skipOutside){
 Decision r;r.cut=cut;
 if(!std::isfinite(start)||!std::isfinite(end)||!std::isfinite(cut)||end<=start){r.error="finite_positive_source_note_and_cut_required";return r;}
 if(cut== (head?start:end)){r.valid=true;return r;}
 if(cut<=start||cut>=end){if(skipOutside)r.valid=true;else r.error="cut_must_intersect_note_without_deleting_or_extending";return r;}
 r.valid=r.change=true;return r;
}
static bool lineCut(int pitch,int pitch0,double time0,int pitch1,double time1,double&cut){
 if(pitch0<0||pitch0>127||pitch1<0||pitch1>127||pitch0==pitch1||!std::isfinite(time0)||!std::isfinite(time1))return false;
 if(pitch<(std::min)(pitch0,pitch1)||pitch>(std::max)(pitch0,pitch1))return false;
 cut=time0+(time1-time0)*(double(pitch-pitch0)/double(pitch1-pitch0));return std::isfinite(cut);
}
}
