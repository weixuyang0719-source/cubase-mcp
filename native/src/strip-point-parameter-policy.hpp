#pragma once
// Ordinary automation is distinct from a live gesture, bypass flag or momentary action.
inline const char*stripPointParameterPolicy(int flags,int stepCount){
 if(!(flags&1))return "strip_point_parameter_not_SDK_automatable";
 if(flags&2)return "strip_point_read_only_parameter_refused";
 if(flags&16)return "strip_point_hidden_parameter_refused";
 if(flags&(1<<15))return "strip_point_program_selector_requires_state_contract";
 (void)stepCount;  // Deploy 32: discrete is decided by the measured codec, not refused up front.
 return nullptr;
}
