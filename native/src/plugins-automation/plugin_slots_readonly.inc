#include "../bridge-collection-ceiling.hpp"
// Static ABI draft; no live validation. Include after channel_parameters.inc.
// Call only on bridge's initialization thread, with mixer service held alive.
// node children are borrowed (HostChannelAccess a6fb-a7e7); successful QI is owned.
static void pluginSlotsReadonly(FILE* f,void* channels){
    using Count=int32_t(*)(void*); using Child=void*(*)(void*,int32_t); using Name=const char*(*)(void*);
    static const UID pluginIID={0xa3,0xbe,0xa0,0x93,0xd0,0x0b,0xdb,0x45,0x8e,0x89,0x0b,0x0c,0xc1,0xe4,0x6a,0xc6};
    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){fputs("\"ok\":false,\"error\":\"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT "\"}",f);return;}
    fputs("\"ok\":true,\"static_abi_pending_live_validation\":true,\"channel_scope\":\"all_mixer_service_children_direct_Inserts_structure\",\"absence_scope\":\"a_missing_Inserts_group_or_failed_QI_is_not_proof_of_empty_plugin_slot\",\"channels\":[",f);
    int emitted=0,budget=4096;bool truncated=false;
    for(int i=0;i<n&&budget>0;++i){
        void* ch=slot<Child>(channels,11)(channels,i);--budget;if(!ch)continue;
        // Same direct channel/Insert child structure as insertSlotNode/pluginLocateOccupiedSlot.
        // Channel identifier is not an applicability whitelist: FX/Group/Synth may expose Inserts.
        const char* kind=slot<Name>(ch,3)(ch);
        if(emitted++)fputc(',',f);char label[1024]={};bool named=channelName(ch,label,1024);
        fprintf(f,"{\"channel_index\":%d,\"name\":",i);if(named)emitUtf8(f,label);else fputs("null",f);
        fputs(",\"channel_identifier\":",f);if(kind)jsonString(f,kind);else fputs("null",f);
        fputs(",\"insert_groups\":[",f);int ng=slot<Count>(ch,10)(ch),groups=0;
        if(ng<0||ng>512){ng=0;truncated=true;}
        for(int j=0;j<ng&&budget>0;++j){
            void* group=slot<Child>(ch,11)(ch,j);--budget;if(!group)continue;
            const char* g=slot<Name>(group,3)(group);if(!g||strcmp(g,"Inserts"))continue;
            if(groups++)fputc(',',f);int ns=slot<Count>(group,10)(group);
            fprintf(f,"{\"group_index\":%d,\"reported_slot_count\":%d,\"slots\":[",j,ns);
            if(ns<0||ns>256){ns=0;truncated=true;}int slots=0;
            for(int k=0;k<ns&&budget>0;++k){
                void* s=slot<Child>(group,11)(group,k);--budget;if(!s)continue;
                if(slots++)fputc(',',f);fprintf(f,"{\"index\":%d,\"identifier\":",k);jsonString(f,slot<Name>(s,3)(s));
                int nc=slot<Count>(s,10)(s);bool valid=nc>=0&&nc<=256;
                void* child=valid&&nc>0?slot<Child>(s,11)(s,0):nullptr;
                fputs(",\"first_child_identifier\":",f);if(child)jsonString(f,slot<Name>(child,3)(child));else fputs("null",f);
                Result qr=-1;BridgeUnknown* pi=nullptr;
                if(child)qr=reinterpret_cast<BridgeUnknown*>(child)->query(pluginIID,reinterpret_cast<void**>(&pi));
                bool queried=qr==OK&&pi!=nullptr;
                // Match original ownership: only consume/release a successful query result.
                if(queried)pi->release();
                fprintf(f,",\"plugin_interface_available\":%s,\"query_result\":%d,\"child_count_valid\":%s}",queried?"true":"false",qr,valid?"true":"false");
                if(!valid)truncated=true;
            }fputs("]}",f);if(budget<=0)truncated=true;
        }fputs("]}",f);if(budget<=0)truncated=true;
    }
    fprintf(f,"],\"truncated\":%s}",truncated?"true":"false");
}
