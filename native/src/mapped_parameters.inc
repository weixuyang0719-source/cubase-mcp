#include "bridge-collection-ceiling.hpp"
// Paths from HostChannelAccess 0x6030..0x6262 and extracted descriptor table.
struct MappedParameter {int id;const char* category;const char* key;int count;};
#include "mapped_parameter_table.inc"
static void inspectMappedParameters(FILE* f,void* channels){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    int budget=8192,emitted=0;bool truncated=false,partial=false;
    fputs("\"ok\":true,\"read_only\":true,\"channels\":[",f);
    for(int i=0;i<n&&budget>0;++i){
        void* ch=slot<Child>(channels,11)(channels,i);--budget;if(!ch){partial=true;continue;}
        if(emitted++)fputc(',',f);char label[1024]={};channelName(ch,label,1024);
        fprintf(f,"{\"channel_index\":%d,\"name\":",i);emitUtf8(f,label);fputs(",\"parameters\":[",f);
        int rows=0;
        for(const auto& spec:mappedParameterTable){
            if(budget<=0){truncated=true;break;}
            void* group=ch;
            if(*spec.category){
                group=nullptr;int children=slot<Count>(ch,10)(ch);
                if(children<0||children>512){partial=true;}else{
                    for(int j=0;j<children&&budget>0;++j){
                        void* candidate=slot<Child>(ch,11)(ch,j);--budget;if(!candidate)continue;
                        const char* name=slot<Name>(candidate,3)(candidate);
                        if(name&&!strcmp(name,spec.category)){group=candidate;break;}
                    }
                }
            }
            int availableChildren=0;
            if(group&&spec.count>1){availableChildren=slot<Count>(group,10)(group);if(availableChildren<0||availableChildren>512){partial=true;group=nullptr;}}
            int instances=spec.count>1?spec.count:1;
            for(int k=0;k<instances&&budget>0;++k){
                --budget;void* target=group;
                if(spec.count>1)target=group&&k<availableChildren?slot<Child>(group,11)(group,k):nullptr;
                BridgeUnknown* p=target?parameter(target,spec.key):nullptr;
                if(rows++)fputc(',',f);fprintf(f,"{\"mapping_id\":%d,\"category\":",spec.id+k);jsonString(f,spec.category);
                fputs(",\"key\":",f);jsonString(f,spec.key);
                fprintf(f,",\"index\":%d,\"node_available\":%s,\"parameter_available\":%s",spec.count>1?k:-1,target?"true":"false",p?"true":"false");
                if(p){
                    using Raw=float(*)(void*);
                    const float raw=slot<Raw>(p,28)(p);
                    fputs(",\"raw\":",f);
                    if(_finite(raw))fprintf(f,"%.9g",static_cast<double>(raw));else fputs("null",f);
                    wchar_t display[256]={};formattedVolume(p,display);p->release();char utf8[1024]={};
                    fputs(",\"display\":",f);
                    if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,display,-1,utf8,1024,nullptr,nullptr))emitUtf8(f,utf8);else {fputs("null",f);partial=true;}
                }
                fputc('}',f);
            }
        }
        fputs("]}",f);if(budget<=0)truncated=true;
    }
    fprintf(f,"],\"truncated\":%s,\"partial_errors\":%s,\"visits_remaining\":%d}",truncated?"true":"false",partial?"true":"false",budget);
}
