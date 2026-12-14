#pragma once
#include <vector>
#include <string>
namespace instrument_parameter_binding {
struct Input{uintptr_t port=0,owner=0;int bus=-1,channels=0;bool operator==(const Input&o)const{return port==o.port&&owner==o.owner&&bus==o.bus&&channels==o.channels;}};
struct Binding{
 uintptr_t track=0,primary=0,channelRaw=0,channelCanonical=0,deviceRaw=0,deviceCanonical=0;bool identityComplete=false,inputsComplete=false;std::vector<Input>inputs;std::string inputError;
};
static bool sameIdentity(const Binding&a,const Binding&b){return a.identityComplete&&b.identityComplete&&a.track==b.track&&a.primary==b.primary&&a.channelRaw==b.channelRaw&&a.channelCanonical==b.channelCanonical&&a.deviceRaw==b.deviceRaw&&a.deviceCanonical==b.deviceCanonical;}
static bool sameDirectory(const Binding&a,const Binding&b){return sameIdentity(a,b)&&a.inputsComplete&&b.inputsComplete&&a.inputs==b.inputs;}
}
// allowRunningTransport (deploy 18): only the read-only SDK metadata/value page passes true (it may run during
// playback, never while recording); every writer and every other reader keeps the stopped-transport requirement.
static bool mixerInstrumentParameterAcquireBound(void*,const StripStandardSelector&,StripStandardTarget&,const char**,instrument_parameter_binding::Binding*,bool allowRunningTransport=false);
