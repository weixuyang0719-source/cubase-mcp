#include "bridge-collection-ceiling.hpp"
// Evidence: EuCon 24e50 and live-command-service.json. Host-thread only.
static const UID commandServiceID={0x61,0x3f,0x2f,0x76,0xd1,0x11,0x15,0x41,0x92,0xf9,0x7a,0xc6,0xf2,0x39,0x46,0x0f};
static const UID projectContextID={0x13,0x28,0x7c,0x3d,0xbf,0x8a,0xae,0x4a,0xa2,0x3a,0x11,0xbf,0x37,0x21,0x4c,0x36};
static const UID nativeNoteID={0xb8,0xf1,0x8c,0x83,0x00,0x18,0x43,0x44,0x8c,0xa7,0x96,0xb5,0x3b,0x9e,0x12,0x38};
static void inspectProjectPresence(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);using Current=BridgeUnknown*(*)(void*);
    BridgeUnknown* context=nullptr;Result r=slot<Lookup>(liveBroker,3)(liveBroker,projectContextID,reinterpret_cast<void**>(&context));
    if(r!=OK||!context){if(context)context->release();controlError(f,"project_context_unavailable");return;}
    BridgeUnknown* project=slot<Current>(context,5)(context);
    // Original DAWproject importer retains this borrowed result while using it.
    if(project)project->addRef();
    fprintf(f,"\"ok\":true,\"project_present\":%s,\"read_only\":true}",project?"true":"false");
    if(project)project->release();context->release();
}
static void probeDetachedNote(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Set=Result(*)(void*,void*,int32_t,void*);using Get=int32_t(*)(void*,void*);
    BridgeUnknown* note=nullptr;Result r=slot<Lookup>(liveBroker,3)(liveBroker,nativeNoteID,reinterpret_cast<void**>(&note));
    if(r!=OK||!note){if(note)note->release();controlError(f,"native_note_factory_unavailable");return;}
    // Host factory 1bbb310 allocates a NEW object. Null edit/context uses local fields.
    // No current project, clip, transaction or insertion interface is requested here.
    Result pitchResult=slot<Set>(note,7)(note,nullptr,60,nullptr);
    Result velocityResult=slot<Set>(note,9)(note,nullptr,100,nullptr);
    int32_t pitch=slot<Get>(note,6)(note,nullptr),velocity=slot<Get>(note,8)(note,nullptr);
    note->release();
    bool ok=pitchResult==OK&&velocityResult==OK&&pitch==60&&velocity==100;
    fprintf(f,"\"ok\":%s,\"scope\":\"detached_native_note\",\"project_insertion_attempted\":false,\"pitch\":%d,\"velocity\":%d,\"pitch_result\":%d,\"velocity_result\":%d}",ok?"true":"false",pitch,velocity,pitchResult,velocityResult);
}
static void listNativeCommands(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    BridgeUnknown* service=nullptr;
    Result result=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(result!=OK||!service){if(service)service->release();controlError(f,"command_service_unavailable");return;}
    using Count=int32_t(*)(void*);using MemberCount=int32_t(*)(void*,int32_t);
    using Category=Result(*)(void*,int32_t,const char**);
    using Command=Result(*)(void*,int32_t,int32_t,const char**);
    int32_t count=slot<Count>(service,9)(service);
    if(count<0||count>512){service->release();controlError(f,"command_category_count_out_of_bounds");return;}
    fputs("\"ok\":true,\"execution_verified\":false,\"identifier_encoding\":\"byte_escape_u00xx\",\"categories\":[",f);
    int total=0;bool truncated=false,errors=false;
    for(int32_t i=0;i<count;++i){
        if(i)fputc(',',f);const char* name=nullptr;
        Result r=slot<Category>(service,10)(service,i,&name);
        int32_t n=slot<MemberCount>(service,13)(service,i);
        fprintf(f,"{\"index\":%d,\"name\":",i);jsonString(f,r==OK?name:nullptr);
        fprintf(f,",\"reported_count\":%d,\"commands\":[",n);
        if(r!=OK||!name||n<0||n>10000){errors=true;fputs("],\"error\":\"invalid_category_or_count\"}",f);continue;}
        int emitted=0;
        for(int32_t j=0;j<n&&total<16384;++j){
            const char* command=nullptr;r=slot<Command>(service,14)(service,i,j,&command);
            if(emitted++)fputc(',',f);
            if(r!=OK||!command){fputs("null",f);errors=true;}else jsonString(f,command);
            ++total;
        }
        bool cut=emitted<n;truncated=truncated||cut;
        fprintf(f,"],\"truncated\":%s}",cut?"true":"false");
    }
    fprintf(f,"],\"entry_count\":%d,\"truncated\":%s,\"partial_errors\":%s}",total,truncated?"true":"false",errors?"true":"false");
    service->release();
}
static void inspectMixerParameters(FILE* f,void* channels){
    // Only established parameter lookup and universal formatted-string access.
    static const char* keys[]={"volume","mute","solo","pan","inputGain","recordEnable","readEnable","writeEnable"};
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    fputs("\"ok\":true,\"read_only\":true,\"channels\":[",f);
    for(int i=0;i<n;++i){if(i)fputc(',',f);void* node=slot<Child>(channels,11)(channels,i);
        if(!node){fputs("null",f);continue;}
        char name[1024]={};channelName(node,name,1024);
        fputs("{\"kind\":",f);jsonString(f,slot<Name>(node,3)(node));fputs(",\"name\":",f);emitUtf8(f,name);fputs(",\"parameters\":[",f);
        for(int j=0;j<8;++j){if(j)fputc(',',f);fputs("{\"key\":",f);jsonString(f,keys[j]);
            BridgeUnknown* p=parameter(node,keys[j]);fprintf(f,",\"available\":%s",p?"true":"false");
            if(p){wchar_t display[256]={};formattedVolume(p,display);p->release();char utf8[1024]={};WideCharToMultiByte(CP_UTF8,0,display,-1,utf8,1024,nullptr,nullptr);fputs(",\"display\":",f);emitUtf8(f,utf8);}
            fputc('}',f);
        }fputs("]}",f);
    }fputs("]}",f);
}
