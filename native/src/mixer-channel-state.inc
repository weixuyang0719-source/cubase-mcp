#include "bridge-collection-ceiling.hpp"
#pragma once
#ifndef MIXER_SCENE_BUILD_ID
#define MIXER_SCENE_BUILD_ID "standalone_unstamped"
#endif
// Read-only core mixer scene frame. Reuses current channel identity registry and
// the established parameter interface; never enters a plugin controller.
static const char*mixerSceneNames[]={"volume_db","pan_normalized","mute","solo","automation_read","automation_write","record_enable","monitor","solo_defeat"};
static const char*mixerSceneKeys[]={"volume","panner:panX","mute","solo","readEnable","writeEnable","recordEnable","monitor","soloDefeat"};
// Existing formal channel node/parameter interfaces only, no UI/menu preparation.
// Source qualification only: no new virtual call or raw->pre/post inference.
// p is still the SAME held interface whose raw/formatter the caller just read.
static void mixerSendPrePostIdentity(FILE*f,BridgeUnknown*p,void*sendNode){
 const uintptr_t base=(uintptr_t)GetModuleHandleW(nullptr);uintptr_t vt=0,nodeVT=0;
 auto copy=[](uintptr_t a,void*out,size_t n){SIZE_T copied=0;return a&&ReadProcessMemory(GetCurrentProcess(),(void*)a,out,n,&copied)&&copied==n;};
 IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 nt{};bool image=copy(base,&dos,sizeof(dos))&&dos.e_magic==IMAGE_DOS_SIGNATURE&&dos.e_lfanew>0&&copy(base+(uintptr_t)dos.e_lfanew,&nt,sizeof(nt))&&nt.Signature==IMAGE_NT_SIGNATURE&&nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC;
 const size_t imageSize=image?nt.OptionalHeader.SizeOfImage:0;
 auto inside=[&](uintptr_t a,size_t n){return image&&a>=base&&a-base<imageSize&&n<=imageSize-(a-base);};
 bool parameter=copy((uintptr_t)p,&vt,sizeof(vt))&&inside(vt,30*8);
 bool node=sendNode&&copy((uintptr_t)sendNode,&nodeVT,sizeof(nodeVT))&&inside(nodeVT,8);
 fprintf(f,",\"native_pre_post_parameter_identity\":{\"read_only\":true,\"semantic_direction_qualified\":false,\"new_virtual_calls\":0,\"parameter_interface_token\":\"%llx\",\"send_node_token\":\"%llx\",\"parameter_vtable_rva\":",(unsigned long long)(uintptr_t)p,(unsigned long long)(uintptr_t)sendNode);
 if(parameter)fprintf(f,"\"%llx\"",(unsigned long long)(vt-base));else fputs("null",f);
 fputs(",\"send_node_vtable_rva\":",f);if(node)fprintf(f,"\"%llx\"",(unsigned long long)(nodeVT-base));else fputs("null",f);
 fputs(",\"methods\":[",f);const unsigned indices[]={17,28,29};bool all=parameter;
 for(unsigned i=0;i<3;++i){if(i)fputc(',',f);uintptr_t method=0;unsigned char code[32]{};bool known=parameter&&copy(vt+indices[i]*8,&method,8)&&inside(method,sizeof(code))&&copy(method,code,sizeof(code));all&=known;
  fprintf(f,"{\"slot\":%u,\"method_rva\":",indices[i]);if(known)fprintf(f,"\"%llx\"",(unsigned long long)(method-base));else fputs("null",f);
  fputs(",\"code_prefix_hex\":",f);if(known){fputc('\"',f);for(unsigned char byte:code)fprintf(f,"%02x",(unsigned)byte);fputc('\"',f);}else fputs("null",f);fputc('}',f);
 }
 fprintf(f,"],\"all_method_prefixes_read\":%s,\"source\":\"same_held_prePost_parameter_used_for_original_raw_and_formatter; observed_address_identity_not_semantic_pre_post_or_write_authority\"}",all?"true":"false");
}

static void mixerSendCell(FILE*f,void*channel,const char*field,const char*key,void*sendNode=nullptr){
 fputs("{\"field\":",f);jsonString(f,field);fputs(",\"key\":",f);jsonString(f,key);
 char scope[SCOPE_NAME_LIMIT*SCOPE_MAX_DEPTH]{};int depth=0;
 BridgeUnknown*p=parameterInScope(channel,key,scope,sizeof(scope),&depth);
 if(!p){fputs(",\"available\":false,\"error\":\"parameter_not_available\"}",f);return;}
 char text[1024]{};bool whole=false;bool formatted=instrumentLoadDisplay(p,text,sizeof(text),&whole);float raw=instrumentLoadRaw(p);
 fprintf(f,",\"available\":%s,\"scope_resolved\":",formatted&&whole&&_finite(raw)?"true":"false");emitUtf8(f,scope);
 fputs(",\"display\":",f);if(formatted)emitUtf8(f,text);else fputs("null",f);
 fprintf(f,",\"display_whole\":%s,\"raw\":",whole?"true":"false");if(_finite(raw))fprintf(f,"%.9g",(double)raw);else fputs("null",f);if(strstr(key,"]:prePost"))mixerSendPrePostIdentity(f,p,sendNode);p->release();fputc('}',f);
}
static void mixerSendFrame(FILE*f,void*channel){
 using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
 int count=slot<Count>(channel,10)(channel),matches=0;void*group=nullptr;
 if(count<0||count>512){fputs("{\"complete\":false,\"error\":\"children_count_invalid\",\"slots\":[]}",f);return;}
 for(int i=0;i<count;++i){void*n=slot<Child>(channel,11)(channel,i);const char*name=n?slot<Name>(n,3)(n):nullptr;if(name&&!strcmp(name,"Sends")){group=n;++matches;}}
 if(matches!=1){fprintf(f,"{\"available\":false,\"complete\":%s,\"error\":\"%s\",\"slots\":[]}",matches?"false":"true",matches?"ambiguous_send_container":"no_send_container_on_channel_role");return;}
 int slots=slot<Count>(group,10)(group);if(slots<0||slots>8){fputs("{\"available\":true,\"complete\":false,\"error\":\"send_count_out_of_supported_bound\",\"slots\":[]}",f);return;}
 fprintf(f,"{\"available\":true,\"reported_slot_count\":%d,\"slots\":[",slots);bool complete=true;
 const char*fields[]={"level_db","enabled","pre_post_text","pan_normalized"};const char*keys[]={"volume","on","prePost","panner:panX"};
 const char*identity[]={"actualName","outputBus","sendDestination","routingTarget"};
 for(int s=0;s<slots;++s){if(s)fputc(',',f);void*n=slot<Child>(group,11)(group,s);if(!n)complete=false;
  fprintf(f,"{\"slot\":%d,\"slot_kind\":",s);jsonString(f,n?slot<Name>(n,3)(n):nullptr);fputs(",\"controls\":[",f);
  for(int k=0;k<4;++k){if(k)fputc(',',f);char field[64],key[64];sprintf_s(field,"send%d_%s",s,fields[k]);sprintf_s(key,"Sends[%d]:%s",s,keys[k]);mixerSendCell(f,channel,field,key,n);}
  fputs("],\"identity_candidates\":[",f);
  for(int k=0;k<4;++k){if(k)fputc(',',f);char field[64],key[64];sprintf_s(field,"send%d_identity_%s",s,identity[k]);sprintf_s(key,"Sends[%d]:%s",s,identity[k]);mixerSendCell(f,channel,field,key);}
  fputs("],\"destination_id_binding_verified\":false,\"route_assignment_available\":false}",f);
 }
 fprintf(f,"],\"complete\":%s,\"destination_options_available\":false,\"writes_performed\":0}",complete?"true":"false");
}

#include "mixer-solo-frame.hpp"
#include "mixer-field-cas-core.hpp"
static void inspectMixerChannelState(FILE*f,void*channels,bool overview=false,bool omitSends=false){
 NativeProjectActivationRuntime runtime;auto a=runtime.snapshot();auto broker=runtime.brokerRoot();auto b=runtime.snapshot();
 if(!nativeActivationSameRegistry(a,b)||!runtime.brokerAvailable()||!a.activeRoot||broker!=a.activeRoot||a.busy||a.blocked){controlError(f,"stable_active_project_and_broker_required");return;}
 BridgeUnknown*project=pluginCurrentProjectIdentity();if(!project){controlError(f,"no_current_project_identity");return;}
 int count=slot<int32_t(*)(void*)>(channels,10)(channels);
 if(count<0||count>bridge_ceiling::kMixerChannels){project->release();controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}   // build 44: was 64
 if(!controlEpoch)controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId();
 fprintf(f,"\"ok\":true,\"read_only\":true,\"build_id\":\"%s\",\"active_root\":\"%llx\",\"source\":\"current_channel_parameter_interface\",\"channels\":[",MIXER_SCENE_BUILD_ID,(unsigned long long)a.activeRoot);
 auto soloBefore=overview ? mixer_solo::Frame{} : mixer_solo::capture(channels);
 mixer_field_cas::SoloContext soloContext;
 int emitted=0;bool complete=true;
 for(int i=0;i<count;++i){
  void*ch=slot<void*(*)(void*,int32_t)>(channels,11)(channels,i);if(!ch){complete=false;continue;}
  int h=handleFor(ch);if(h<0){complete=false;continue;}unsigned serial=channelHandles[h].serial;
  soloContext.addChannel(serial);
  const char*kind=slot<const char*(*)(void*)>(ch,3)(ch);char name[1024]{};bool named=channelName(ch,name,1024);
  if(emitted++)fputc(',',f);fprintf(f,"{\"track_id\":\"%llx-%u\",\"serial\":%u,\"kind\":",controlEpoch,serial,serial);jsonString(f,kind);
  fputs(",\"name\":",f);if(named)emitUtf8(f,name);else fputs("null",f);fputs(",\"controls\":[",f);
  for(int field=0;field<(overview?4:9);++field){
   if(field)fputc(',',f);fputs("{\"field\":",f);jsonString(f,mixerSceneNames[field]);fputs(",\"key\":",f);jsonString(f,mixerSceneKeys[field]);
   char scope[SCOPE_NAME_LIMIT*SCOPE_MAX_DEPTH]{};int depth=0;
   BridgeUnknown*p=parameterInScope(ch,mixerSceneKeys[field],scope,sizeof(scope),&depth);
   if(!p&&(field==3||field==8))soloContext.addSwitch(false,0);
   if(!p){fputs(",\"available\":false,\"error\":\"parameter_not_available_on_channel_role\"}",f);continue;}
   char display[1024]{};bool whole=false;bool formatted=instrumentLoadDisplay(p,display,sizeof(display),&whole);float raw=instrumentLoadRaw(p);p->release();
   bool known=formatted&&whole&&_finite(raw);
   if(field==3||field==8)soloContext.addSwitch(true,raw);
   fprintf(f,",\"available\":%s,\"scope_resolved\":",known?"true":"false");emitUtf8(f,scope);
   fputs(",\"display\":",f);if(formatted)emitUtf8(f,display);else fputs("null",f);
   fprintf(f,",\"display_whole\":%s,\"raw\":",whole?"true":"false");if(_finite(raw))fprintf(f,"%.9g",(double)raw);else fputs("null",f);
   fputs(",\"raw_unit\":\"native_parameter_value_not_display_units\"}",f);
  }fputc(']',f);if(!overview&&!omitSends){fputs(",\"sends\":",f);mixerSendFrame(f,ch);}fputc('}',f);
 }
 auto tail=runtime.snapshot();auto tailBroker=runtime.brokerRoot();bool stable=pluginSameProject(project)&&nativeActivationSameRegistry(a,tail)&&runtime.brokerAvailable()&&tailBroker==a.activeRoot;
 auto soloAfter=overview ? mixer_solo::Frame{} : mixer_solo::capture(channels);bool soloStable=!overview&&soloBefore==soloAfter;
 fputc(']',f);
 if(omitSends)fputs(",\"sends_omitted\":true",f);
 if(!overview&&stable&&complete&&emitted==count)
  fprintf(f,",\"native_mute_solo_context\":\"%016llx\",\"native_fader_raw_cas\":true",soloContext.value());
 project->release();fprintf(f,",\"native_solo_frame_token\":\"%016llx\",\"native_solo_frame_complete\":%s,\"channels_reported\":%d,\"channels_total\":%d,\"complete_channel_census\":%s,\"same_project_verified\":%s,\"partial_observation\":%s,\"writes_performed\":0,\"audio_effect_verified\":false}",(unsigned long long)(soloStable?mixer_solo::hash(soloAfter):0),soloStable?"true":"false",emitted,count,complete&&emitted==count?"true":"false",stable?"true":"false",stable&&complete?"false":"true");
}

#include "mixer-volume-display.hpp"
// Use the precision Cubase reports after parsing the request.
// Same formal volume parser/getter/edit bracket as controlRequest, for any real
// channel exposing volume. Raw is only used for CAS and exact compensation.
static bool mixerVolumeStamp(volume_wal::Transport& out){
 __try{
  NativeTransportState s{};const char* e=nullptr;
  if(!readNativeTransport(s,&e))return false;
  out.playing=s.playing;out.recording=s.recording;out.position=s.position;return true;
 }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
static void setMixerVolumeDb(FILE*f,void*channels,unsigned long long requestId,const char*op){
 native_phases::next("validate");
 volume_wal::Target target;
 if(const auto* err=target.parse(op)){controlError(f,err);return;}
 const auto pid=target.pid,serial=target.serial;const auto root=target.root,epoch=target.epoch;
 const auto expected=target.expected;const auto requested=target.requested;
 char parameterKey[64]="volume";
 if(target.send>=0)sprintf_s(parameterKey,"Sends[%d]:volume",target.send);
 const bool prepared=volume_wal::writer.active(requestId);
 volume_wal::Transport fresh{};
 if(prepared && (bridgeStopping || !mixerVolumeStamp(fresh) || bridgeStopping)){
  controlError(f,"volume_intent_transport_unavailable");return;
 }
 if(pid!=GetCurrentProcessId()||epoch!=controlEpoch){controlError(f,"mixer_volume_session_changed");return;}
 NativeProjectActivationRuntime runtime;auto a=runtime.snapshot();auto broker=runtime.brokerRoot();auto b=runtime.snapshot();
 if(!nativeActivationSameRegistry(a,b)||!runtime.brokerAvailable()||a.activeRoot!=root||broker!=root||a.busy||a.blocked){controlError(f,"mixer_volume_active_project_changed");return;}
 native_phases::next("resolve_project");
    BridgeUnknown*project=pluginCurrentProjectIdentity();native_phases::next("resolve_channel");
    void*ch=pluginResolveChannel(channels,serial);
 if(!project||!ch){if(project)project->release();controlError(f,"mixer_volume_project_or_channel_unavailable");return;}
 native_phases::next("resolve_parameter");
    BridgeUnknown*p=parameterInScope(ch,parameterKey,nullptr,0,nullptr);native_phases::next("resolve_identity");
    BridgeUnknown*identity=p?pluginStandardIdentity(p):nullptr;
 if(!p||!identity){if(p)p->release();if(identity)identity->release();project->release();controlError(f,"mixer_volume_parameter_unavailable");return;}
 native_phases::next("read_before");
    float before=instrumentLoadRaw(p);char beforeText[1024]{};bool whole=false;bool beforeRead=instrumentLoadDisplay(p,beforeText,sizeof(beforeText),&whole);
 if(!_finite(before)||before!=expected||!beforeRead||!whole){identity->release();p->release();project->release();controlError(f,"mixer_volume_expected_raw_or_display_changed");return;}
 FILE*j=nullptr;
 if(prepared){
    native_phases::next("journal_handoff");
    if(!bridgeStopping)j=volume_wal::writer.take(requestId,op,fresh);
    if(!j){identity->release();p->release();project->release();controlError(f,"volume_intent_context_changed");return;}
 }else{
 native_phases::next("journal_open");
    wchar_t journalPath[1024];swprintf_s(journalPath,L"%lscontrol-journal.jsonl",bridgeDir);_wfopen_s(&j,journalPath,L"ab");
 if(!j){identity->release();p->release();project->release();controlError(f,"journal_unavailable");return;}
 native_phases::next("journal_prepare_commit");
    bool durable=fprintf(j,"{\"request\":%llu,\"kind\":\"mixer_volume_db\",\"phase\":\"before\",\"track_id\":\"%llx-%u\",\"before_raw\":%.9g,\"requested_db\":%.17g}\n",requestId,epoch,serial,(double)before,requested)>0&&fflush(j)==0&&_commit(_fileno(j))==0;
 if(!durable){fclose(j);identity->release();p->release();project->release();controlError(f,"mixer_volume_write_ahead_not_durable");return;}
 }
 native_phases::next("edit_begin");
    wchar_t text[64]{};swprintf_s(text,L"%.9f",requested);
 slot<void(*)(void*,bool)>(p,15)(p,true);native_phases::next("set_notify");
    slot<void(*)(void*,const wchar_t*,bool)>(p,18)(p,text,true);
 native_phases::next("verify_identity");
    BridgeUnknown*again=parameterInScope(ch,parameterKey,nullptr,0,nullptr);BridgeUnknown*againIdentity=again?pluginStandardIdentity(again):nullptr;
 auto tail=runtime.snapshot();auto tailBroker=runtime.brokerRoot();
 bool sameIdentity=again&&againIdentity==identity&&pluginSameProject(project)&&nativeActivationSameRegistry(a,tail)&&runtime.brokerAvailable()&&tailBroker==root;
 native_phases::next("read_display");
    float after=again?instrumentLoadRaw(again):0;wchar_t rendered[256]{};int cap=256;if(again)slot<void(*)(void*,wchar_t*,int*)>(again,17)(again,rendered,&cap);rendered[255]=0;
 const auto reading=mixer_volume_display::read(rendered);
 char observedText[1024]{};bool observedWhole=false;// Slot 17 just returned the same 256-unit buffer used by instrumentLoadDisplay.
 // Parse and report one observation. Keep the independent read after edit-end.
 bool observedRead=again?instrumentLoadUtf8(rendered,observedText,sizeof(observedText),&observedWhole):false;
 bool accepted=sameIdentity&&_finite(after)&&observedRead&&observedWhole&&mixer_volume_display::matches(reading,requested);
 bool rolledBack=false;if(!accepted&&sameIdentity){native_phases::next("restore");slot<void(*)(void*,float,bool)>(p,29)(p,before,true);rolledBack=instrumentLoadRaw(p)==before;}
 native_phases::next("edit_end");
    float finalRaw=instrumentLoadRaw(p);slot<void(*)(void*,bool)>(p,15)(p,false);
 native_phases::next("read_after");
    char afterText[1024]{};bool afterWhole=false;bool afterRead=again?instrumentLoadDisplay(again,afterText,sizeof(afterText),&afterWhole):false;
 native_phases::next("journal_complete");
    fprintf(j,"{\"request\":%llu,\"kind\":\"mixer_volume_db\",\"phase\":\"complete\",\"accepted\":%s,\"after_raw\":",requestId,accepted?"true":"false");if(again&&_finite(after))fprintf(j,"%.9g",(double)after);else fputs("null",j);fputs(",\"final_raw\":",j);if(_finite(finalRaw))fprintf(j,"%.9g",(double)finalRaw);else fputs("null",j);fprintf(j,",\"rolled_back\":%s,\"prepared_intent\":%s,\"before_raw\":%.9g}\n",rolledBack?"true":"false",prepared?"true":"false",(double)before);
 // The original completion flush is advisory. Keep that contract and expose
 // any failed async flush on the following timing record. Pre-write is strict.
 const bool transferred=accepted&&pendingReply.takeAfterJournal(j,requestId,false);
 if(!transferred){fflush(j);_commit(_fileno(j));fclose(j);}
 native_phases::next("emit_release");
    fprintf(f,"\"post_journal_at_publication\":%s,",transferred?"true":"false");
 fprintf(f,"\"ok\":%s,\"track_id\":\"%llx-%u\",\"key\":\"%s\",\"before_raw\":%.9g,\"after_raw\":",accepted?"true":"false",epoch,serial,parameterKey,(double)before);if(again&&_finite(after))fprintf(f,"%.9g",(double)after);else fputs("null",f);
 fputs(",\"final_raw\":",f);if(_finite(finalRaw))fprintf(f,"%.9g",(double)finalRaw);else fputs("null",f);fprintf(f,",\"requested_db\":%.17g,\"accepted_db\":",requested);if(accepted)fprintf(f,"%.17g",reading.db);else fputs("null",f);
 fputs(",\"observed_db_before_restore\":",f);if(reading.known)fprintf(f,"%.17g",reading.db);else fputs("null",f);
 fputs(",\"display_step_db\":",f);if(reading.known)fprintf(f,"%.17g",reading.step);else fputs("null",f);
 fputs(",\"observed_display\":",f);if(observedRead&&observedWhole)emitUtf8(f,observedText);else fputs("null",f);
 fputs(",\"before_display\":",f);emitUtf8(f,beforeText);fputs(",\"final_display\":",f);if(afterRead&&afterWhole)emitUtf8(f,afterText);else fputs("null",f);
 fprintf(f,",\"same_parameter_and_project_verified\":%s,\"rolled_back\":%s,\"native_undo_verified\":false,\"undo_kind\":\"caller_scene_raw_compensation\",\"error\":",sameIdentity?"true":"false",rolledBack?"true":"false");jsonString(f,accepted?nullptr:"mixer_volume_db_not_verified");fputc('}',f);
 if(againIdentity)againIdentity->release();if(again)again->release();identity->release();p->release();project->release();
}


// Use the ASendSlot identity bound to the specific indexed Sends child.
// The selected child is looked up through the existing Mixer directory.
#include "p0_mixer_send_position.hpp"
static void* p0MixerSendSlot(void* channel, int wanted) {
    using Count = int32_t(*)(void*);
    using Child = void*(*)(void*,int32_t);
    using Name = const char*(*)(void*);
    if (!channel || wanted < 0 || wanted > 7) return nullptr;
    const int count = slot<Count>(channel, 10)(channel);
    if (count < 0 || count > 512) return nullptr;
    void* sends = nullptr;
    for (int i = 0; i < count; ++i) {
        auto* node = slot<Child>(channel, 11)(channel, i);
        const char* name = node ? slot<Name>(node, 3)(node) : nullptr;
        if (name && !strcmp(name, "Sends")) {
            if (sends) return nullptr;
            sends = node;
        }
    }
    if (!sends) return nullptr;
    const int slotCount = slot<Count>(sends, 10)(sends);
    return slotCount > wanted && slotCount <= 8 ? slot<Child>(sends, 11)(sends, wanted) : nullptr;
}
static bool p0MixerSendPosition(BridgeUnknown* parameter, void* send) {
    auto read = [](uintptr_t address, void* out, size_t length) {
        return nativeWindowContextRead(address, out, length);
    };
    return mixer_send_position::qualified((uintptr_t)GetModuleHandleW(nullptr), (uintptr_t)parameter, (uintptr_t)send, read);
}

#include "mixer-field-cas.inc"

#include "mixer-solo-operation.inc"
