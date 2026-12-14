#include "midi_event_channel_binary.inc"
struct MidiEventChannelFields{uintptr_t eventId=0;int channel=-1,releaseVelocity=-1;double releaseNormalized=0;bool note=false;};
// One synchronous complete read only; no static or cross-request cache.
struct MidiEventChannelReadProfile {
 const unsigned char*host=nullptr;bool checked=false,available=false;
 bool qualify(const unsigned char*h){if(!checked){host=h;available=h&&midiEventChannelBinary(h);checked=true;}return h==host&&available;}
 // R71 (build 49): the end-of-snapshot re-check bypasses the per-stretch memo (a real code-byte re-read).
 bool revalidate()const{return !checked||(available&&midiEventChannelBinaryUncached(host));}
};
static bool midiEventChannelFieldsQualified(void*child,const unsigned char*host,MidiEventChannelFields&out,MidiEventChannelReadProfile&profile){
 out=MidiEventChannelFields{}; // Every observation starts fresh; CC has no release field.
 if(!child||!host||!profile.qualify(host))return false;
 uintptr_t ptr=(uintptr_t)child;if(ptr<0x20||ptr>UINTPTR_MAX-0x100)return false;auto main=(unsigned char*)(ptr-0x20);
 if(!readableNative(main,0x70))return false;void*mv=nullptr,*iv=nullptr,*tv=nullptr;memcpy(&mv,main,8);memcpy(&iv,main+0x20,8);memcpy(&tv,main+0x40,8);
 bool note=mv==host+0x5f3b8f8&&iv==host+0x5f3bcc8&&tv==host+0x5f3bdd0;bool cc=mv==host+0x5f3d078&&iv==host+0x5f3d448&&tv==host+0x5f3d550;if(!note&&!cc)return false;
 unsigned char ch=0;memcpy(&ch,main+0x60,1);if(ch>15)return false;out.eventId=ptr;out.channel=ch;out.note=note;
 if(note){if(!readableNative(main+0xe8,8))return false;double n=0;memcpy(&n,main+0xe8,8);if(!std::isfinite(n)||n<0||n>1)return false;int rv=n<=.5?(int)(n*128.0):(int)((n-.5)*126.0+.5)+64;if(rv<0||rv>127)return false;out.releaseVelocity=rv;out.releaseNormalized=n;}
 return true;
}
static bool midiEventChannelFieldsStrict(void*child,const unsigned char*host,MidiEventChannelFields&out){MidiEventChannelReadProfile profile;return midiEventChannelFieldsQualified(child,host,out,profile);}
// Read-only extension. The formal write stage above remains strict Note/CC.
static bool midiLegacyFamilyChannelCapture(void*child,const unsigned char*host,MidiEventChannelFields&out);
static bool midiEventChannelFields(void*child,const unsigned char*host,MidiEventChannelFields&out,MidiEventChannelReadProfile*profile=nullptr){if(profile?midiEventChannelFieldsQualified(child,host,out,*profile):midiEventChannelFieldsStrict(child,host,out))return true;return midiLegacyFamilyChannelCapture(child,host,out);}
static bool stageMidiEventChannel(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*host,int channel,const char**error){
 auto refuse=[error](const char*e){*error=e;return false;};if(!event||!context||!edit)return refuse("non_null_channel_context_edit_required");if(channel<0||channel>15)return refuse("ordinary_midi1_channel_out_of_range");
 MidiEventChannelFields before;if(!midiEventChannelFieldsStrict(event,host,before))return refuse("unsupported_stored_note_controller_channel");if(!midiNoteTimeEditModeZero(edit,host))return refuse("edit_aggregate_not_mode_zero");if(!midiEventValueContext(context,host))return refuse("typed_channel_requires_mcontext");
 unsigned char iid[16];memcpy(iid,host+0x75f8ba0,16);BridgeUnknown*typed=nullptr;auto qr=event->query(iid,(void**)&typed);if(qr!=OK||!typed){if(typed)typed->release();return refuse("existing_channel_typed_qi_failed");}
 void*vt=nullptr,*fn=nullptr;bool identity=(uintptr_t)typed==(uintptr_t)event+0x20&&nativePointerAt(typed,0,&vt)&&vt==host+(before.note?0x5f3bdd0:0x5f3d550)&&nativePointerAt(vt,5*8,&fn)&&fn==host+0x1bb19f0;
 if(!identity){typed->release();return refuse("existing_channel_typed_identity_mismatch");}using Set=Result(*)(void*,void*,int,void*);bool ok=((Set)fn)(typed,context,channel,edit)==OK;typed->release();if(!ok)return refuse("channel_stage_rejected");if(!midiNoteTimeEditModeZero(edit,host))return refuse("edit_mode_changed_during_channel_stage");*error=nullptr;return true;
}
