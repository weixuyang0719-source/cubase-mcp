#pragma once
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <vector>
#include "bridge-collection-ceiling.hpp"
namespace project_selection_set {
struct Row { uintptr_t primary=0,vtable=0; bool selected=false,selectedKnown=false; };
struct Frame { std::vector<Row> rows; int count=0; unsigned flagsBefore=0,flagsAfter=0; bool complete=false,cacheRefreshed=false; const char*error=nullptr; };
// Caller must hold the formal window owner/root and verify trackMetadata.ownerBinding.
// count is the sole native call: exact store +C8 getter. It may refresh native caches.
template<class Read,class Count> Frame capture(uintptr_t b,uintptr_t store,uintptr_t observer,Read read,Count count) {
 Frame o; uintptr_t vt=0,fn=0,bind=0,listvt=0,buffer=0; int used=0,capacity=0;
 auto fail=[&](const char*e){o.error=e;return o;};
 if(!store||!read(store,&vt,8)||vt!=b+0x62e7ab8||!read(store+0x20,&bind,8)||bind!=observer)return fail("store_role_or_observer_mismatch");
 if(!read(vt+0xc8,&fn,8)||fn!=b+0x38b64d0)return fail("formal_count_profile_mismatch");
 static constexpr const auto& pin = ::compat_pins::tokens.k1096; unsigned char bytes[16];
 if(!read(fn,bytes,16)|| compat_pins::compare(bytes,pin,16))return fail("formal_count_binary_mismatch");
 if(!read(store+0x18,&o.flagsBefore,4))return fail("store_flags_unreadable");
 if(!count(store,fn,o.count)||o.count<0||o.count>bridge_ceiling::kRequestItems)return fail("formal_count_failed_or_exceeds_bound");
 o.cacheRefreshed=(o.flagsBefore&4)!=0;
 if(!read(store+0x18,&o.flagsAfter,4)||(o.flagsAfter&4))return fail("native_selection_cache_still_invalid");
 if(!read(store+0x28,&listvt,8)||listvt!=b+0x6595b28||!read(listvt+0xd0,&fn,8)||fn!=b+0x19b73c0||!read(listvt+0x108,&fn,8)||fn!=b+0x19af0a0)return fail("formal_array_profile_mismatch");
 if(!read(store+0x38,&capacity,4)||!read(store+0x44,&used,4)||!read(store+0x48,&buffer,8)||used!=o.count||capacity<used||capacity<0||(used&&!buffer))return fail("refreshed_array_header_mismatch");
 std::unordered_set<uintptr_t> seen;
 o.rows.reserve(used);seen.reserve(used);
 for(int i=0;i<used;++i){auto&r=o.rows.emplace_back();if(!read(buffer+uintptr_t(i)*8,&r.primary,8)||!r.primary||!read(r.primary,&r.vtable,8))return fail("selected_object_unreadable");if(!seen.insert(r.primary).second)return fail("duplicate_selected_object");
  if(!read(r.vtable+0x140,&fn,8)||fn!=b+0x31a5bb0)return fail("selected_object_getter_unsupported");
  unsigned char flags=0;if(!read(r.primary+0x30,&flags,1))return fail("selected_object_flag_unreadable");r.selectedKnown=true;r.selected=(flags&1)!=0;if(!r.selected)return fail("refreshed_store_contains_unselected_object");
 }
 uintptr_t endvt=0,endbuffer=0,endbind=0;int endused=0;unsigned endflags=0;
 if(!read(store,&endvt,8)||endvt!=vt||!read(store+0x20,&endbind,8)||endbind!=observer||!read(store+0x44,&endused,4)||endused!=used||!read(store+0x48,&endbuffer,8)||endbuffer!=buffer||!read(store+0x18,&endflags,4)||endflags!=o.flagsAfter)return fail("selection_source_changed");
 for(int i=0;i<used;++i){uintptr_t q=0;if(!read(buffer+uintptr_t(i)*8,&q,8)||q!=o.rows[i].primary)return fail("selection_order_changed");}
 o.complete=true;return o;
}
}
