#pragma once
#include "strip-host-notification-policy.hpp"
// Official VST3 host/remote editing of explicitly documented non-automatable Live toggles.
namespace strip_live_manual {
static bool text(const char16_t*s,const char16_t*w){for(size_t i=0;i<128;++i){if(s[i]!=w[i])return false;if(!w[i])return true;}return false;}
static bool profile(const NativePluginUID&cid,const ControllerParameterInfo&i){
 static const unsigned char standard[16]={0x97,0xb5,0x22,0xe0,0x63,0x21,0x3c,0x46,0xba,0x20,0x36,0x70,0x8d,0x5a,0xf5,0xa5};
 static const unsigned char deesser[16]={0x53,0xf4,0x4d,0x46,0x16,0x9c,0x03,0x4c,0x86,0x99,0x00,0xdf,0x86,0xbd,0x88,0x7f};
 return i.flags==0&&i.stepCount==1&&i.unitId==0&&(i.defaultNormalizedValue==0||i.defaultNormalizedValue==1)&&text(i.title,u"Live")&&text(i.units,u"On/Off")&&((i.id==8&&! compat_pins::compare(cid.bytes,standard,16))||(i.id==48&&! compat_pins::compare(cid.bytes,deesser,16)));
}
static bool endpoints(void*ctrl,uint32_t id){for(int n=0;n<=1;++n){double plain=slot<double(*)(void*,uint32_t,double)>(ctrl,12)(ctrl,id,double(n));double normalized=slot<double(*)(void*,uint32_t,double)>(ctrl,13)(ctrl,id,double(n));if(plain!=double(n)||normalized!=double(n))return false;}return true;}
// Windows COM-compatible SDK FUID C1271208-70594098-B9DD34B3-6BB0195E.
static const UID hostEditingIID={0x08,0x12,0x27,0xc1,0x59,0x70,0x98,0x40,0xb9,0xdd,0x34,0xb3,0x6b,0xb0,0x19,0x5e};
struct Observation{uint32_t id=0;Result query=-1,begin=-1,end=-1;bool available=false,beginAttempted=false,endAttempted=false;};
static StripStandardEditResult gesture(BridgeUnknown*ctrl,BridgeUnknown*handler,uint32_t id,double value,Observation&o){
 o.id=id;BridgeUnknown*remote=nullptr;o.query=ctrl->query(hostEditingIID,(void**)&remote);o.available=o.query==OK&&remote;
 if(!o.available&&remote){remote->release();remote=nullptr;}
 if(o.available){o.beginAttempted=true;o.begin=slot<Result(*)(void*,uint32_t)>(remote,3)(remote,id);if(!strip_host_notification::nonFatal(o.begin)){remote->release();StripStandardEditResult r;r.error="Live_beginEditFromHost_failed_no_parameter_write";return r;}}
 // SDK host notifications bracket the gesture even when their result is S_FALSE.
 // This never qualifies parameter acceptance; existing handler/set/readback checks remain.
 // Existing formal handler transfer is retained. No automation-record permission is inferred.
 auto result=STRIP_RECEIPT_STANDARD_GESTURE(ctrl,handler,id,value);
 if(remote){o.endAttempted=true;o.end=slot<Result(*)(void*,uint32_t)>(remote,4)(remote,id);remote->release();if(!strip_host_notification::nonFatal(o.end)&&!result.error)result.error="Live_endEditFromHost_failed";}
 return result;
}
}
