#pragma once
#include <cstdint>
namespace explicit_project_route {
// Preserve the first present native command-window priority. Never skip a
// competing priority-1 recipient to reach the requested Project at priority2.
// Full native HWND/owner/current-unique-view/store validation remains caller-owned.
inline bool uniqueProject(bool stable,bool available,bool busy,bool blocked,int count,uintptr_t onlyRoot,uintptr_t active,uintptr_t broker,uintptr_t expected){return stable&&available&&!busy&&!blocked&&count==1&&expected&&onlyRoot==expected&&active==expected&&broker==expected;}
inline unsigned match(bool observed,bool duplicate,uintptr_t first,uintptr_t second,uintptr_t expected){
 if(!observed||!expected||duplicate!=bool(first&&first==second))return 0;
 if(first)return first==expected?1u:0u;
 return second==expected?2u:0u;
}
}
