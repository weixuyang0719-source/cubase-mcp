#include "../automation1530-profile.hpp"
// Standard VST3 query plus pinned Cubase controller-access interface.
// Include after BridgeUnknown, UID, slot, emitUtf8. Call on the host UI thread.
// Caller holds the node's owner. QI success is owned and released exactly once.
#include <cstddef>
#include <cmath>
struct ControllerParameterInfo {
    uint32_t id;
    char16_t title[128], shortTitle[128], units[128];
    int32_t stepCount;
    double defaultNormalizedValue;
    int32_t unitId, flags;
};
static_assert(sizeof(ControllerParameterInfo)==792,"VST3 ParameterInfo layout");
static_assert(offsetof(ControllerParameterInfo,defaultNormalizedValue)==776,"VST3 alignment");
static void controllerText(FILE* f,const char16_t* text){
    // Emit bounded UTF-16 code units as JSON escapes; preserves surrogate pairs.
    fputc('"',f);for(int i=0;i<128&&text[i];++i)fprintf(f,"\\u%04x",(unsigned)text[i]);fputc('"',f);
}
static void controllerNumber(FILE* f,double v){if(std::isfinite(v))fprintf(f,"%.17g",v);else fputs("null",f);}
static const UID controllerIID={0xe3,0xbb,0xd7,0xdc,0x42,0x77,0x8d,0x44,0xa8,0x74,0xaa,0xcc,0x97,0x9c,0x75,0x9e};
static const UID controllerAccessIID={0xbd,0xc1,0x42,0x07,0xb4,0xa6,0xfa,0x4f,0xab,0x83,0x8e,0xd1,0x20,0xa7,0xd8,0x95};
static BridgeUnknown* acquiredPluginController(BridgeUnknown* node,Result* qr,Result* ar,const char** source){
    *qr=-1;*ar=-1;*source="unavailable";if(!node)return nullptr;
    BridgeUnknown* ctrl=nullptr;*qr=node->query(controllerIID,reinterpret_cast<void**>(&ctrl));
    if(*qr==OK&&ctrl){*source="standard_query";return ctrl;}
    // Failed QI is not an owned result, even if a nonconforming implementer writes a pointer.
    ctrl=nullptr;BridgeUnknown* access=nullptr;
    *ar=node->query(controllerAccessIID,reinterpret_cast<void**>(&access));
    if(*ar!=OK||!access)return nullptr;
#ifndef CUBASE_BRIDGE_TEST
    // Caller must already have applied the complete host hash gate.
    // Known access vtables share this exact no-side-effect getter implementation.
    if((*reinterpret_cast<void***>(access))[3]!=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+automation1530::controllerGetter){
        *source="unsupported_access_getter";access->release();return nullptr;
    }
#endif
    using Get=BridgeUnknown*(*)(void*);
    BridgeUnknown* borrowed=slot<Get>(access,3)(access);
    // Native getter returns wrapper+28 without addRef. Keep access owned while
    // converting the borrowed controller to an independently owned standard QI.
    if(borrowed)*qr=borrowed->query(controllerIID,reinterpret_cast<void**>(&ctrl));
    access->release();
    if(borrowed&&*qr==OK&&ctrl){*source="cubase_controller_access";return ctrl;}
    *source=borrowed?"controller_query_rejected":"controller_not_loaded";return nullptr;
}
static void pluginControllerReadonly(FILE* f,BridgeUnknown* node,int32_t offset=0,int32_t limit=128){
    if(offset<0||limit<1||limit>256){fputs("{\"ok\":false,\"error\":\"invalid_page\"}",f);return;}
    Result qr=-1,ar=-1;const char* source=nullptr;
    BridgeUnknown* ctrl=acquiredPluginController(node,&qr,&ar,&source);
    bool available=ctrl!=nullptr;
    fprintf(f,"{\"controller_available\":%s,\"query_result\":%d,\"access_query_result\":%d,\"controller_source\":\"%s\"",available?"true":"false",qr,ar,source);
    if(!available){fputs(",\"ok\":true,\"parameters\":[]}",f);return;}
    using Count=int32_t(*)(void*);using Info=Result(*)(void*,int32_t,ControllerParameterInfo*);using Value=double(*)(void*,uint32_t);
    int32_t count=slot<Count>(ctrl,8)(ctrl);
    fprintf(f,",\"reported_parameter_count\":%d",count);
    if(count<0||count>65536){ctrl->release();fputs(",\"ok\":false,\"error\":\"parameter_count_out_of_bounds\"}",f);return;}
    int32_t end=offset>=count?offset:(count-offset<limit?count:offset+limit);
    fputs(",\"ok\":true,\"parameters\":[",f);
    for(int32_t i=offset;i<end;++i){
        if(i!=offset)fputc(',',f);ControllerParameterInfo pi={};Result ir=slot<Info>(ctrl,9)(ctrl,i,&pi);
        fprintf(f,"{\"index\":%d,\"info_result\":%d",i,ir);
        if(ir==OK){
            fprintf(f,",\"parameter_id\":%u,\"title\":",pi.id);controllerText(f,pi.title);
            fputs(",\"short_title\":",f);controllerText(f,pi.shortTitle);fputs(",\"units\":",f);controllerText(f,pi.units);
            fprintf(f,",\"step_count\":%d,\"unit_id\":%d,\"flags\":%d,\"default_normalized\":",pi.stepCount,pi.unitId,pi.flags);
            controllerNumber(f,pi.defaultNormalizedValue);double normalized=slot<Value>(ctrl,14)(ctrl,pi.id);
            fputs(",\"normalized_value\":",f);controllerNumber(f,normalized);
            // Standard IEditController methods; this does not qualify Cubase lane storage units.
            char16_t display[128]={};Result formatted=-1;double plain=NAN;
            if(std::isfinite(normalized)&&normalized>=0&&normalized<=1){
                using Format=Result(*)(void*,uint32_t,double,char16_t*);
                using Plain=double(*)(void*,uint32_t,double);
                formatted=slot<Format>(ctrl,10)(ctrl,pi.id,normalized,display);
                plain=slot<Plain>(ctrl,12)(ctrl,pi.id,normalized);
            }
            fprintf(f,",\"display_result\":%d,\"display_value\":",formatted);
            if(formatted==OK)controllerText(f,display);else fputs("null",f);
            fputs(",\"plain_value\":",f);controllerNumber(f,plain);
            fputs(",\"plain_value_source\":\"IEditController.normalizedParamToPlain\",\"automation_storage_equivalence_verified\":false",f);
        }fputc('}',f);
    }
    fprintf(f,"],\"has_more\":%s}",end<count?"true":"false");ctrl->release();
}
