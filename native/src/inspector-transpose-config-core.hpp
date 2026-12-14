#pragma once
#include <string>
#include <vector>
#include <utility>
namespace inspector_transpose_config_core {
struct Order{bool available=false;int low=-1,high=-1;bool swap=false;const char*error="invalid_final_range";};
static Order order(int currentLow,int currentHigh,const std::vector<std::pair<std::string,int>>&items){Order r;int low=currentLow,high=currentHigh;for(size_t i=0;i<items.size();++i){if(items[i].first=="transpose_lowest_note"){r.low=(int)i;low=items[i].second;}if(items[i].first=="transpose_highest_note"){r.high=(int)i;high=items[i].second;}}
 if(r.low<0&&r.high<0){r.available=true;r.error=nullptr;return r;}if(low<0||high>127||low>high)return r;
 // Expand the bound first when disjoint ranges move up/down. Original observer
 // otherwise changes the other bound, which is not an authorized extra write.
 if(low>currentHigh)r.swap=r.high>r.low;else if(high<currentLow)r.swap=r.low>r.high;
 r.available=true;r.error=nullptr;return r;
}
}
