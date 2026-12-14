#include "bridge-collection-ceiling.hpp"
// Persistent session insert receipts. Include after control_operations.inc and
// plugins-v2/plugin_insert_probe.inc. All calls, including cleanup, run on host UI thread.
// Routing lives in multi_bridge.inc; the dispatcher passes the operation with its prefix intact,
// which is why pluginSlotRequest compares the prefix itself.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   insert_plugin:<epochHex>-<serial>:<slot0-15>:<CID32>
//                                      MUTATING: loads the CID's plugin into an EMPTY insert
//                                      slot and replies with the receipt that names it
//                                      afterwards
//   remove_tool_plugin:<epochHex>-<serial>
//                                      MUTATING: clears the slot named by the stored receipt
//                                      number, after re-checking that the project, the channel
//                                      and the loaded instance are all still the ones recorded
//
// Field syntax, as the parser reads it: the epoch is hexadecimal and must equal controlEpoch
// (the same stale-session gate every other write uses). The serial is decimal; the slot and
// the receipt number are decimal too; the class id is 32 hex digits, upper or lower case.
// In remove_tool_plugin the field after the dash is the RECEIPT number, not the serial: the
// channel is taken from the receipt's retained identity. A receipt is valid only while the
// session that created it is still alive.
struct PluginReceipt {
    unsigned long long number=0,epoch=0;
    BridgeUnknown*project=nullptr;BridgeUnknown*channel=nullptr;BridgeUnknown*instance=nullptr;
    NativePluginUID cid={};int index=0;
    bool loadVerifiedAndJournalCommitted=false;
};
static PluginReceipt pluginReceipts[16]={};
static unsigned long long nextPluginReceipt=1;
static void releasePluginReceipt(PluginReceipt&r){
    if(r.instance)r.instance->release();if(r.channel)r.channel->release();if(r.project)r.project->release();r={};
}
// Ordinary None selection needs no original load receipt. A submitted result
// that cannot be verified retains only its original request/strong identities.
// Normal success releases this record in the same call. No replay/force-clear API.
struct PluginOrdinaryClearPending {
    unsigned long long request=0,epoch=0,root=0;
    BridgeUnknown*project=nullptr,*channel=nullptr,*instance=nullptr;
    NativePluginUID cid={};int index=0;bool setterCalled=false;
};
static PluginOrdinaryClearPending pluginOrdinaryClearPending;
static void releasePluginOrdinaryClearPending(){
    auto&r=pluginOrdinaryClearPending;
    if(r.instance)r.instance->release();if(r.channel)r.channel->release();if(r.project)r.project->release();r={};
}
static void clearPluginReceipts(){for(auto&r:pluginReceipts)releasePluginReceipt(r);releasePluginOrdinaryClearPending();}
static BridgeUnknown* pluginStandardIdentity(BridgeUnknown*p){
    BridgeUnknown*out=nullptr;if(!p)return nullptr;Result r=p->query(pluginUnknownID,reinterpret_cast<void**>(&out));
    if(r!=OK){if(out)out->release();return nullptr;}return out;
}
static BridgeUnknown* pluginCurrentProjectIdentity(){BridgeUnknown*p=currentProjectOwned();if(!p)return nullptr;BridgeUnknown*i=pluginStandardIdentity(p);p->release();return i;}
static bool pluginSameProject(BridgeUnknown*expected){BridgeUnknown*p=pluginCurrentProjectIdentity();bool same=p&&p==expected;if(p)p->release();return same;}
static void* pluginResolveChannel(void*channels,unsigned serial,BridgeUnknown*expected=nullptr){
    if(!channels)return nullptr;int n=slot<int32_t(*)(void*)>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels)return nullptr;
    void*result=nullptr;int matches=0;
    for(auto&h:channelHandles)h.seen=false;
    for(int i=0;i<n;++i){void*node=slot<void*(*)(void*,int32_t)>(channels,11)(channels,i);if(!node)continue;int h=handleFor(node);if(h<0)continue;
        bool match=expected?channelHandles[h].identity==expected:channelHandles[h].serial==serial;
        if(match){result=node;++matches;}}
    for(auto&h:channelHandles)if(h.identity&&!h.seen){h.identity->release();h={};}
    return matches==1?result:nullptr;
}
static bool pluginWireUInt(const char*begin,const char*end,unsigned base,unsigned long long maximum,unsigned long long*out){
    if(begin==end)return false;unsigned long long v=0;
    for(const char*p=begin;p<end;++p){unsigned d=*p>='0'&&*p<='9'?*p-'0':*p>='a'&&*p<='f'?*p-'a'+10:99;if(d>=base||d>maximum||v>(maximum-d)/base)return false;v=v*base+d;}*out=v;return true;
}
static void pluginSlotRequest(FILE*f,void*channels,unsigned long long requestId,const char*op){
    if(!op||(strncmp(op,"remove_tool_plugin:",19)&&strncmp(op,"insert_plugin:",14))){controlError(f,"invalid_plugin_request");return;}
    bool remove=!strncmp(op,"remove_tool_plugin:",19);unsigned long long epoch=0,serial=0,index=0,number=0;NativePluginUID cid={};PluginReceipt*receipt=nullptr;
    const char*body=op+(remove?19:14);const char*dash=strchr(body,'-');
    if((!remove&&strncmp(op,"insert_plugin:",14))||!dash||!pluginWireUInt(body,dash,16,~0ull,&epoch)||!epoch){controlError(f,"invalid_plugin_request");return;}
    if(remove){
        if(!pluginWireUInt(dash+1,op+strlen(op),10,~0ull,&number)||!number){controlError(f,"invalid_plugin_receipt");return;}
        for(auto&r:pluginReceipts)if(r.number==number&&r.epoch==epoch)receipt=&r;
        if(!receipt){controlError(f,"unknown_plugin_receipt");return;}
    }else{
        const char*colon=strchr(dash+1,':');const char*last=colon?strchr(colon+1,':'):nullptr;
        if(!colon||!last||!pluginWireUInt(dash+1,colon,10,0xffffffffull,&serial)||!serial||!pluginWireUInt(colon+1,last,10,15,&index)||!parsePluginCID(last+1,&cid)){controlError(f,"invalid_plugin_request");return;}
        for(auto&r:pluginReceipts)if(!r.number){receipt=&r;break;}
        if(!receipt||!nextPluginReceipt){controlError(f,"plugin_receipt_capacity_reached");return;}
    }
    if(!controlEpoch||epoch!=controlEpoch){controlError(f,"stale_session_track_id");return;}
    BridgeUnknown*project=pluginCurrentProjectIdentity();if(!project){controlError(f,"no_current_project_identity");return;}
    if(remove&&project!=receipt->project){project->release();controlError(f,"plugin_project_changed");return;}
    void*target=pluginResolveChannel(channels,(unsigned)serial,remove?receipt->channel:nullptr);
    if(!target){project->release();controlError(f,"track_no_longer_present");return;}
    BridgeUnknown*identity=pluginStandardIdentity(reinterpret_cast<BridgeUnknown*>(target));
    if(!identity){project->release();controlError(f,"channel_identity_unavailable");return;}
    wchar_t path[1024];swprintf_s(path,L"%lsplugin-slot-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){identity->release();project->release();controlError(f,"plugin_journal_unavailable");return;}
    if(!remove){number=nextPluginReceipt++;}
    char cidText[33]={};
    const NativePluginUID& journalCID=remove?receipt->cid:cid;
    static const int cidOrder[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    for(int i=0;i<16;++i)sprintf_s(cidText+i*2,3,"%02X",journalCID.bytes[cidOrder[i]]);
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"before\",\"remove\":%s,\"receipt\":\"%llx-%llu\",\"slot\":%d,\"cid\":\"%s\",\"track_serial\":%llu}\n",requestId,remove?"true":"false",epoch,number,remove?receipt->index:(int)index,cidText,serial));
    bool ok=false,changed=false;const char*error=nullptr;
    if(!durable)error="plugin_journal_commit_failed";
    else if(!pluginSameProject(project)||pluginResolveChannel(channels,0,identity)!=target)error="project_or_channel_changed";
    else if(remove){
        // Helper verifies BOTH current class and standard IUnknown identity before clear.
        receipt->loadVerifiedAndJournalCommitted=false;
        ok=removeOwnedPluginFromSlot(target,receipt->index,receipt->cid,receipt->instance);changed=ok;
        if(ok)releasePluginReceipt(*receipt);else error="plugin_changed_or_remove_not_verified";
    }else{
        BridgeUnknown*instance=nullptr;PluginMutationResult r=insertPluginIntoEmptySlot(target,(int)index,cid,&instance);
        changed=r.selected||r.set_result==OK;ok=r.ok&&instance&&pluginSameProject(project);
        if(r.selected&&instance){*receipt={number,epoch,project,identity,instance,cid,(int)index};project=nullptr;identity=nullptr;}
        else if(instance)instance->release();
        if(!ok)error=r.error?r.error:"plugin_identity_or_project_not_verified";
    }
    bool finish=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"finished\",\"receipt\":\"%llx-%llu\",\"ok\":%s,\"changed\":%s}\n",requestId,epoch,number,ok?"true":"false",changed?"true":"false"));
    if(!finish){ok=false;error="plugin_finished_journal_commit_failed";}fclose(j);
    if(!remove&&receipt->number)receipt->loadVerifiedAndJournalCommitted=ok&&finish;
    if(identity)identity->release();if(project)project->release();
    fprintf(f,"\"ok\":%s,\"changed\":%s,\"project_saved\":false,\"native_undo_verified\":false,\"receipt\":",ok?"true":"false",remove&&!ok?"null":changed?"true":"false");
    if(receipt->number)fprintf(f,"\"%llx-%llu\"",receipt->epoch,receipt->number);else fputs("null",f);
    fputs(",\"error\":",f);if(error)jsonString(f,error);else fputs("null",f);fputc('}',f);
}

// Receipt-only keep: never selects/removes a plugin and never calls project history.
static bool pluginRetainSlotMatches(void*channel,int index,const NativePluginUID&cid,BridgeUnknown*expectedInstance){
    if(index<0||index>=16||!expectedInstance||pluginUIDZero(cid))return false;
    char key[64];sprintf_s(key,"inserts:slot%d:effectType",index+1);
    auto p=parameter(channel,key);if(!effectTypeParameterSupported(p)){if(p)p->release();return false;}
    auto s=pluginSelectionService();if(!s){p->release();return false;}NativePluginUID current={};
    bool matches=readPluginSelection(s,p,&current)==OK&&pluginUIDEqual(current,cid);
    auto instance=pluginInstanceOwned(channel,index);matches=matches&&instance==expectedInstance;
    if(instance)instance->release();s->release();p->release();return matches;
}
static void retainPluginReceiptRequest(FILE*f,void*channels,unsigned long long requestId,const char*op,bool knownCleanupOnlyPending){
    auto refused=[&](const char*error){fputs("\"ok\":false,\"receipt_released\":false,\"plugin_changed\":false,\"native_submit_called\":false,\"error\":",f);jsonString(f,error);fputc('}',f);};
    if(!knownCleanupOnlyPending){refused("retain_requires_only_verified_original_plugin_cleanup_receipts_finish_mutation_or_unknown_receipts_first");return;}
    unsigned long long epoch=0,number=0,root=0;unsigned pid=0;int n=0;
    if(!op||sscanf(op,"retain_tool_plugin:%llx-%llu:expected_pid=%u:expected_root=%llx%n",&epoch,&number,&pid,&root,&n)!=4||!n||op[n]||!epoch||!number||!pid||!root){refused("invalid_plugin_retain_scope");return;}
    char canonical[200];snprintf(canonical,sizeof(canonical),"retain_tool_plugin:%llx-%llu:expected_pid=%u:expected_root=%llx",epoch,number,pid,root);
    if(strcmp(op,canonical)||epoch!=controlEpoch||pid!=GetCurrentProcessId()){refused("stale_plugin_retain_session_or_PID");return;}
    PluginReceipt*receipt=nullptr;for(auto&r:pluginReceipts)if(r.number==number&&r.epoch==epoch){if(receipt){refused("duplicate_plugin_retain_receipt");return;}receipt=&r;}
    if(!receipt){refused("unknown_plugin_receipt");return;}
    auto active=currentProjectOwned();bool rootSame=active&&(uintptr_t)active==root;if(active)active->release();
    auto project=pluginCurrentProjectIdentity();if(!rootSame||!project||project!=receipt->project){if(project)project->release();refused("plugin_retain_project_changed");return;}
    void*target=pluginResolveChannel(channels,0,receipt->channel);auto channel=pluginStandardIdentity((BridgeUnknown*)target);
    auto instance=target?pluginInstanceOwned(target,receipt->index):nullptr;
    bool same=target&&channel==receipt->channel&&instance==receipt->instance&&pluginRetainSlotMatches(target,receipt->index,receipt->cid,instance);
    if(!same){if(instance)instance->release();if(channel)channel->release();project->release();refused("plugin_retain_channel_slot_class_or_instance_changed");return;}
    wchar_t path[1024];swprintf_s(path,L"%lsplugin-slot-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");
    if(!j){instance->release();channel->release();project->release();refused("plugin_journal_unavailable");return;}
    const int index=receipt->index;NativePluginUID cid=receipt->cid;
    bool durable=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"before\",\"action\":\"retain\",\"receipt\":\"%llx-%llu\",\"slot\":%d}\n",requestId,epoch,number,index));
    active=currentProjectOwned();rootSame=active&&(uintptr_t)active==root;if(active)active->release();
    same=durable&&rootSame&&pluginSameProject(project)&&pluginResolveChannel(channels,0,channel)==target&&pluginRetainSlotMatches(target,index,cid,instance);
    if(!same){fclose(j);instance->release();channel->release();project->release();refused(durable?"plugin_retain_identity_changed_before_release":"plugin_journal_commit_failed");return;}
    // Keep independent strong identities across dropping only this receipt's refs.
    releasePluginReceipt(*receipt);
    bool kept=pluginSameProject(project)&&pluginResolveChannel(channels,0,channel)==target&&pluginRetainSlotMatches(target,index,cid,instance);
    bool finished=pluginJournalCommit(j,fprintf(j,"{\"request\":%llu,\"phase\":\"finished\",\"action\":\"retain\",\"receipt\":\"%llx-%llu\",\"receipt_released\":true,\"same_instance_present\":%s}\n",requestId,epoch,number,kept?"true":"false"));fclose(j);
    instance->release();channel->release();project->release();
    fprintf(f,"\"ok\":%s,\"receipt_released\":true,\"original_receipt\":\"%llx-%llu\",\"slot_index\":%d,\"same_instance_present\":%s,\"plugin_changed\":false,\"plugin_removed\":false,\"native_submit_called\":false,\"native_undo_called\":false,\"project_saved\":false,\"result_unknown\":%s,\"error\":",kept&&finished?"true":"false",epoch,number,index,kept?"true":"false",kept&&finished?"false":"true");
    if(!kept)jsonString(f,"plugin_retain_post_release_identity_unverified");else if(!finished)jsonString(f,"plugin_retain_finished_journal_commit_failed_receipt_already_released");else fputs("null",f);fputc('}',f);
}
