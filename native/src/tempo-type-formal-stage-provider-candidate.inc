#pragma once
#include "tempo-provider-type-pins.inc"
// Candidate only. Caller resolves actual MTempoTrackEvent owner+MTempoEvent membership and retains them.
// Include after same context probe and mode0 aggregate helpers. No null edit or direct fallback permitted.
struct TempoProviderTypeStageResult{bool ready=false,queued=false,precommitUnchanged=false;int before=-1;Result result=-1;const char*error="not_staged";};
static TempoProviderTypeStageResult stageExistingTempoCurveTypeProvider(BridgeUnknown*node,BridgeUnknown*tempoOwner,BridgeUnknown*ownerContext,BridgeUnknown*edit,const unsigned char*host,int curveType){TempoProviderTypeStageResult o;if(!node||!tempoOwner||!ownerContext||!edit||curveType<0||curveType>1){o.error="tempo_node_owner_context_mode0_required";return o;}
 if(!tempoProviderCurveTypeBinary(host)){o.error="unsupported_tempo_type_binary";return o;}
 void*nv=nullptr,*ov=nullptr,*iv=nullptr,*getter=nullptr,*setter=nullptr;auto iface=(unsigned char*)node+0x40;
 if(!nativePointerAt(node,0,&nv)||nv!=host+0x61dc6a0||!nativePointerAt(tempoOwner,0,&ov)||ov!=host+0x61dcb80||!nativePointerAt(iface,0,&iv)||iv!=host+0x61dcb48||!nativePointerAt(iv,5*8,&getter)||getter!=host+0x31e3ce0||!nativePointerAt(iv,6*8,&setter)||setter!=host+0x31dc090){o.error="tempo_node_curve_interface_profile_mismatch";return o;}
 auto cp=probeMidiTimeContext(ownerContext,host);auto providerRoles=validateTempoContextProviderRoles(cp.primary_id,(uintptr_t)tempoOwner,host);if(cp.error||!providerRoles.available){o.error="tempo_context_object28_or_command_collection30_not_matched";return o;}if(!midiNoteTimeEditModeZero(edit,host)){o.error="tempo_edit_not_mode_zero";return o;}
 if(!readableNative((char*)node+0x60,4)){o.error="tempo_curve_field_unreadable";return o;}memcpy(&o.before,(char*)node+0x60,4);o.ready=true;
 using Setter=Result(*)(void*,void*,int32_t,void*);o.result=((Setter)setter)(iface,ownerContext,curveType,edit);int after=-1;memcpy(&after,(char*)node+0x60,4);o.precommitUnchanged=after==o.before;o.queued=o.result==OK&&o.precommitUnchanged&&midiNoteTimeEditModeZero(edit,host);o.error=o.queued?nullptr:"tempo_type_staging_rejected_or_premature_write";return o;}

