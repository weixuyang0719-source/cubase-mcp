#pragma once
namespace family_order_comp {static bool pending();static unsigned long long pendingSerial();static const char*pendingToken();static BridgeUnknown*retainedProject();static unsigned long long pendingRevision();}
namespace midi_family_fields_edit {static bool pending();static bool pendingOriginal();static unsigned long long pendingSerial();}
// Source-proven concrete family interfaces use the SAME original typed channel
// setter and generic start setter as existing Note/CC, with separate family pins.
namespace midi_family_fields {
static size_t genericVT(int kind){return kind==MidiUnifiedSysex?0x5f3dfc8:kind==MidiUnifiedPolyPressure?0x5f3c308:kind==MidiUnifiedProgram?0x5f3ce88:kind==MidiUnifiedPressure?0x5f3c8c8:kind==MidiUnifiedPitchBend?0x5f3da08:0;}
static size_t typedVT(int kind){return kind==MidiUnifiedSysex?0x5f3e0d0:kind==MidiUnifiedPolyPressure?0x5f3c410:kind==MidiUnifiedProgram?0x5f3cf90:kind==MidiUnifiedPressure?0x5f3c9d0:kind==MidiUnifiedPitchBend?0x5f3db10:0;}
static bool stage(BridgeUnknown*event,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h,int kind,bool setChannel,int channel,bool setStart,double canonicalSeconds,const char**error){
 auto fail=[&](const char*e){*error=e;return false;};if(!event||!context||!edit||!genericVT(kind)||(!setChannel&&!setStart)||(setChannel&&(channel<0||channel>15))||(setStart&&(!std::isfinite(canonicalSeconds))))return fail("explicit_known_family_field_change_required");
 MidiFamilyReadFields fields;if(kind==MidiUnifiedSysex){auto s=sysexNativeCapture((uintptr_t)event,h);if(setChannel||!s.available||!s.framed)return fail("SysEx_start_only_complete_message_required");}else if(!midiFamilyReadCandidate(event,h,fields)||fields.statusBase!=(kind==MidiUnifiedPolyPressure?0xa0:kind==MidiUnifiedProgram?0xc0:kind==MidiUnifiedPressure?0xd0:0xe0))return fail("family_field_reader_identity_required");
 if(!midiEventChannelBinary(h)||!midiNoteTimeBinary(h)||!midiNoteTimeEditModeZero(edit,h)||!midiEventValueContext(context,h))return fail("original_field_binary_mode0_and_context_required");
 void*gv=nullptr,*startFn=nullptr;if(!nativePointerAt(event,0,&gv)||gv!=h+genericVT(kind)||!nativePointerAt(gv,21*8,&startFn)||startFn!=h+0x31a8e30)return fail("exact_family_start_interface_required");auto cp=probeMidiTimeContext(context,h);if(cp.error)return fail(cp.error);
 if(kind==MidiUnifiedSysex){using Start=Result(*)(void*,void*,double,void*);if(!setStart||((Start)startFn)(event,context,canonicalSeconds,edit)!=OK||!midiNoteTimeEditModeZero(edit,h))return fail("SysEx_original_start_stage_rejected");*error=nullptr;return true;}
 unsigned char iid[16];memcpy(iid,h+0x75f8ba0,16);BridgeUnknown*typed=nullptr;if(event->query(iid,(void**)&typed)!=OK||!typed){if(typed)typed->release();return fail("family_typed_QI_failed");}
 void*tv=nullptr,*channelFn=nullptr;bool exact=(uintptr_t)typed==(uintptr_t)event+0x20&&nativePointerAt(typed,0,&tv)&&tv==h+typedVT(kind)&&nativePointerAt(tv,5*8,&channelFn)&&channelFn==h+0x1bb19f0;
 if(!exact){typed->release();return fail("exact_family_channel_interface_required");}
 using Channel=Result(*)(void*,void*,int,void*);using Start=Result(*)(void*,void*,double,void*);
 bool accepted=true;if(setChannel)accepted=((Channel)channelFn)(typed,context,channel,edit)==OK;typed->release();if(!accepted)return fail("family_channel_stage_rejected");if(!midiNoteTimeEditModeZero(edit,h))return fail("family_mode_changed_after_channel");if(setStart&&((Start)startFn)(event,context,canonicalSeconds,edit)!=OK)return fail("family_start_stage_rejected");if(!midiNoteTimeEditModeZero(edit,h))return fail("family_mode_changed_after_start");*error=nullptr;return true;
}
}
