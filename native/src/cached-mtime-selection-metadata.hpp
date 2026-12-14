#pragma once
#include <stdint.h>
struct CachedMTimeSelectionMetadata {
 uintptr_t view=0,viewVtable=0,model=0,modelVtable=0,cachedStore=0,cachedStoreVtable=0,factory=0;
 unsigned flags=0,mode=0; bool stable=false; const char*error=nullptr;
};
template<class Read> static bool readCachedMTimeSelectionMetadata(uintptr_t image,uintptr_t view,Read read,CachedMTimeSelectionMetadata&out){
 out=CachedMTimeSelectionMetadata{};out.view=view;
 auto fail=[&](const char*e){out.error=e;return false;};
 uintptr_t getter=0,factoryMethod=0;
 if(!read(view,&out.viewVtable,8))return fail("mtime_view_unreadable");
 uintptr_t v=out.viewVtable-image;
 if(v!=0x5e3ca70&&v!=0x5e10638&&v!=0x5e0ef78&&v!=0x5e12b98)return fail("unsupported_exact_mtime_view");
 if(!read(out.viewVtable+0x3d0,&getter,8)||getter!=image+0x37915e0||!read(out.viewVtable+0x3a8,&factoryMethod,8)||factoryMethod!=image+0x37d8b20)return fail("mtime_view_methods_mismatch");
 if(!read(view+0xa0,&out.model,8))return fail("mtime_cached_model_unreadable");
 if(!out.model)return fail("mtime_own_model_uninitialized_selection_unknown");
 if(!read(out.model,&out.modelVtable,8)||out.modelVtable!=image+0x62d4d78)return fail("mtime_model_exact_layout_unsupported");
 if(!read(out.model+8,&out.flags,4)||!read(out.model+0x10,&out.cachedStore,8)||!read(out.model+0x18,&out.factory,8)||!read(out.model+0x20,&out.mode,4)||out.mode!=8)return fail("mtime_model_fields_unsupported");
 if(out.cachedStore&&!read(out.cachedStore,&out.cachedStoreVtable,8))return fail("mtime_cached_store_unreadable");
 uintptr_t vt=0,model=0,mvt=0,store=0,factory=0,svt=0;unsigned flags=0,mode=0;
 if(!read(view,&vt,8)||vt!=out.viewVtable||!read(view+0xa0,&model,8)||model!=out.model||!read(model,&mvt,8)||mvt!=out.modelVtable||!read(model+8,&flags,4)||flags!=out.flags||!read(model+0x10,&store,8)||store!=out.cachedStore||!read(model+0x18,&factory,8)||factory!=out.factory||!read(model+0x20,&mode,4)||mode!=out.mode||(store&&(!read(store,&svt,8)||svt!=out.cachedStoreVtable)))return fail("mtime_cache_changed_during_metadata_read");
 out.stable=true;
 // A null own cache can route to a parent and is NOT an empty selection.
 // A nonnull store has no decoded selection semantics in this metadata probe.
 return true;
}
