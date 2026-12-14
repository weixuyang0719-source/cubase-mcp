#pragma once
#include <vector>
#include <cstdint>
namespace linked_family_fields {
enum Field{Pitch=1,Velocity=2,Release=3,Channel=4,Number=5,Value=6};
struct Item{uintptr_t id=0;int kind=0,field=0,expected=0,value=0;};
static int limit(int kind,int field){if(kind<1||kind>5)return -1;if(field==Channel)return 15;if(kind==1&&(field==Pitch||field==Velocity||field==Release))return 127;if(kind==2&&(field==Number||field==Value))return 127;if(kind>=3&&field==Value)return kind==5?16383:127;return -1;}
static bool valid(const std::vector<Item>&items){if(items.empty()||items.size()>size_t(bridge_ceiling::kRequestItems))return false;for(size_t i=0;i<items.size();++i){auto&t=items[i];int hi=limit(t.kind,t.field);if(!t.id||hi<0||t.expected<0||t.value<0||t.expected>hi||t.value>hi)return false;for(size_t j=0;j<i;++j)if(items[j].id==t.id&&(items[j].kind!=t.kind||items[j].field==t.field))return false;}return true;}
}
