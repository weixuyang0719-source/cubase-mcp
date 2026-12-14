#include "semantic-owner-discovery.hpp"
// Narrow replaceable adapter contract. No first-match class lookup inference.
namespace semantic_options_owner_adapter {
static bool acquire(uintptr_t b,const char*family,uintptr_t expectedHwnd,semantic_binding_native::Owner&out,const char*&error){
 out={};native_window_context::Result windows;if(!native_window_context::acquire(b,nativeWindowContextRead,windows)){error="fresh_native_window_tree_unavailable";return false;}
 unsigned matches=0;for(unsigned wi=0;wi<windows.count;++wi){auto diagnostic=semantic_owner_discovery::decode(b,windows.rows[wi],nativeWindowContextRead);if(!diagnostic.decoded)continue;for(const auto&r:semantic_binding::roles){if(strcmp(r.family,family))continue;semantic_binding_native::Owner candidate;if(!semantic_binding_native::bind(b,windows.rows[wi],r,candidate))continue;if(candidate.hwnd==expectedHwnd){++matches;if(matches==1){out=candidate;candidate={};}}semantic_binding_native::clear(candidate);}}
 if(matches!=1){semantic_binding_native::clear(out);error=matches?"typed_family_hwnd_owner_ambiguous":"typed_family_hwnd_owner_unresolved_not_global_absence";return false;}error=nullptr;return true;
}
}
