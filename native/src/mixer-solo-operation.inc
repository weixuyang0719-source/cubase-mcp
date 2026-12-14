#pragma once
// Solo remains the original formal native parameter; linked mute changes are
// observed inside its same callback, never inferred from a later client snapshot.
static void setMixerSoloTransition(FILE*f,void*channels,unsigned long long requestId,const char*op){
 using namespace mixer_solo;unsigned pid=0,serial=0;unsigned long long root=0,epoch=0,token=0;float expected=0,value=0;int end=0;char policy[80]{};
 if(strlen(op)>512||sscanf_s(op,"set_mixer_solo_transition:expected_pid=%u:expected_active_root=%llx:track_id=%llx-%u:expected_frame=%llx:expected_raw=%f:value=%f:effect_policy=%79s%n",&pid,&root,&epoch,&serial,&token,&expected,&value,policy,(unsigned)sizeof(policy),&end)!=8||!end||op[end]||!pid||!root||!epoch||!serial||!token||(expected!=0&&expected!=1)||(value!=0&&value!=1)){controlError(f,"invalid_explicit_mixer_Solo_transition_request");return;}
 const bool allowPeerSolo=!strcmp(policy,"allow_native_linked_solo_and_mute_changes");
 if(!allowPeerSolo&&strcmp(policy,"allow_native_linked_mute_changes")){
  controlError(f,"unsupported_explicit_Solo_effect_policy_no_setter");return;
 }
 // There is no qualified native preview of the linked switches. The callback
 // validates the effect policy after SetValue, so it cannot enforce mute-only.
 if(!allowPeerSolo&&expected!=value){
  fputs(R"("ok":false,"mutation_submitted":false,"setter_calls":0,"native_Solo_transition_verified":false,"error":"mixer_Solo_muting_only_preflight_unavailable_no_setter"})",f);
  return;
 }
 if(pid!=GetCurrentProcessId()||epoch!=controlEpoch){controlError(f,"mixer_Solo_session_changed_no_setter");return;}
 NativeProjectActivationRuntime runtime;auto active=runtime.snapshot();auto broker=runtime.brokerRoot();if(!runtime.brokerAvailable()||active.activeRoot!=root||broker!=root||active.busy||active.blocked||collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any()){controlError(f,"mixer_Solo_owner_or_pending_changed_no_setter");return;}
 BridgeUnknown*project=pluginCurrentProjectIdentity();void*ch=pluginResolveChannel(channels,serial);if(!project||!ch){if(project)project->release();controlError(f,"mixer_Solo_target_unavailable_no_setter");return;}
 BridgeUnknown*p=parameterInScope(ch,"solo",nullptr,0,nullptr);BridgeUnknown*id=p?pluginStandardIdentity(p):nullptr;auto done=[&](){if(id)id->release();if(p)p->release();project->release();};if(!p||!id){done();controlError(f,"mixer_Solo_parameter_unavailable_no_setter");return;}
 NativeTransportState transport;const char*why=nullptr;if(!readNativeTransport(transport,&why)){done();controlError(f,"mixer_Solo_transport_unreadable_no_setter");return;}
 auto context=[&](){NativeTransportState t;auto now=runtime.snapshot();auto b=runtime.brokerRoot();auto q=pluginResolveChannel(channels,serial);BridgeUnknown*again=q?parameterInScope(q,"solo",nullptr,0,nullptr):nullptr;BridgeUnknown*identity=again?pluginStandardIdentity(again):nullptr;bool same=identity&&identity==id;if(identity)identity->release();if(again)again->release();return same&&q==ch&&pluginSameProject(project)&&nativeActivationSameRegistry(active,now)&&runtime.brokerAvailable()&&b==root&&!collectNativeEditPending(NativeEditConflictDomain::MixerParameter).any()&&readNativeTransport(t,&why)&&transportHeld(t,transport);};
 Frame before=capture(channels),again=capture(channels);bool automation=true;for(auto&c:before.channels){auto w=find(c,"automation_write");if(!w||!w->available||w->raw!=0)automation=false;}
 if(!(before==again)||hash(before)!=token||instrumentLoadRaw(p)!=expected||!automation||!context()){done();controlError(f,"mixer_Solo_full_frame_expected_or_context_changed_no_setter");return;}
 if(!allowPeerSolo){
  fputs(R"("ok":true,"status":"no_change","mutation_submitted":false,"setter_calls":0,"requested_state_already_observed":true})",f);
  done();return;
 }
 wchar_t path[1024]{};swprintf_s(path,L"%lscontrol-journal.jsonl",bridgeDir);FILE*j=nullptr;_wfopen_s(&j,path,L"ab");if(!j){done();controlError(f,"mixer_Solo_journal_unavailable_no_setter");return;}
 fprintf(j,"{\"request\":%llu,\"kind\":\"mixer_Solo_same_callback_transition\",\"phase\":\"before\",\"target_track_id\":\"%llx-%u\",\"expected_raw\":%.9g,\"requested_raw\":%.9g,\"frame\":",requestId,epoch,serial,(double)expected,(double)value);emit(j,before);fputs("}\n",j);bool durable=!ferror(j)&&fflush(j)==0&&_commit(_fileno(j))==0;
 Frame pre=capture(channels);if(!durable||!(pre==before)||instrumentLoadRaw(p)!=expected||!context()){fclose(j);done();controlError(f,"mixer_Solo_durable_precommit_changed_no_setter");return;}
 slot<void(*)(void*,bool)>(p,15)(p,true);slot<void(*)(void*,float,bool)>(p,29)(p,value,true);slot<void(*)(void*,bool)>(p,15)(p,false);
 Frame after=capture(channels),settled=capture(channels);std::vector<Effect>effects;bool stable=after==settled;bool accepted=stable&&context()&&transition(before,after,serial,value,effects,allowPeerSolo)&&instrumentLoadRaw(p)==value;
 fprintf(j,"{\"request\":%llu,\"kind\":\"mixer_Solo_same_callback_transition\",\"phase\":\"after\",\"verified\":%s,\"frame\":",requestId,accepted?"true":"false");emit(j,after);fputs(",\"linked_channel_changes\":",j);emitEffects(j,effects);fputs(",\"linked_mute_changes\":",j);emitEffects(j,effects,true);fputs("}\n",j);bool complete=!ferror(j)&&fflush(j)==0&&_commit(_fileno(j))==0;fclose(j);
 fprintf(f,"\"ok\":%s,\"mutation_submitted\":true,\"setter_calls\":1,\"native_compare_and_set\":true,\"after_raw\":%.9g,\"native_callback_complete_frame_guard\":true,\"native_Solo_transition_verified\":%s,\"journal_complete\":%s,\"before_frame\":",accepted&&complete?"true":"false",(double)instrumentLoadRaw(p),accepted?"true":"false",complete?"true":"false");emit(f,before);fputs(",\"after_frame\":",f);emit(f,after);fputs(",\"linked_channel_changes\":",f);emitEffects(f,effects);fputs(",\"linked_mute_changes\":",f);emitEffects(f,effects,true);fputs(",\"explicit_vs_implicit_mute_distinguished\":false,\"human_concurrency_proven\":false,\"whole_scene_atomic\":false,\"automatic_retry_or_compensation\":false,\"native_Undo_claimed\":false,\"error\":",f);jsonString(f,accepted&&complete?nullptr:"mixer_Solo_transition_unverified_preserve_observed_frames_no_retry");fputc('}',f);done();
}
