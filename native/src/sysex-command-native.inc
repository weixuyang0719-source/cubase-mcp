#pragma once
static bool sysexCommandBinary(const unsigned char*h){
 {static constexpr const auto& b = ::compat_pins::tokens.k1252;if(!readableNative(h+0x1b79900,sizeof(b))|| compat_pins::compare(h+0x1b79900,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1253;if(!readableNative(h+0x316abc0,sizeof(b))|| compat_pins::compare(h+0x316abc0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1254;if(!readableNative(h+0x1b75ee0,sizeof(b))|| compat_pins::compare(h+0x1b75ee0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1255;if(!readableNative(h+0x1b75e90,sizeof(b))|| compat_pins::compare(h+0x1b75e90,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k631;if(!readableNative(h+0x1a36260,sizeof(b))|| compat_pins::compare(h+0x1a36260,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k23;if(!readableNative(h+0x1b72c50,sizeof(b))|| compat_pins::compare(h+0x1b72c50,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k954;if(!readableNative(h+0x1bb5e20,sizeof(b))|| compat_pins::compare(h+0x1bb5e20,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1256;if(!readableNative(h+0x1bb5e30,sizeof(b))|| compat_pins::compare(h+0x1bb5e30,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k1257;if(!readableNative(h+0x3183740,sizeof(b))|| compat_pins::compare(h+0x3183740,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k234;if(!readableNative(h+0x1bbcf50,sizeof(b))|| compat_pins::compare(h+0x1bbcf50,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k239;if(!readableNative(h+0x1bb5ea0,sizeof(b))|| compat_pins::compare(h+0x1bb5ea0,b,sizeof(b)))return false;}
 {static constexpr const auto& b = ::compat_pins::tokens.k240;if(!readableNative(h+0x1cf1ec0,sizeof(b))|| compat_pins::compare(h+0x1cf1ec0,b,sizeof(b)))return false;}
 void*v=nullptr;return sysexNativeFactoryBinary(h)&&nativePointerAt((void*)(h+0x5ef0440),25*8,&v)&&v==h+0x1b75ee0&&nativePointerAt((void*)(h+0x5ef0440),26*8,&v)&&v==h+0x1a36260;
}
// Only a freshly native-factory-owned detached command receives its original
// parameter fields. Stored event/chunk bytes are never directly mutated here.
static bool stageMidiSysexPayload(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h,const std::vector<unsigned char>&message,const char**error){
 auto fail=[&](const char*e){*error=e;return false;};if(!event||!context||!edit||message.size()<2||message.size()>512||message.front()!=0xf0||message.back()!=0xf7)return fail("bounded_complete_SysEx_message_required");
 auto before=sysexNativeCapture((uintptr_t)event,h);if(!before.available||!before.framed||!sysexCommandBinary(h)||!midiNoteTimeBinary(h)||!midiEventValueContext(context,h)||!midiNoteTimeEditModeZero(edit,h))return fail("exact_stored_SysEx_original_command_mode0_context_required");
 unsigned char uid[16];memcpy(uid,h+0x7794438,16);BridgeUnknown*ep=nullptr,*cp=nullptr;
 auto release=[&](){if(cp)cp->release();if(ep)ep->release();};if(edit->query(uid,(void**)&ep)!=OK||context->query(uid,(void**)&cp)!=OK||!ep||!cp){release();return fail("SysEx_aggregate_context_primary_QI_failed");}
 void*ev=nullptr,*cv=nullptr,*owner=nullptr,*getter=nullptr;int mode=-1;bool exact=(uintptr_t)ep+0x10==(uintptr_t)edit&&nativePointerAt(ep,0,&ev)&&ev==h+0x61d3b68&&nativePointerAt(cp,0,&cv)&&cv==h+0x61d4d78&&nativePointerAt(cv,26*8,&getter)&&getter==h+0x1b72c50&&nativePointerAt(cp,0x30,&owner)&&owner&&readableNative((char*)ep+0x20,4);if(exact)memcpy(&mode,(char*)ep+0x20,4);if(!exact||mode!=0){release();return fail("SysEx_exact_original_context_owner_and_aggregate_required");}
 using Factory=BridgeUnknown*(*)();using Payload=bool(*)(void*,const unsigned char*,int);using Enqueue=void(*)(void*,void*);
 auto*detached=((Factory)(h+0x1bbcf50))();if(!detached){release();return fail("SysEx_detached_payload_factory_failed");}
 auto d=sysexNativeCapture((uintptr_t)detached+0x20,h);if(!d.available){release();return fail("SysEx_factory_profile_contradiction_preserved_unknown");}
 void*data=(char*)detached+0x98,*vt=nullptr,*setter=nullptr;if(!nativePointerAt(data,0,&vt)||vt!=h+0x5f3e160||!nativePointerAt(vt,4*8,&setter)||setter!=h+0x1bb5ea0||!((Payload)setter)(data,message.data(),(int)message.size())){detached->release();release();return fail("SysEx_detached_positive_length_payload_init_failed");}
 d=sysexNativeCapture((uintptr_t)detached+0x20,h);if(!d.available||d.bytes!=message){detached->release();release();return fail("SysEx_detached_message_exact_readback_failed");}
 auto*command=((Factory)(h+0x1b79900))();if(!command){detached->release();release();return fail("SysEx_original_command_factory_failed");}
 if(!nativePointerAt(command,0,&vt)||vt!=h+0x5ef0440||!readableNative((char*)command+0x28,24)){detached->release();release();return fail("SysEx_command_factory_profile_contradiction_preserved_unknown");}
 // Original callsite26da2bc: event main / context slot26 owner / owned new chunk.
 // Ref transfer: detached owns1; AddRef2 -> command owns1; release detached leaves1.
 // Native execute retains old, setter releases old/addrefs new, releases cmd new,
 // then stores old in command38. Same swap is the native inverse; destructor
 // releases whichever chunk remains in command38, including precommit abort.
 auto*chunk=(BridgeUnknown*)d.chunk;chunk->addRef();void*parameters[3]={(void*)((uintptr_t)event-0x20),owner,chunk};memcpy((char*)command+0x28,parameters,sizeof(parameters));detached->release();
 ((Enqueue)(h+0x3183740))(ep,command);release();*error=nullptr;return true;
}
