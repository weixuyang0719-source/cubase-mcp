#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
using TimeSnapshotRead=bool(*)(void*,uintptr_t,void*,size_t);
struct TimeRawDescriptor {uint32_t kind=0,reserved=0;uint64_t payload8=0,payload16=0;};
static_assert(sizeof(TimeRawDescriptor)==24);
struct TimeProviderSnapshot {bool available=false,providerAbsent=false;uintptr_t primary=0,provider=0,providerVtable=0;TimeRawDescriptor descriptor58,origin70;uintptr_t methods[4]={};bool methodInImage[4]={};const char*error="not_read";};
// Primitive never calls QI/native slot; wrapper validates fresh retained QI role first.
// Offsets follow actual native converter call sites. Raw descriptors remain raw for type0/17.
static TimeProviderSnapshot readActualTimeSnapshot(void*rc,TimeSnapshotRead rd,uintptr_t primary,uintptr_t host,size_t imageSize){
 TimeProviderSnapshot s;s.primary=primary;
 if(!rd||!primary||!host||primary>UINTPTR_MAX-0xe0||imageSize>UINTPTR_MAX-host||imageSize<=0x60f2670){s.error="invalid_snapshot_address";return s;}
 uintptr_t vt=0;if(!rd(rc,primary,&vt,sizeof(vt))||vt!=host+0x61d4d78){s.error="wrong_context_primary_role";return s;}
 uintptr_t ownerGetter=0;if(!rd(rc,vt+0xd0,&ownerGetter,sizeof(ownerGetter))||ownerGetter!=host+0x1b72c50){s.error="wrong_context_owner_profile";return s;}
 if(!rd(rc,primary+0x58,&s.descriptor58,sizeof(s.descriptor58))||!rd(rc,primary+0x70,&s.origin70,sizeof(s.origin70))||!rd(rc,primary+0xd8,&s.provider,sizeof(s.provider))){s.error="context_fields_unreadable";return s;}
 if(!s.provider){s.available=true;s.providerAbsent=true;s.error=nullptr;return s;}
 if(s.provider>UINTPTR_MAX-sizeof(uintptr_t)||!rd(rc,s.provider,&s.providerVtable,sizeof(s.providerVtable))||!s.providerVtable||s.providerVtable>UINTPTR_MAX-0x38){s.error="provider_identity_unreadable";return s;}
 for(int i=0;i<4;++i){if(!rd(rc,s.providerVtable+0x18+i*8,&s.methods[i],8)){s.error="provider_method_table_unreadable";return s;}s.methodInImage[i]=s.methods[i]>=host&&s.methods[i]-host<imageSize;}
 s.available=true;s.error=nullptr;return s;
}