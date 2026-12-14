#pragma once
// Cubase 15.0.30: exact parameter registration/callback evidence, not command enabled state.
// Both pinned getters read singleton RVA0x76e2ac0, owner+0x70; stable double-read below.
// ID1009 (MIDI-Split Events) -> getter jump9 ->1a7b3da -> flags bit6.
// ID1013 (MIDI-Split Controllers) -> jump13 ->1a7b401 -> flags bit9.
struct PartSplitPreferences{uintptr_t owner=0;uint32_t flags=0;bool known=false,events=false,controllers=false;};
static PartSplitPreferences readPartSplitPreferences(const unsigned char*h){
 PartSplitPreferences r;uintptr_t holder=0,again=0;uint32_t value=0,second=0;
 if(!partSplitNativeProfile(h)||!nativePointerAt((void*)h,0x76e2ac0,(void**)&holder)||!holder||holder>UINTPTR_MAX-0x74||!readableNative((void*)(holder+0x70),4))return r;
 memcpy(&value,(void*)(holder+0x70),4);if(!nativePointerAt((void*)h,0x76e2ac0,(void**)&again)||again!=holder||!readableNative((void*)(holder+0x70),4))return r;memcpy(&second,(void*)(holder+0x70),4);if(value!=second)return r;
 r.owner=holder;r.flags=value;r.events=(value&(1u<<6))!=0;r.controllers=(value&(1u<<9))!=0;r.known=true;return r;
}
static bool samePartSplitPreferences(const PartSplitPreferences&a,const PartSplitPreferences&b){return a.known&&b.known&&a.owner==b.owner&&a.events==b.events&&a.controllers==b.controllers;}
static void inspectPartSplitPreferences(FILE*f,const char*arg){unsigned pid=0;int n=0;if(!arg||sscanf(arg,"expected_pid=%u%n",&pid,&n)!=1||arg[n]||!pid||pid!=GetCurrentProcessId()){controlError(f,"current_expected_PID_required_no_preference_access");return;}auto r=readPartSplitPreferences((const unsigned char*)GetModuleHandleW(nullptr));if(!r.known){controlError(f,"exact_native_Split_preference_registration_callback_and_stable_backing_state_required");return;}
 fprintf(f,"\"ok\":true,\"read_only\":true,\"scope\":\"application_native_MIDI_preferences\",\"split_midi_events\":%s,\"split_midi_controllers\":%s,\"native_parameter_ids\":[1009,1013],\"source\":\"exact_original_Bool_parameter_getter_branches_stable_backing_flags\",\"formal_getter_called\":false,\"setter_called\":false,\"command_enabled_state_used\":false,\"crossing_Note_split_effect_verified\":false}",r.events?"true":"false",r.controllers?"true":"false");
}
