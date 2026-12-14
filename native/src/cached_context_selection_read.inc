// Include after selected_list_read.inc. Strict readonly cached provider: no lazy calls.
#include "cached_provider_binary.inc"
static bool readCachedContextSelectedList(const void* context,const unsigned char* host,const SelectedGraphBinding* graph,int graphCount,SelectedNativeListRead& out){
 out=SelectedNativeListRead();if(!host||!cachedSelectionProviderBinary(host)){out.error="unsupported_cached_selection_provider_binary";return false;}
 uintptr_t vt=0,getter=0,model=0,mvt=0,factory=0,fvt=0,factoryContext=0,list=0,observer=0;
 auto c=(const unsigned char*)context;
 if(!selectionSpan(c,0xa8)||!selectionWord(c,vt)||!selectionWord((void*)(vt+0x3d0),getter)||getter!=(uintptr_t)host+0x478b220){out.error="context_selection_getter_not_verified";return false;}
 if(!selectionWord(c+0xa0,model)||!model){out.error="selection_model_cache_not_initialized_no_factory_called";return false;}
 if(!selectionSpan((void*)model,0x20)||!selectionWord((void*)model,mvt)||mvt!=(uintptr_t)host+0x65d8478){out.error="selection_model_layout_mismatch";return false;}
 selectionWord((void*)(model+0x18),factory);selectionWord((void*)(model+0x10),list);
 if(!factory||!selectionSpan((void*)factory,0x10)||!selectionWord((void*)factory,fvt)||fvt!=(uintptr_t)host+0x6304920||!selectionWord((void*)(factory+8),factoryContext)||factoryContext!=(uintptr_t)context){out.error="selection_factory_context_association_mismatch";return false;}
 if(!list){out.error="selection_list_cache_not_initialized_no_factory_called";return false;}
 if(!selectionWord((void*)(list+0x20),observer)||observer!=(uintptr_t)context+0x68){out.error="selection_list_observer_context_mismatch";return false;}
 if(!readConcreteSelectedList((void*)list,host,graph,graphCount,out))return false;
 uintptr_t finalModel=0,finalList=0;selectionWord(c+0xa0,finalModel);selectionWord((void*)(model+0x10),finalList);
 if(finalModel!=model||finalList!=list){out.error="selection_provider_changed_during_read";return false;}
 // Source is associated with this exact native context. Caller still must prove
 // that context belongs to the intended live Project/KeyEditor/owner.
 out.liveContextVerified=false;return true;
}
