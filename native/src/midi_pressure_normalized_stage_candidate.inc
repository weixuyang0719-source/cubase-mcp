#pragma once
#include "pressure_actual_bytes.inc"
// Include after the verified PB normalized-command stage and midiExpectedEncodedValue.
static bool stageMidiChannelPressure7(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*host,int raw,const char**error){
 auto refuse=[&](const char*e){if(error)*error=e;return false;};if(!event||!context||!edit||raw<0||raw>127)return refuse("stored_channel_pressure_context_edit_and_uint14_required");
 MidiFamilyReadFields fields;if(!midiFamilyReadCandidate(event,host,fields)||fields.statusBase!=0xd0)return refuse("channel_pressure_requires_verified_stored_family");
 if(!midiPitchBendCommandBinary(host)||!midiNoteTimeBinary(host)||!readableNative(host+0x1bb4930,sizeof(pressureGetBytes))|| compat_pins::compare(host+0x1bb4930,pressureGetBytes,sizeof(pressureGetBytes))||!readableNative(host+0x1bb4970,sizeof(pressureSetBytes))|| compat_pins::compare(host+0x1bb4970,pressureSetBytes,sizeof(pressureSetBytes)))return refuse("unsupported_channel_pressure_double_command_binary");
 if(!midiNoteTimeEditModeZero(edit,host)||!midiEventValueContext(context,host))return refuse("channel_pressure_requires_mode0_mcontext");
 auto*main=(unsigned char*)((uintptr_t)event-0x20);void*pv=nullptr,*inner=nullptr,*get=nullptr,*set=nullptr,*back=nullptr;
 if(!nativePointerAt(main,0x48,&pv)||pv!=host+0x5f3ca30||!nativePointerAt(pv,8,&get)||get!=host+0x1bb4930||!nativePointerAt(pv,16,&set)||set!=host+0x1bb4970||!nativePointerAt(main,0x78,&inner)||inner!=host+0x5f3b2e8||!nativePointerAt(main,0x88,&back)||back!=main)return refuse("channel_pressure_property_interface_identity_failed");
 void*pred=nullptr,*iget=nullptr,*iset=nullptr;if(!nativePointerAt(inner,0,&pred)||pred!=host+0x1bbd780||!nativePointerAt(inner,8,&iget)||iget!=host+0x1bbd460||!nativePointerAt(inner,16,&iset)||iset!=host+0x1bbf650)return refuse("channel_pressure_property_slots_identity_failed");
 unsigned char uid[16];memcpy(uid,host+0x7794438,16);BridgeUnknown*ep=nullptr,*cp=nullptr;auto er=edit->query(uid,(void**)&ep);auto cr=context->query(uid,(void**)&cp);auto release=[&](){if(cp)cp->release();if(ep)ep->release();};
 if(er!=OK||cr!=OK||!ep||!cp){release();return refuse("channel_pressure_primary_context_query_failed");}
 void*ev=nullptr,*cv=nullptr,*owner=nullptr;int mode=-1;bool valid=(uintptr_t)ep+0x10==(uintptr_t)edit&&nativePointerAt(ep,0,&ev)&&ev==host+0x61d3b68&&nativePointerAt(cp,0,&cv)&&cv==host+0x61d4d78&&readableNative((char*)ep+0x20,4)&&nativePointerAt(cp,0x30,&owner)&&owner;
 if(valid)memcpy(&mode,(char*)ep+0x20,4);if(!valid||mode!=0){release();return refuse("channel_pressure_primary_owner_or_mode_identity_failed");}
 using Allocate=void*(*)(size_t);using Construct=void*(*)(void*,void*,void*,int,double);using Enqueue=void(*)(void*,void*);
 void*memory=((Allocate)(host+0x4ccb324))(0x48);if(!memory){release();return refuse("channel_pressure_command_allocation_failed");}
 void*command=((Construct)(host+0x197a7c0))(memory,main,owner,4,midiExpectedEncodedValue(raw));((Enqueue)(host+0x3183740))(ep,command);release();if(error)*error=nullptr;return true;
}

