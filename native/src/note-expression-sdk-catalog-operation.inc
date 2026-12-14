#pragma once
#include "ne-native-sdk-mapping-profile.hpp"
#include "instrument-parameter-identity-binding.hpp"
#include "note-expression-sdk-catalog-core.hpp"
#include "plugin-interface-code-lease.hpp"
static bool nativeWindowContextRead(uintptr_t,void*,size_t);
static bool mixerInstrumentParameterAcquire(void*,const StripStandardSelector&,StripStandardTarget&,const char**);
static void instrumentNoteExpressionTypesOperation(FILE*f,void*channels,const char*op,bool profile,bool gui){
 unsigned pid=0,serial=0;unsigned long long root=0,epoch=0;int bus=0,channel=0,offset=0,limit=0,used=0;
 if(!op||strlen(op)>384||sscanf(op,"inspect_instrument_note_expression_types:expected_pid=%u:expected_root=%llx:epoch=%llx:serial=%u:bus_index=%d:channel=%d:offset=%d:limit=%d%n",&pid,&root,&epoch,&serial,&bus,&channel,&offset,&limit,&used)!=8||!used||op[used]){controlError(f,"canonical_instrument_NE_catalog_scope_required");return;}
 char canonical[400]{};sprintf_s(canonical,"inspect_instrument_note_expression_types:expected_pid=%u:expected_root=%llx:epoch=%llx:serial=%u:bus_index=%d:channel=%d:offset=%d:limit=%d",pid,root,epoch,serial,bus,channel,offset,limit);
 if(strcmp(op,canonical)||pid!=GetCurrentProcessId()||!root||!epoch||!serial||bus<0||bus>63||channel<0||channel>15||offset<0||offset>4096||limit<1||limit>16||!profile||!gui){controlError(f,"fresh_bounded_instrument_NE_catalog_UI_scope_required");return;}
 auto emitBinding=[&](const instrument_parameter_binding::Binding&b,bool stable,bool directoryStable){
 ne_native_sdk_mapping_profile::emit(f,(uintptr_t)GetModuleHandleW(nullptr),nativeWindowContextRead);
 fprintf(f,"\"instrument_binding\":{\"identity_complete\":%s,\"two_binding_snapshots_equal\":%s,\"instrument_track_ref\":\"%llx\",\"instrument_primary_ref\":\"%llx\",\"instrument_channel_raw_ref\":\"%llx\",\"instrument_channel_canonical_ref\":\"%llx\",\"loaded_device_raw_ref\":\"%llx\",\"loaded_device_canonical_ref\":\"%llx\",\"event_input_directory_complete\":%s,\"event_inputs\":[",b.identityComplete?"true":"false",stable?"true":"false",(unsigned long long)b.track,(unsigned long long)b.primary,(unsigned long long)b.channelRaw,(unsigned long long)b.channelCanonical,(unsigned long long)b.deviceRaw,(unsigned long long)b.deviceCanonical,(stable&&directoryStable)?"true":"false");
 for(size_t i=0;i<b.inputs.size();++i){auto&p=b.inputs[i];if(i)fputc(',',f);fprintf(f,"{\"port_raw_ref\":\"%llx\",\"owner_raw_ref\":\"%llx\",\"native_input_bus_index\":%d,\"native_input_channel_count\":%d}",(unsigned long long)p.port,(unsigned long long)p.owner,p.bus,p.channels);}
 fprintf(f,"],\"event_input_directory_stable\":%s,\"event_input_error\":",directoryStable?"true":"false");jsonString(f,!b.inputError.empty()?b.inputError.c_str():!directoryStable?"event_input_directory_unavailable_or_changed":nullptr);fputs(",\"effective_note_channel_status\":\"unknown\",\"Instrument_track_playback_bus_selection_observed\":false,\"reference_namespaces\":\"raw refs compare only with same raw-role routing fields; canonical refs compare only with canonical IUnknown fields\"},",f);
 };
 auto*project=currentProjectOwned();struct ProjectRelease{BridgeUnknown*p;~ProjectRelease(){if(p)p->release();}}projectRelease{project};
 if(!project||(uintptr_t)project!=root){controlError(f,"current_project_root_mismatch");return;}
 StripStandardSelector selector;selector.epoch=epoch;selector.serial=serial;selector.slot=0;selector.child=0;StripStandardTarget target;const char*error=nullptr;
 instrument_parameter_binding::Binding binding;
 if(!mixerInstrumentParameterAcquireBound(channels,selector,target,&error,&binding)){controlError(f,error);return;}
 bridge_lifetime::InterfaceCodeLease controllerCode,neCode;
 struct TargetRelease{StripStandardTarget&t;~TargetRelease(){stripStandardRelease(t);}}targetRelease{target};
 if(!controllerCode.acquire(target.controller)){controlError(f,"controller_code_lease_unavailable");return;}
 BridgeUnknown*ne=nullptr;Result qi=target.controller->query(note_expression_sdk::iid,(void**)&ne);
 struct NERelease{BridgeUnknown*&p;~NERelease(){if(p)p->release();}}neRelease{ne};
 if(qi!=OK||!ne){
  StripStandardTarget fresh;instrument_parameter_binding::Binding second;const char*why=nullptr;
  bool stable=mixerInstrumentParameterAcquireBound(channels,selector,fresh,&why,&second)&&instrument_parameter_binding::sameIdentity(binding,second)&&fresh.project==target.project&&fresh.nodeIdentity==target.nodeIdentity&&fresh.controllerIdentity==target.controllerIdentity;stripStandardRelease(fresh);
  auto*p=currentProjectOwned();stable=stable&&p==project&&(uintptr_t)p==root;if(p)p->release();emitBinding(binding,stable,instrument_parameter_binding::sameDirectory(binding,second));
  fprintf(f,"\"ok\":false,\"read_only\":true,\"supported\":false,\"expected_pid\":%u,\"project_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"SDK_QI_result\":%d,\"SDK_callback_count\":0,\"setter_called\":false,\"error\":",pid,root,epoch,serial,qi);jsonString(f,stable?"official_INoteExpressionController_unsupported":"Instrument_binding_changed_before_unsupported_reply");fputc('}',f);return;
 }
 if(!neCode.acquire(ne)){controlError(f,"NE_controller_code_lease_unavailable");return;}
 auto*identity=pluginStandardIdentity(ne);bool sameOwner=identity&&identity==target.controllerIdentity;if(identity)identity->release();if(!sameOwner){controlError(f,"official_NE_and_EditController_owner_identity_mismatch");return;}
 using Count=int32_t(*)(void*,int32_t,int16_t);using Info=Result(*)(void*,int32_t,int16_t,int32_t,note_expression_sdk::TypeInfo&);
 ULONGLONG started=GetTickCount64();auto page=note_expression_sdk::read(bus,channel,offset,limit,[&](int b,int16_t c){return slot<Count>(ne,3)(ne,b,c);},[&](int b,int16_t c,int i,auto&info){return slot<Info>(ne,4)(ne,b,c,i,info);});
 StripStandardTarget fresh;instrument_parameter_binding::Binding finalBinding;const char*why=nullptr;bool current=mixerInstrumentParameterAcquireBound(channels,selector,fresh,&why,&finalBinding)&&instrument_parameter_binding::sameIdentity(binding,finalBinding)&&fresh.project==target.project&&fresh.nodeIdentity==target.nodeIdentity&&fresh.controllerIdentity==target.controllerIdentity;stripStandardRelease(fresh);
 auto*after=currentProjectOwned();bool rootSame=after==project&&(uintptr_t)after==root;if(after)after->release();bool ok=page.complete&&current&&rootSame;
 emitBinding(binding,current&&rootSame,instrument_parameter_binding::sameDirectory(binding,finalBinding));
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"supported\":true,\"expected_pid\":%u,\"project_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"controller_identity\":\"%llx\",\"instance_identity\":\"%llx\",\"bus_index\":%d,\"channel\":%d,\"type_count\":%d,\"offset\":%d,\"limit\":%d,\"SDK_callback_count\":%u,\"elapsed_ms\":%llu,\"types\":[",ok?"true":"false",pid,root,epoch,serial,(unsigned long long)(uintptr_t)target.controllerIdentity,(unsigned long long)(uintptr_t)target.nodeIdentity,bus,channel,page.count,offset,limit,page.callbacks,GetTickCount64()-started);
 for(size_t index=0;index<page.rows.size();++index){auto&r=page.rows[index];auto&i=r.info;if(index)fputc(',',f);fprintf(f,"{\"sdk_index\":%d,\"sdk_type_id\":%u,\"type_id_category\":\"%s\",\"title\":",r.index,i.typeId,note_expression_sdk::category(i.typeId));controllerText(f,i.title);fputs(",\"short_title\":",f);controllerText(f,i.shortTitle);fputs(",\"units\":",f);controllerText(f,i.units);fprintf(f,",\"unit_id\":%d,\"default_normalized\":%.17g,\"minimum_normalized\":%.17g,\"maximum_normalized\":%.17g,\"step_count\":%d,\"flags_raw\":%d,\"is_bipolar\":%s,\"is_one_shot\":%s,\"is_absolute\":%s,\"associated_parameter_id_valid\":%s,\"associated_parameter_id\":",i.unitId,i.valueDesc.defaultValue,i.valueDesc.minimum,i.valueDesc.maximum,i.valueDesc.stepCount,i.flags,i.flags&1?"true":"false",i.flags&2?"true":"false",i.flags&4?"true":"false",i.flags&8?"true":"false");if(i.flags&8)fprintf(f,"%u",i.associatedParameterId);else fputs("null",f);fputc('}',f);}
 fprintf(f,"],\"has_more\":%s,\"complete_catalog\":%s,\"two_descriptor_passes_identical\":%s,\"target_unchanged\":%s,\"project_root_unchanged\":%s,\"bus_channel_is_explicit_query_not_inferred_route\":true,\"native_storage_type_join_proven\":false,\"current_note_value_observed\":false,\"setter_called\":false,\"lane_created\":false,\"history_mutation_requested\":false,\"error\":",offset+(int)page.rows.size()<page.count?"true":"false",ok&&offset==0&&(int)page.rows.size()==page.count?"true":"false",page.complete?"true":"false",current?"true":"false",rootSame?"true":"false");jsonString(f,ok?nullptr:!page.complete?page.error:!current?"Instrument_instance_changed":"project_root_changed");fputc('}',f);
}
