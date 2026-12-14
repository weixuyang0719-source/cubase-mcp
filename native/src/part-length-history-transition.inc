#pragma once
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
// Project history only. MixConsole filtered wrappers are a different domain.
static bool partLengthHistoryTransitionBinary(void*history){
 auto image=(uintptr_t)GetModuleHandleW(nullptr);void*vt=nullptr;
 if(!nativePointerAt(history,0,&vt)||(uintptr_t)vt!=image+0x6649e50)return false;
 const uintptr_t expected[]={0x4a77820,0x4a77940,0x4a77a50,0x4a77a70};
 for(unsigned i=0;i<4;++i){void*fn=nullptr;if(!nativePointerAt(vt,(i+5)*8,&fn)||(uintptr_t)fn!=image+expected[i])return false;}
 return true;
}
static bool partLengthHistoryEntryState(void*entry,int expected){
 if(!supportedHistoryEntry(entry))return false;
 auto address=(unsigned char*)entry+0x40;int state=0;
 if(!readableNative(address,sizeof(state)))return false;memcpy(bridgeTrivialBytes(&state),address,sizeof(state));return state==expected;
}
static BridgeUnknown*partLengthRetainHistoryEntry(void*entry){
 if(!supportedHistoryEntry(entry))return nullptr;
 auto image=(uintptr_t)GetModuleHandleW(nullptr);void*vt=nullptr,*add=nullptr,*release=nullptr;
 if(!nativePointerAt(entry,0,&vt)||!nativePointerAt(vt,8,&add)||!nativePointerAt(vt,16,&release)||
    (uintptr_t)add!=image+0x39c19a0||(uintptr_t)release!=image+0x39c19c0)return nullptr;
 auto result=(BridgeUnknown*)entry;result->addRef();return result;
}
#ifndef PART_LENGTH_HISTORY_BINARY
#define PART_LENGTH_HISTORY_BINARY partLengthHistoryTransitionBinary
#endif
#ifndef PART_LENGTH_ENTRY_STATE
#define PART_LENGTH_ENTRY_STATE partLengthHistoryEntryState
#endif
#ifndef PART_LENGTH_RETAIN_HISTORY
#define PART_LENGTH_RETAIN_HISTORY partLengthRetainHistoryEntry
#endif
#ifndef PART_LENGTH_RELEASE_HISTORY
#define PART_LENGTH_RELEASE_HISTORY(entry) (entry)->release()
#endif
