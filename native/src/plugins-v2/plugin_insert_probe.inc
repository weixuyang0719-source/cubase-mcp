#include "../bridge-collection-ceiling.hpp"
#include "../plugin-selector1530-profile.hpp"
// Pinned Cubase 15.0.30.287 native VstEffectTypeValue selection, no plugin DLL loads here.
// Include after controller_readonly.inc, channel_parameters.inc, project_history.inc.
// The one caller is plugin_slot_operations.inc, which routes the two wire operations below
// through insertPluginIntoEmptySlot and removeOwnedPluginFromSlot; the bare self-test is
// dispatched from multi_bridge.inc instead.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   insert_plugin:<epochHex>-<serial>:<slot0-15>:<CID32>
//                                      MUTATING: loads the CID's plugin into an EMPTY insert
//                                      slot that must read back empty with zero children first,
//                                      then verifies the selection by reading the class id and
//                                      the controller's parameter count
//   remove_tool_plugin:<epochHex>-<serial>
//                                      MUTATING: clears the slot back to the empty effect, but
//                                      only after re-reading the class id AND re-identifying the
//                                      loaded COM instance, so a plugin swapped in meanwhile is
//                                      refused rather than unloaded
//   test_plugin_insert_restore         MUTATING: the bare self-test. Requires exactly one
//                                      audio channel named LLM_TEST, inserts the pinned SPAN
//                                      class id into slot 0, samples four parameters, then
//                                      restores the empty slot and journals every phase
//
// `pluginSelectionID` below is the broker UID that reaches the VstEffectTypeValue service; the
// `<CID32>` above is the 16-byte native FUID written 32 hex digits at a time.
struct NativePluginUID {void* vtable;unsigned char bytes[16];};
static_assert(sizeof(NativePluginUID)==24,"native FUID layout");
static const UID pluginSelectionID={0xce,0x1e,0x0c,0xf6,0xb5,0x52,0x61,0x44,0x85,0xdb,0x12,0x06,0x49,0x1e,0xfe,0x72};
static bool pluginUIDZero(const NativePluginUID&v){for(auto b:v.bytes)if(b)return false;return true;}
static bool pluginUIDEqual(const NativePluginUID&a,const NativePluginUID&b){return ! compat_pins::compare(a.bytes,b.bytes,16);}
static bool parsePluginCID(const char* text,NativePluginUID* output){
    if(!text||strlen(text)!=32)return false;*output={};
    unsigned char display[16]={};for(int i=0;i<16;++i){unsigned v=0;for(int j=0;j<2;++j){char c=text[i*2+j];int n=c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:c>='a'&&c<='f'?c-'a'+10:-1;if(n<0)return false;v=v*16+n;}display[i]=(unsigned char)v;}
    // DAWproject a560: parse 8hex uint32, 4hex uint16, 4hex uint16;
    // write native little-endian first 8 bytes; remaining 8 bytes in display order.
    static const int order[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    for(int i=0;i<16;++i)output->bytes[i]=display[order[i]];
#ifndef CUBASE_BRIDGE_TEST
    output->vtable=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+plugin_selector1530::uidVT;
#endif
    return !pluginUIDZero(*output);
}
static bool effectTypeParameterSupported(BridgeUnknown*p){
    if(!p)return false;
#ifndef CUBASE_BRIDGE_TEST
    // One pure profile read. The standard page cache stores only page
    // bounds and protection. Read the actual bytes again on every invocation.
    // End the stretch before calling any host service or releasing its lease.
    bool supported=false;
    auto inspect=[&]{NativeRegionCacheScope regions;supported=plugin_selector1530::parameter([](uintptr_t a,void*out,size_t n){if(!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;},(uintptr_t)GetModuleHandleW(nullptr),(uintptr_t)p);};
    return nativeGuardedWindow(inspect,"instrument_selector_parameter")&&supported;
#else
    return true;
#endif
}
static BridgeUnknown* pluginSelectionService(){
    BridgeUnknown*s=nullptr;Result r=slot<Result(*)(void*,const unsigned char*,void**)>(liveBroker,3)(liveBroker,pluginSelectionID,reinterpret_cast<void**>(&s));
    if(r!=OK||!s)return nullptr;
#ifndef CUBASE_BRIDGE_TEST
    // One pure profile read. The standard page cache stores only page
    // bounds and protection. Read the actual bytes again on every invocation.
    // End the stretch before calling any host service or releasing its lease.
    bool supported=false;
    auto inspect=[&]{NativeRegionCacheScope regions;supported=plugin_selector1530::service([](uintptr_t a,void*out,size_t n){if(!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;},(uintptr_t)GetModuleHandleW(nullptr),(uintptr_t)s);};
    if(!nativeGuardedWindow(inspect,"instrument_selector_service")||!supported){s->release();return nullptr;}
#endif
    return s;
}
static void* insertSlotNode(void*channel,int index){
    if(index<0||index>=16)return nullptr;using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channel,10)(channel);if(n<0||n>512)return nullptr;void* result=nullptr;int groups=0;
    for(int i=0;i<n;++i){void*g=slot<Child>(channel,11)(channel,i);if(!g)continue;const char*name=slot<Name>(g,3)(g);if(!name||strcmp(name,"Inserts"))continue;
        ++groups;int slots=slot<Count>(g,10)(g);if(slots<0||slots>256||index>=slots)return nullptr;result=slot<Child>(g,11)(g,index);}
    return groups==1?result:nullptr;
}
static int insertSlotChildren(void*channel,int index){void*s=insertSlotNode(channel,index);if(!s)return -1;int n=slot<int32_t(*)(void*)>(s,10)(s);return n>=0&&n<=256?n:-1;}
static Result readPluginSelection(BridgeUnknown*service,BridgeUnknown*param,NativePluginUID*out){*out={};return slot<Result(*)(void*,void*,NativePluginUID*)>(service,9)(service,param,out);}
static const UID pluginUnknownID={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
static BridgeUnknown* pluginInstanceOwned(void*channel,int index){
    void*s=insertSlotNode(channel,index);if(!s||insertSlotChildren(channel,index)!=1)return nullptr;
    auto*n=reinterpret_cast<BridgeUnknown*>(slot<void*(*)(void*,int32_t)>(s,11)(s,0));
    BridgeUnknown*identity=nullptr;if(n&&n->query(pluginUnknownID,reinterpret_cast<void**>(&identity))==OK)return identity;return nullptr;
}
static bool pluginJournalCommit(FILE*j,int written){return written>=0&&fflush(j)==0&&_commit(_fileno(j))==0;}
struct PluginMutationResult {bool ok=false,empty_before=false,selected=false,controller_available=false,restored=false;Result set_result=-1,get_result=-1;int parameter_count=-1;const char* error=nullptr;};
// Low-level typed helpers: caller validates cache/class/category, active project,
// session track handle, journal and UI thread before calling. No persistent receipt here.
static PluginMutationResult insertPluginIntoEmptySlot(void*channel,int index,const NativePluginUID&cid,BridgeUnknown**instance=nullptr){
    if(instance)*instance=nullptr;PluginMutationResult result;char key[64];
    if(index<0||index>=16||pluginUIDZero(cid)){result.error="invalid_slot_or_cid";return result;}
    sprintf_s(key,"inserts:slot%d:effectType",index+1);
    BridgeUnknown*p=parameter(channel,key);if(!effectTypeParameterSupported(p)){if(p)p->release();result.error="unsupported_effect_type_parameter";return result;}
    BridgeUnknown*s=pluginSelectionService();if(!s){p->release();result.error="plugin_selection_service_unavailable";return result;}
    NativePluginUID before={};Result gr=readPluginSelection(s,p,&before);
    float raw=slot<float(*)(void*)>(p,28)(p);
    result.empty_before=(gr==1&&pluginUIDZero(before)&&raw==0.0f&&insertSlotChildren(channel,index)==0);
    if(!result.empty_before){s->release();p->release();result.error="require_empty_insert_slot";return result;}
    result.set_result=slot<Result(*)(void*,void*,const NativePluginUID*)>(s,8)(s,p,&cid);
    NativePluginUID observed={};result.get_result=readPluginSelection(s,p,&observed);
    result.selected=result.get_result==OK&&pluginUIDEqual(observed,cid);
    if(result.selected&&instance)*instance=pluginInstanceOwned(channel,index);
    if(result.selected&&insertSlotChildren(channel,index)>0){
        void*node=slot<void*(*)(void*,int32_t)>(insertSlotNode(channel,index),11)(insertSlotNode(channel,index),0);
        Result qr,ar;const char*source;BridgeUnknown*c=acquiredPluginController(reinterpret_cast<BridgeUnknown*>(node),&qr,&ar,&source);
        if(c){result.controller_available=true;result.parameter_count=slot<int32_t(*)(void*)>(c,8)(c);c->release();}
    }
    result.ok=result.set_result==OK&&result.selected&&result.controller_available&&result.parameter_count>=0&&result.parameter_count<=65536;
    if(!result.ok)result.error="insert_readback_not_verified";
    s->release();p->release();return result;
}
static bool removeOwnedPluginFromSlot(void*channel,int index,const NativePluginUID&expected,BridgeUnknown*expectedInstance=nullptr,bool*setterCalled=nullptr){
    if(setterCalled)*setterCalled=false;
    if(index<0||index>=16||pluginUIDZero(expected))return false;char key[64];sprintf_s(key,"inserts:slot%d:effectType",index+1);
    BridgeUnknown*p=parameter(channel,key);if(!effectTypeParameterSupported(p)){if(p)p->release();return false;}
    BridgeUnknown*s=pluginSelectionService();if(!s){p->release();return false;}NativePluginUID current={};
    bool owns=readPluginSelection(s,p,&current)==OK&&pluginUIDEqual(current,expected);
    if(owns&&expectedInstance){BridgeUnknown*currentInstance=pluginInstanceOwned(channel,index);owns=currentInstance==expectedInstance;if(currentInstance)currentInstance->release();}
    bool restored=false;if(owns){
        // This parameter's normalized zero maps to integer min=0 (empty effect).
        // +e8 wrapper -> normalized integer setter then normal changed notification.
        if(setterCalled)*setterCalled=true;
        slot<void(*)(void*,float,bool)>(p,29)(p,0.0f,true);
        NativePluginUID after={};Result r=readPluginSelection(s,p,&after);
        restored=r==1&&pluginUIDZero(after)&&slot<float(*)(void*)>(p,28)(p)==0.0f&&insertSlotChildren(channel,index)==0;
    }s->release();p->release();return restored;
}
static void testPluginInsertRestore(FILE*f,void*channels,unsigned long long requestId){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    void*target=nullptr;int matches=0;for(int i=0;i<n;++i){void*c=slot<Child>(channels,11)(channels,i);if(!c)continue;const char*k=slot<Name>(c,3)(c);char name[1024]={};if(k&&!strcmp(k,"AudioChannel")&&channelName(c,name,1024)&&!strcmp(name,"LLM_TEST")){target=c;++matches;}}
    if(matches!=1){controlError(f,"require_exactly_one_llm_test_audio_channel");return;}
    BridgeUnknown*project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
    BridgeUnknown*targetOwned=reinterpret_cast<BridgeUnknown*>(target);targetOwned->addRef();
    auto sameProject=[&](){BridgeUnknown*p=currentProjectOwned();bool same=p==project;if(p)p->release();if(!same)return false;
        int count=slot<Count>(channels,10)(channels);if(count<0||count>512)return false;for(int i=0;i<count;++i)if(slot<Child>(channels,11)(channels,i)==target)return true;return false;};
    NativePluginUID cid={};parsePluginCID("584EDC40D3864AA19F0CD33B971765B1",&cid);
    wchar_t path[1024];swprintf_s(path,L"%lsplugin-insert-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){targetOwned->release();project->release();controlError(f,"plugin_journal_unavailable");return;}
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"id\":%llu,\"phase\":\"before\",\"track\":\"LLM_TEST\",\"slot_index\":0,\"cid\":\"584EDC40D3864AA19F0CD33B971765B1\"}\n",requestId));
    if(!durable){fclose(j);targetOwned->release();project->release();controlError(f,"plugin_journal_commit_failed");return;}
    BridgeUnknown*instance=nullptr;PluginMutationResult r;
    if(sameProject())r=insertPluginIntoEmptySlot(target,0,cid,&instance);else r.error="project_changed_before_insert";
    FILE*sample=tmpfile();
    if(sample&&instance&&r.controller_available&&sameProject()){
        void*s=insertSlotNode(target,0);BridgeUnknown*current=pluginInstanceOwned(target,0);
        if(current==instance&&s)pluginControllerReadonly(sample,reinterpret_cast<BridgeUnknown*>(slot<Child>(s,11)(s,0)),0,4);
        if(current)current->release();
    }
    // A matching class is insufficient: retain and recheck the loaded COM instance.
    if(r.selected&&instance&&sameProject()){
        bool restoreDurable=pluginJournalCommit(j,fprintf(j,"{\"id\":%llu,\"phase\":\"before_restore\",\"instance\":\"%p\"}\n",requestId,instance));
        if(restoreDurable)r.restored=removeOwnedPluginFromSlot(target,0,cid,instance);
        else r.error="plugin_restore_journal_commit_failed";
    }
    bool ok=r.ok&&r.restored;
    bool finishDurable=pluginJournalCommit(j,fprintf(j,"{\"id\":%llu,\"phase\":\"finished\",\"ok\":%s,\"restored\":%s}\n",requestId,ok?"true":"false",r.restored?"true":"false"));
    if(!finishDurable){ok=false;r.error="plugin_finished_journal_commit_failed";}
    if(!r.restored&&!r.error)r.error="plugin_restore_not_verified";
    fclose(j);if(instance)instance->release();targetOwned->release();project->release();
    fprintf(f,"\"ok\":%s,\"track\":\"LLM_TEST\",\"slot_index\":0,\"plugin\":\"SPAN\",\"class_id\":\"584EDC40D3864AA19F0CD33B971765B1\",\"empty_before\":%s,\"set_result\":%d,\"class_id_verified\":%s,\"controller_available\":%s,\"parameter_count\":%d,\"empty_restored\":%s,\"native_undo_verified\":false,\"project_saved\":false,\"error\":",ok?"true":"false",r.empty_before?"true":"false",r.set_result,r.selected?"true":"false",r.controller_available?"true":"false",r.parameter_count,r.restored?"true":"false");if(r.error)jsonString(f,r.error);else fputs("null",f);fputs(",\"parameter_sample\":",f);
    if(sample){fflush(sample);long bytes=ftell(sample);rewind(sample);if(bytes>0){int ch;while((ch=fgetc(sample))!=EOF)fputc(ch,f);}else fputs("null",f);fclose(sample);}else fputs("null",f);fputc('}',f);
}
