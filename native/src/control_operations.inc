// Session handles refer to retained COM identities, never positional channel indexes.
#include "bridge-collection-ceiling.hpp"
#include "mixer-volume-display.hpp"
#include <vector>
#include <unordered_map>
struct ChannelHandle {BridgeUnknown* identity;unsigned serial;bool seen;};
// build 44 (R25): was a fixed table of 512 handles (a project with more Mixer channels got -1 handles, i.e.
// "track_no_longer_present"). Grows with the project; index lookups by identity are hashed.
static std::vector<ChannelHandle> channelHandles;
static std::unordered_map<BridgeUnknown*,size_t> channelHandleAt;
static unsigned nextHandle=1;
static unsigned long long controlEpoch=0;
struct ToolChange {unsigned serial;float before,after;bool valid;};
static ToolChange latestChange={};
static bool formattedVolume(BridgeUnknown* p,wchar_t* out){
    int32_t capacity=256;slot<void(*)(void*,wchar_t*,int32_t*)>(p,17)(p,out,&capacity);out[255]=0;return out[0]!=0;
}
static int handleFor(void* node){
    BridgeUnknown* identity=nullptr;
    if(reinterpret_cast<BridgeUnknown*>(node)->query(unknownID,reinterpret_cast<void**>(&identity))!=OK||!identity)return -1;
    auto known=channelHandleAt.find(identity);   // entries reset elsewhere (h={}) leave stale keys: verify
    if(known!=channelHandleAt.end()&&known->second<channelHandles.size()&&channelHandles[known->second].identity==identity){
        identity->release();channelHandles[known->second].seen=true;return (int)known->second;}
    size_t free=channelHandles.size();
    for(size_t i=0;i<channelHandles.size();++i)if(!channelHandles[i].identity){free=i;break;}
    if(free==channelHandles.size()){
        if(channelHandles.size()>=(size_t)bridge_ceiling::kMixerChannels*2){identity->release();return -1;}   // memory-safety ceiling
        try{channelHandles.push_back({});}catch(...){identity->release();return -1;}
    }
    try{channelHandleAt[identity]=free;}catch(...){identity->release();return -1;}
    channelHandles[free]={identity,nextHandle++,true};return (int)free;
}
static void clearControl(){for(auto& h:channelHandles){if(h.identity)h.identity->release();h={};}channelHandleAt.clear();latestChange.valid=false;}
static void controlError(FILE* f,const char* message){fputs("\"ok\":false,\"error\":",f);jsonString(f,message);fputc('}',f);}
static void controlRequest(FILE* f,void* channels,unsigned long long requestId,const char* op){
    if(!controlEpoch)controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId();
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    using Get=float(*)(void*);using Set=void(*)(void*,float,bool);using Edit=void(*)(void*,bool);
    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    std::vector<void*> nodes((size_t)n,nullptr);std::vector<int> indexes((size_t)n,-1);
    for(auto& h:channelHandles)h.seen=false;
    for(int i=0;i<n;++i){nodes[i]=slot<Child>(channels,11)(channels,i);indexes[i]=nodes[i]?handleFor(nodes[i]):-1;}
    for(auto& h:channelHandles)if(h.identity&&!h.seen){h.identity->release();h={};}
    if(!strcmp(op,"list_tracks")){
        fputs("\"ok\":true,\"id_scope\":\"session_object_lifetime\",\"tracks\":[",f);int emitted=0;
        for(int i=0;i<n;++i){if(indexes[i]<0)continue;void* node=nodes[i];const char* kind=slot<Name>(node,3)(node);
            if(!kind||strcmp(kind,"AudioChannel"))continue;
            char name[1024]={};channelName(node,name,1024);BridgeUnknown* p=parameter(node,"volume");if(!p)continue;
            float raw=slot<Get>(p,28)(p);wchar_t display[256]={};formattedVolume(p,display);p->release();char utf8[1024]={};
            WideCharToMultiByte(CP_UTF8,0,display,-1,utf8,1024,nullptr,nullptr);
            if(emitted++)fputc(',',f);
            fprintf(f,"{\"track_id\":\"%llx-%u\",\"name\":",controlEpoch,channelHandles[indexes[i]].serial);emitUtf8(f,name);
            fputs(",\"volume_display\":",f);emitUtf8(f,utf8);if(_finite(raw))fprintf(f,",\"volume_raw\":%.9g}",(double)raw);else fputs(",\"volume_raw\":null}",f);
        }fputs("]}",f);return;
    }
    bool undo=!strcmp(op,"undo_tool_change");unsigned serial=0;unsigned long long epoch=0;double targetDb=0;int consumed=0;
    if(undo){if(!latestChange.valid){controlError(f,"no_tool_change_to_undo");return;}serial=latestChange.serial;epoch=controlEpoch;}
    else {
        if(sscanf_s(op,"set_volume:%llx-%u:%lf%n",&epoch,&serial,&targetDb,&consumed)!=3||op[consumed]!=0||!_finite(targetDb)||targetDb < -60||targetDb>6){controlError(f,"invalid_request_or_db_out_of_range");return;}
    }
    if(epoch!=controlEpoch){controlError(f,"stale_session_track_id");return;}
    void* target=nullptr;
    for(int i=0;i<n;++i)if(indexes[i]>=0&&channelHandles[indexes[i]].serial==serial)target=nodes[i];
    if(!target){controlError(f,"track_no_longer_present");return;}
    const char* kind=slot<Name>(target,3)(target);if(!kind||strcmp(kind,"AudioChannel")){controlError(f,"not_an_audio_track");return;}
    BridgeUnknown* p=parameter(target,"volume");if(!p){controlError(f,"volume_unavailable");return;}
    float before=slot<Get>(p,28)(p);
    if(!_finite(before)){p->release();controlError(f,"nonfinite_volume");return;}
    if(undo&&before!=latestChange.after){p->release();controlError(f,"volume_changed_since_tool_edit");return;}
    wchar_t journalPath[1024];swprintf_s(journalPath,L"%lscontrol-journal.jsonl",bridgeDir);FILE* journal=nullptr;_wfopen_s(&journal,journalPath,L"ab");
    if(!journal){p->release();controlError(f,"journal_unavailable");return;}
    fprintf(journal,"{\"request\":%llu,\"phase\":\"before\",\"track_id\":\"%llx-%u\",\"before_raw\":%.9g,\"undo\":%s}\n",requestId,epoch,serial,(double)before,undo?"true":"false");fflush(journal);_commit(_fileno(journal));
    slot<Edit>(p,15)(p,true);
    if(undo)slot<Set>(p,29)(p,latestChange.before,true);
    else {wchar_t text[64];swprintf_s(text,L"%.9f",targetDb);slot<void(*)(void*,const wchar_t*,bool)>(p,18)(p,text,true);}
    float after=slot<Get>(p,28)(p);wchar_t display[256]={};formattedVolume(p,display);
    const auto reading=mixer_volume_display::read(display);
    bool accepted=_finite(after)&&(undo?after==latestChange.before:mixer_volume_display::matches(reading,targetDb));
    if(!accepted)slot<Set>(p,29)(p,before,true);
    float finalValue=slot<Get>(p,28)(p);slot<Edit>(p,15)(p,false);p->release();
    fprintf(journal,"{\"request\":%llu,\"phase\":\"complete\",\"accepted\":%s,\"after_raw\":%.9g,\"final_raw\":%.9g}\n",requestId,accepted?"true":"false",(double)after,(double)finalValue);fclose(journal);
    if(!accepted){controlError(f,finalValue==before?"display_verification_failed_rolled_back":"display_verification_and_rollback_failed");return;}
    if(undo)latestChange.valid=false;else latestChange={serial,before,after,true};
    fprintf(f,"\"ok\":true,\"track_id\":\"%llx-%u\",\"before_raw\":%.9g,\"after_raw\":%.9g,\"undo_kind\":\"tool_compensating_restore\",\"cubase_history_undo_verified\":false",epoch,serial,(double)before,(double)after);
    if(!undo)fprintf(f,",\"requested_db\":%.17g,\"readback_db\":%.17g,\"display_step_db\":%.17g",targetDb,reading.db,reading.step);
    fputc('}',f);
}
