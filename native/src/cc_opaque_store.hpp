#pragma once
#include <cstdint>
#include <cstddef>
struct CcOpaqueStore {bool available=false;uintptr_t embeddedVtable=0,payload=0,payloadVtable=0;const char*error="not_read";};
using CcStoreRead=bool(*)(void*,uintptr_t,void*,size_t);
// Caller proves PE version, concrete MIDI-family identity and fresh Part lifetime; no host methods.
// Original constructors and QI expose the same curve-store contract at primary+0x98.
static uintptr_t midiFamilyCurveEmbeddedRva(uintptr_t mainRva){switch(mainRva){case 0x5f3d078:return 0x5f3d5e0;case 0x5f3d638:return 0x5f3dba0;case 0x5f3c4f8:return 0x5f3ca60;case 0x5f3bf38:return 0x5f3c4a0;case 0x5f3cab8:return 0x5f3d020;default:return 0;}}
// opaque fields only: no assertion that embedded store is curve or that payload type is known.
static CcOpaqueStore ccReadOpaqueStore(void*readerContext,CcStoreRead read,uintptr_t primary,uintptr_t imageBase){
 CcOpaqueStore o;if(!read||!primary||!imageBase||primary>UINTPTR_MAX-0xa8||imageBase>UINTPTR_MAX-0x5f3dba0){o.error="invalid_address";return o;}
 uintptr_t vt=0;if(!read(readerContext,primary,&vt,sizeof(vt))||vt<imageBase||!midiFamilyCurveEmbeddedRva(vt-imageBase)){o.error="concrete_cc_identity_mismatch";return o;}
 if(!read(readerContext,primary+0x98,&o.embeddedVtable,sizeof(uintptr_t))||o.embeddedVtable!=imageBase+midiFamilyCurveEmbeddedRva(vt-imageBase)){o.error="embedded_identity_mismatch";return o;}
 if(!read(readerContext,primary+0xa0,&o.payload,sizeof(uintptr_t))){o.error="embedded_payload_unreadable";return o;}
 if(o.payload&&!read(readerContext,o.payload,&o.payloadVtable,sizeof(uintptr_t))){o.error="payload_identity_unreadable";return o;}
 o.available=true;o.error=nullptr;return o;
}