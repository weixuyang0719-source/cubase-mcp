// Ordinary Insert -> None, reusing the same typed selector and empty validator
// as original-load compensating removal. Included after sidechain endpoints.
static bool ordinaryPluginSidechainScope(void*channel,int index,uintptr_t root,BridgeUnknown*project,BridgeUnknown*instance){
    bool found=false;
    for(auto&entry:plugin_sidechain::leases){auto&s=*entry.second;
        if(s.pid==GetCurrentProcessId()&&s.root==root&&s.request.inserts&&s.request.target.slot==index&&
           s.request.target.epoch==controlEpoch&&s.target.project==project&&s.target.channel==channel&&s.target.nodeIdentity==instance){found=true;break;}}
    return found;
}
static void ordinaryPluginClearRequest(FILE*f,void*channels,unsigned long long requestId,const char*op,bool ready){
    auto refuse=[&](const char*error){fputs("\"ok\":false,\"mutation_submitted\":false,\"submitted\":false,\"submit_count\":0,\"setter_called\":false,\"native_submit_called\":false,\"effect_verified\":false,\"result_unknown\":false,\"refusal_stage\":\"native_preflight\",\"error\":",f);jsonString(f,error);fputc('}',f);};
    if(!ready||pluginOrdinaryClearPending.request){refuse("finish_actual_mutation_or_unknown_receipts_before_insert_None");return;}
    unsigned pid=0,serial=0,index=99;unsigned long long epoch=0,root=0;int used=0;
    if(!op||sscanf(op,"clear_insert_plugin:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:slot=%u%n",&pid,&root,&epoch,&serial,&index,&used)!=5||!used||op[used]||!root||!epoch||!serial||index>15||!requestId){refuse("invalid_ordinary_insert_None_scope");return;}
    char canonical[240];snprintf(canonical,sizeof(canonical),"clear_insert_plugin:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:slot=%u",pid,root,epoch,serial,index);
    if(strcmp(op,canonical)||pid!=GetCurrentProcessId()||epoch!=controlEpoch){refuse("stale_ordinary_insert_None_session");return;}
    auto active=currentProjectOwned();bool rootSame=active&&(uintptr_t)active==root;if(active)active->release();
    auto project=pluginCurrentProjectIdentity();void*channel=pluginResolveChannel(channels,serial);auto identity=pluginStandardIdentity((BridgeUnknown*)channel);
    if(!rootSame||!project||!channel||!identity){if(project)project->release();if(identity)identity->release();refuse("fresh_project_and_Mixer_channel_required");return;}
    auto releaseOwner=[&](){identity->release();project->release();};
    char key[64];sprintf_s(key,"inserts:slot%d:effectType",index+1);auto parameterObject=parameter(channel,key);
    if(!effectTypeParameterSupported(parameterObject)){if(parameterObject)parameterObject->release();releaseOwner();refuse("unsupported_effect_type_parameter");return;}
    auto service=pluginSelectionService();if(!service){parameterObject->release();releaseOwner();refuse("plugin_selection_service_unavailable");return;}
    NativePluginUID cid={};Result selected=readPluginSelection(service,parameterObject,&cid);
    bool empty=selected==1&&pluginUIDZero(cid)&&slot<float(*)(void*)>(parameterObject,28)(parameterObject)==0.0f&&insertSlotChildren(channel,(int)index)==0;
    service->release();parameterObject->release();
    auto ownerCurrent=[&](){auto p=currentProjectOwned();bool same=p&&(uintptr_t)p==root;if(p)p->release();return same&&pluginSameProject(project)&&pluginResolveChannel(channels,0,identity)==channel;};
    if(empty&&ownerCurrent()){
        releaseOwner();fprintf(f,"\"ok\":true,\"already_empty\":true,\"slot_index\":%u,\"mutation_submitted\":false,\"submitted\":false,\"submit_count\":0,\"setter_called\":false,\"native_submit_called\":false,\"empty_verified\":true,\"effect_verified\":true,\"result_unknown\":false,\"released_original_receipts\":[],\"native_undo_verified\":false,\"project_saved\":false,\"error\":null}",index);return;
    }
    auto instance=pluginInstanceOwned(channel,(int)index);
    if(selected!=OK||pluginUIDZero(cid)||!instance||!ownerCurrent()||!pluginRetainSlotMatches(channel,(int)index,cid,instance)){
        if(instance)instance->release();releaseOwner();refuse("current_insert_class_and_exact_instance_required");return;
    }
    if(ordinaryPluginSidechainScope(channel,(int)index,(uintptr_t)root,project,instance)){instance->release();releaseOwner();refuse("finish_and_release_original_target_sidechain_scope_before_insert_None");return;}
    PluginReceipt*matching[16]={};unsigned matchingCount=0;
    for(auto&r:pluginReceipts)if(r.number&&r.epoch==epoch&&r.project==project&&r.channel==identity&&r.instance==instance&&r.index==(int)index&&pluginUIDEqual(r.cid,cid)){
        if(!r.loadVerifiedAndJournalCommitted){instance->release();releaseOwner();refuse("target_original_load_outcome_unknown");return;}
        matching[matchingCount++]=&r;
    }
    wchar_t path[1024];swprintf_s(path,L"%lsplugin-slot-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){instance->release();releaseOwner();refuse("plugin_journal_unavailable");return;}
    char cidText[33]={};static const int order[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};for(int i=0;i<16;++i)sprintf_s(cidText+i*2,3,"%02X",cid.bytes[order[i]]);
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"action\":\"ordinary_insert_None\",\"phase\":\"before\",\"pid\":%u,\"root\":\"%llx\",\"track_id\":\"%llx-%u\",\"slot\":%u,\"cid\":\"%s\",\"instance\":\"%llx\",\"matching_original_cleanup_count\":%u}\n",requestId,pid,root,epoch,serial,index,cidText,(unsigned long long)(uintptr_t)instance,matchingCount));
    if(!durable||!ownerCurrent()||ordinaryPluginSidechainScope(channel,(int)index,(uintptr_t)root,project,instance)||!pluginRetainSlotMatches(channel,(int)index,cid,instance)){
        fclose(j);instance->release();releaseOwner();refuse(durable?"insert_identity_changed_before_None_setter":"plugin_journal_commit_failed");return;
    }
    project->addRef();identity->addRef();instance->addRef();
    pluginOrdinaryClearPending={requestId,epoch,root,project,identity,instance,cid,(int)index,false};
    bool setterCalled=false;
    bool cleared=removeOwnedPluginFromSlot(channel,(int)index,cid,instance,&setterCalled);
    pluginOrdinaryClearPending.setterCalled=setterCalled;
    bool verified=setterCalled&&cleared&&ownerCurrent();
    if(setterCalled)for(unsigned i=0;i<matchingCount;++i)matching[i]->loadVerifiedAndJournalCommitted=false;
    bool finished=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"action\":\"ordinary_insert_None\",\"phase\":\"finished\",\"setter_called\":%s,\"empty_verified\":%s,\"matching_original_cleanup_to_release\":%u}\n",requestId,setterCalled?"true":"false",verified?"true":"false",verified?matchingCount:0));fclose(j);
    bool ok=verified&&finished;
    fprintf(f,"\"ok\":%s,\"operation_request_id\":%llu,\"slot_index\":%u,\"original_CID\":\"%s\",\"mutation_submitted\":%s,\"submitted\":%s,\"submit_count\":%u,\"setter_called\":%s,\"native_submit_called\":false,\"empty_verified\":%s,\"effect_verified\":%s,\"result_unknown\":%s,\"native_undo_verified\":false,\"project_saved\":false,\"released_original_receipts\":[",ok?"true":"false",requestId,index,cidText,setterCalled?"true":"false",setterCalled?"true":"false",setterCalled?1:0,setterCalled?"true":"false",verified?"true":"false",verified?"true":"false",setterCalled&&!ok?"true":"false");
    if(ok)for(unsigned i=0;i<matchingCount;++i){if(i)fputc(',',f);fprintf(f,"\"%llx-%llu\"",matching[i]->epoch,matching[i]->number);releasePluginReceipt(*matching[i]);}
    if(ok||!setterCalled)releasePluginOrdinaryClearPending();
    fputs("],\"unknown_original_request_retained\":",f);fputs(pluginOrdinaryClearPending.request?"true":"false",f);
    fputs(",\"error\":",f);if(ok)fputs("null",f);else jsonString(f,!setterCalled?"insert_identity_changed_no_None_setter":!verified?"insert_None_effect_unknown_preserve_original_request":"insert_None_finished_journal_failed_preserve_original_request");fputc('}',f);
    instance->release();releaseOwner();
}
