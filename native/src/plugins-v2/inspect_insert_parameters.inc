#include "../bridge-collection-ceiling.hpp"
// Include after controller_readonly.inc and channel_parameters.inc.
// Borrowed tree nodes: keep the mixer owner alive; call on the bridge UI thread.
static void inspectInsertParameters(FILE* f,void* channels){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    if(!channels){fputs("\"ok\":false,\"error\":\"channels_unavailable\"}",f);return;}
    int count=slot<Count>(channels,10)(channels);
    if(count<0||count>bridge_ceiling::kMixerChannels){fputs("\"ok\":false,\"error\":\"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT "\"}",f);return;}
    int budget=4096,occupied=0,emitted=0;bool truncated=false;
    fputs("\"ok\":true,\"read_only\":true,\"channel_scope\":\"all_mixer_service_children_direct_Inserts_structure\",\"absence_scope\":\"complete_observed_Insert_children_only_not_unreported_channel_applicability\",\"parameters_per_controller\":128,\"occupied_slot_limit\":16,\"slots\":[",f);
    for(int i=0;i<count;++i){
        if(budget<=0){truncated=true;break;}--budget;
        void* ch=slot<Child>(channels,11)(channels,i);if(!ch)continue;
        // Same direct channel/Insert child structure as insertSlotNode/pluginLocateOccupiedSlot.
        // Channel identifier is not an applicability whitelist: FX/Group/Synth may expose Inserts.
        const char* kind=slot<Name>(ch,3)(ch);
        int groups=slot<Count>(ch,10)(ch);if(groups<0||groups>512){truncated=true;continue;}
        for(int g=0;g<groups;++g){
            if(budget<=0){truncated=true;break;}--budget;
            void* group=slot<Child>(ch,11)(ch,g);if(!group)continue;
            const char* name=slot<Name>(group,3)(group);if(!name||strcmp(name,"Inserts"))continue;
            int slots=slot<Count>(group,10)(group);if(slots<0||slots>256){truncated=true;continue;}
            for(int s=0;s<slots;++s){
                if(budget<=0){truncated=true;break;}--budget;
                void* ins=slot<Child>(group,11)(group,s);if(!ins)continue;
                int children=slot<Count>(ins,10)(ins);if(children<0||children>256){truncated=true;continue;}
                if(!children)continue;
                if(budget<=0){truncated=true;break;}--budget;
                void* plugin=slot<Child>(ins,11)(ins,0);if(!plugin)continue;
                // Count occupied nodes even when their controller QI is unsupported.
                if(occupied>=16){truncated=true;continue;}++occupied;
                if(emitted++)fputc(',',f);char label[1024]={};bool named=channelName(ch,label,1024);
                fprintf(f,"{\"channel_index\":%d,\"channel_name\":",i);if(named)emitUtf8(f,label);else fputs("null",f);
        fputs(",\"channel_identifier\":",f);if(kind)jsonString(f,kind);else fputs("null",f);
                fprintf(f,",\"insert_group_index\":%d,\"slot_index\":%d,\"plugin_identifier\":",g,s);jsonString(f,slot<Name>(plugin,3)(plugin));
                fputs(",\"controller\":",f);pluginControllerReadonly(f,reinterpret_cast<BridgeUnknown*>(plugin),0,128);fputc('}',f);
            }
        }
    }
    fprintf(f,"],\"occupied_slots_inspected\":%d,\"node_visits\":%d,\"truncated\":%s,\"has_more_slots\":%s,\"parameter_paging\":\"see_each_controller_has_more\"}",occupied,4096-budget,truncated?"true":"false",truncated?"true":"false");
}
