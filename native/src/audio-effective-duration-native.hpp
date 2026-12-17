#pragma once
#include "audio-effective-duration-core.hpp"
#include "audio-effective-duration-pins.hpp"
static audio_effective_duration::Result readAudioEffectiveDurationDescriptor(uintptr_t context,uintptr_t primary,uintptr_t source,const unsigned char*h,bool durationProfileChecked=false){
 audio_effective_duration::Result fail;if(!durationProfileChecked&&!audioEffectiveDurationBinary(h)){fail.error="Audio_formal_duration_binary_profile_mismatch";return fail;}
 auto read=[](uintptr_t p,void*out,size_t n){return nativeWindowContextRead(p,out,n);};
 auto rate=[&](uintptr_t object,uintptr_t fn,float&out){if(!midiCensusCallable(midiCensusImage(),(BridgeUnknown*)object,68,nullptr))return false;uintptr_t vt=0,actual=0;if(!nativeWindowContextRead(object,&vt,8)||!nativeWindowContextRead(vt+0x220,&actual,8)||actual!=fn)return false;using F=float(*)(void*);out=((F)fn)((void*)object);return true;};
 auto query=[&](uintptr_t object,uintptr_t fn,uintptr_t&out){uintptr_t vt=0,get=0,ratefn=0,live=0;if(!nativeWindowContextRead(primary+0x48,&live,8)||live!=object||!nativeWindowContextRead(object,&vt,8)||vt!=(uintptr_t)h+0x5f97c08||!nativeWindowContextRead(vt+0x100,&get,8)||get!=fn||fn!=(uintptr_t)h+0x1e36820||!nativeWindowContextRead(vt+0x220,&ratefn,8)||ratefn!=(uintptr_t)h+0x1e3d280||!midiCensusCallable(midiCensusImage(),(BridgeUnknown*)object,32,nullptr))return false;using Get=void*(*)(void*);out=(uintptr_t)((Get)fn)((void*)object);return out!=0;};
 return audio_effective_duration::acquire(read,rate,query,context,primary,source,(uintptr_t)h,timeSnapshotCandidateImageSize(h));
}
