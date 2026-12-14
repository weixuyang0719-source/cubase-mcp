#pragma once
#include <cstdint>
namespace strip_host_notification {
// VST3 COM-compatible S_OK / S_FALSE are notification outcomes, not evidence
// that setParamNormalized/handler transfer or the audio processor accepted a value.
// Cubase's own begin/end adapters return a bool; its dispatch caller discards it.
inline bool nonFatal(int32_t result){return result==0||result==1;}
}
