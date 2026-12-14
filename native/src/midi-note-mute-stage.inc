#pragma once
// Cubase15 exact Note profile. Formal getter and original MMuteCommand staging;
// no raw event flag writes and no direct primary setter invocation.
static bool midiNoteMuteProfile(void*event,const unsigned char*h){
 void*vt=nullptr,*fn=nullptr;if(!event||!h||!midiNoteTimeBinary(h)||!nativePointerAt(event,0,&vt)||vt!=h+0x5f3bcc8)return false;
 if(!nativePointerAt(vt,14*8,&fn)||fn!=h+0x19d2560||!nativePointerAt(vt,15*8,&fn)||fn!=h+0x31a8850)return false;
 void*primary=(char*)event-0x20;if(!nativePointerAt(primary,0,&vt)||vt!=h+0x5f3b8f8||!nativePointerAt(vt,0x158,&fn)||fn!=h+0x1ba91e0)return false;
 static constexpr const auto& getter = ::compat_pins::tokens.k384;
 return readableNative(h+0x31a5c10,sizeof(getter))&&! compat_pins::compare(h+0x31a5c10,getter,sizeof(getter));
}
static bool readMidiNoteMute(BridgeUnknown*event,const unsigned char*h,bool&out){
 if(!midiNoteMuteProfile(event,h))return false;BridgeUnknown*held=nullptr;if(event->query(genericEventID,(void**)&held)!=OK||held!=event){if(held)held->release();return false;}
 using Get=bool(*)(void*);bool a=slot<Get>(held,14)(held),b=slot<Get>(held,14)(held);held->release();if(a!=b)return false;out=a;return true;
}
static bool stageMidiNoteMute(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h,bool desired){
 bool before=false;if(!readMidiNoteMute(event,h,before)||before==desired||!midiNoteTimeEditModeZero(edit,h)||!midiEventValueContext(context,h))return false;
 // The setter's aggregate QI/class branch must succeed, otherwise its native
 // implementation falls back to a naked setter. Pin that branch explicitly.
 unsigned char iid[16];memcpy(iid,h+0x7794438,16);BridgeUnknown*primary=nullptr;if(edit->query(iid,(void**)&primary)!=OK||!primary){if(primary)primary->release();return false;}
 void*vt=nullptr,*pred=nullptr;bool branch=nativePointerAt(primary,0,&vt)&&vt==h+0x61d3b68&&nativePointerAt(vt,7*8,&pred)&&pred==h+0x1936370;
 if(!branch){primary->release();return false;}
 using Pred=bool(*)(void*,const char*,bool);branch=((Pred)pred)(primary,"CmObject",true);primary->release();if(!branch)return false;
 using Set=Result(*)(void*,void*,bool,void*);if(slot<Set>(event,15)(event,context,desired,edit)!=OK)return false;
 bool queued=false;return midiNoteTimeEditModeZero(edit,h)&&readMidiNoteMute(event,h,queued)&&queued==before;
}
