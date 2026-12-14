#pragma once
#include <functional>
#include "instrument-audio-return-core.hpp"
namespace instrument_audio_return {
struct NativeOps {uintptr_t image=0;std::function<bool()>current;
 std::vector<BridgeUnknown*>identityLeases;
 ~NativeOps(){for(auto*p:identityLeases)p->release();}
 uintptr_t canonicalIdentity(uintptr_t object){auto*p=pluginStandardIdentity((BridgeUnknown*)object);if(!p)return 0;identityLeases.push_back(p);return (uintptr_t)p;}
 bool currentOwner(){return current&&current();}
 bool isType(uintptr_t object,Role role){uintptr_t vt=0,fn=0;if(!nativeWindowContextRead(object,&vt,8)||vt<image||vt-image>=0x8000000||!nativeWindowContextRead(vt+0x10,&fn,8)||fn<image||fn-image>=0x5000000)return false;const char*name=(const char*)(image+(role==Role::Operator?0x6017288:role==Role::ProcessUnit?0x6085350:0x5f7e208));return ((bool(*)(void*,const char*,bool))fn)((void*)object,name,true);}
};
// Caller retains the existing Mixer service/root; this uses the established
// Channels node ABI, not guessed bus names, class IDs, serials or array labels.
static bool mixerDirectory(void*channels,std::vector<uintptr_t>&out){out.clear();if(!channels)return false;using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);int n=slot<Count>(channels,10)(channels);if(n<0||n>512)return false;for(int k=0;k<n;++k){auto node=(uintptr_t)slot<Child>(channels,11)(channels,k);if(!node||std::find(out.begin(),out.end(),node)!=out.end())return false;out.push_back(node);}return slot<Count>(channels,10)(channels)==n;}
}
