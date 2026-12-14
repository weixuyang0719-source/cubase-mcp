#pragma once
#include <cstdint>
#include <climits>
namespace plugin_engine_count_return {
// Consume complete pinned machine result RAX=(end-begin)>>3 before narrowing.
// The original C++ declared interface width is not established by this body alone.
using Getter=int64_t(*)(void*,int32_t);
inline bool read(Getter getter,void*manager,int32_t kind,int32_t&out){
 const int64_t actual=getter(manager,kind);
 if(actual<0||actual>INT32_MAX)return false;
 out=static_cast<int32_t>(actual);return true;
}
}
