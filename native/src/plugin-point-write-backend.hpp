#pragma once
#include "bridge-edit-ambient.hpp"
#include "plugin-point-binding.hpp"
static uint64_t ppxStateToken(const ApxFrame&frame,const PluginPointBinding&scope){uint64_t h=ppxFrameToken(frame,(uintptr_t)scope.descriptor);auto add=[&](const void*p,size_t n){auto b=(const unsigned char*)p;while(n--){h^=*b++;h*=1099511628211ull;}};add(&scope.request.parameterID,sizeof(scope.request.parameterID));add(&scope.codec.minimum,sizeof(scope.codec.minimum));add(&scope.codec.maximum,sizeof(scope.codec.maximum));add(&scope.codec.nativeCurrent,sizeof(scope.codec.nativeCurrent));add(&scope.codec.normalizedCurrent,sizeof(scope.codec.normalizedCurrent));for(auto&r:scope.parameters.rows){add(&r.info.id,sizeof(r.info.id));add(r.info.title,sizeof(r.info.title));add(r.info.shortTitle,sizeof(r.info.shortTitle));add(r.info.units,sizeof(r.info.units));add(&r.info.stepCount,sizeof(r.info.stepCount));add(&r.info.unitId,sizeof(r.info.unitId));add(&r.info.flags,sizeof(r.info.flags));add(&r.info.defaultNormalizedValue,sizeof(r.info.defaultNormalizedValue));add(&r.value,sizeof(r.value));}return h?h:1;}
struct PluginPointBackend:ApxBackend {
 std::shared_ptr<PluginPointBinding>scope;PpxRequest pluginRequest;std::function<bool(BridgeUnknown*,BridgeUnknown*,uintptr_t,ApxFrame&)>preparedCapture;
 PluginPointBackend(uint64_t id,std::shared_ptr<PluginPointBinding>s):ApxBackend(id,s->owner),scope(std::move(s)){}
 const char*open(const PpxRequest&r){
  if(apxReceipt.valid)return "pending_automation_point_receipt_requires_resolution";if(r.expectedPid!=GetCurrentProcessId()||r.expectedRoot!=scope->rootIdentity)return "plugin_point_fresh_process_project_required";if(apxSerial==UINT64_MAX)return "automation_receipt_serial_exhausted";pluginRequest=r;project=currentProjectOwned();if(!project||project!=scope->project||!scope->stableProject())return "plugin_point_active_project_changed";
  history=checkedProjectHistory(project,&readError);if(!history||!epiHistoryProfile(history)||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))))return "plugin_point_known_idle_history_required";takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));auto old=bridge_edit::top<Entry>(history);if(old){prior=epiRetainHistoryEntry(old);if(!prior)return "plugin_point_prior_history_reference_unavailable";}
  if(!scope->capture(before,&beforeHeld))return scope->error;if(before.lane!=r.expectedLane||(uintptr_t)scope->descriptor!=r.expectedDescriptor||ppxStateToken(before,*scope)!=r.expectedFrame)return "plugin_point_before_frame_changed_no_queue";for(auto&p:before.rows)if(p.propertyStore)return "plugin_point_properties_need_complete_typed_writer";
  for(auto&e:r.edits)if(e.action!=1&&beforeIndex.find(before,e.id)<0)return "plugin_point_target_not_in_exact_lane";   /* build 53 (B7): hashed */
  context.canonical=scope->owner;context.canonical->addRef();context.collection=scope->collection;context.collection->addRef();context.lane=scope->lane;context.lane->addRef();context.rootContext=scope->rootContext;context.rootContext->addRef();context.context=scope->context;context.context->addRef();context.key=(int)scope->fields.key;
  if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit)return "automation_edit_aggregate_unavailable";if(!automationMethodRvaV2(edit,5,base,automation1530::aggregateAdd)||!automationMethodRvaV2(edit,6,base,automation1530::aggregateRemove)||slot<Result(*)(void*,int)>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,(const unsigned char*)base))return "automation_mode_zero_aggregate_profile_required";
  try{auto held=scope;preparedCapture=[held](BridgeUnknown*p,BridgeUnknown*o,uintptr_t b,ApxFrame&out){return p==held->project&&o==held->owner&&b==held->base&&held->capture(out,nullptr,false);};}catch(const std::bad_alloc&){return "plugin_point_receipt_resource_exhausted";}
  sizeFor(r.edits.size());swprintf_s(label,L"Codex plugin point edit %lu %llu %llu",GetCurrentProcessId(),request,(unsigned long long)++apxSerial);return nullptr;
 }
 const char*stage(int index,const PpxSpec&s){if(!slotOk(index))return "automation_point_slot_out_of_request_range";/* R91 */auto&out=canonical[index];if(s.action!=1){const int at=beforeIndex.find(before,s.id);if(at<0)return "plugin_point_target_not_in_exact_lane";out=before.rows[at];}if(s.action==1||s.action==3||s.action==4){if(auto error=makeDetached(index,s.time))return error;}if(s.action==1||s.action==2||s.action==4){if(auto e=encodeValue(s,out.value))return e;}return queueCanonical(index,s.action,s.id,s.time);}
 // Build 53 (stepped parameters): one value path for all parameter kinds. Continuous (step count 0): the SDK normalized
 // value as before. Stepped (step count N > 0): the step index k (given directly, found by option name among the
 // plug-in's own display strings for k/N, or derived from a normalized value by the VST 3 rule) is written as the
 // native value of k/N, and must read back as step k.
 // build 54 (Round 20 LOW): UTF-16 -> UTF-8 with surrogate pairs as ONE 4-byte sequence (was two 3-byte halves, so an
 // option name with a character outside the BMP never matched); a lone surrogate becomes U+FFFD.
 static std::string pluginPointUtf8(const char16_t*t,int cap){std::string u;for(int i=0;i<cap&&t[i];++i){unsigned c=t[i];
  if(c>=0xd800&&c<0xdc00&&i+1<cap&&t[i+1]>=0xdc00&&t[i+1]<0xe000){c=0x10000+((c-0xd800)<<10)+(unsigned(t[i+1])-0xdc00);++i;}
  else if(c>=0xd800&&c<0xe000)c=0xfffd;
  if(c<0x80)u.push_back(char(c));else if(c<0x800){u.push_back(char(0xc0|(c>>6)));u.push_back(char(0x80|(c&0x3f)));}
  else if(c<0x10000){u.push_back(char(0xe0|(c>>12)));u.push_back(char(0x80|((c>>6)&0x3f)));u.push_back(char(0x80|(c&0x3f)));}
  else{u.push_back(char(0xf0|(c>>18)));u.push_back(char(0x80|((c>>12)&0x3f)));u.push_back(char(0x80|((c>>6)&0x3f)));u.push_back(char(0x80|(c&0x3f)));}}return u;}
 std::vector<std::string>optionNames;bool optionNamesRead=false;
 const char*optionIndex(const std::string&name,int&index){
  const int32_t steps=scope->codec.stepCount;if(steps<=0)return "plugin_point_option_text_needs_a_stepped_parameter";if(steps>4096)return "plugin_point_option_text_step_count_above_4096";
  if(!optionNamesRead){optionNamesRead=true;optionNames.assign(size_t(steps)+1,std::string());
   void*ctl=(void*)scope->target.controller;const uint32_t pid=scope->request.parameterID;
   /* build 54 (Valhalla): a formatter that ignores the requested value (JUCE legacy parameter) gives every step the
      current text; the option names are then read by probing (set, read, restore -- plugin_parameter_values::ProbeSession).
      build 54.1 (R92 #7): this is an edit, so it may probe -- but only a parameter classifyProbe calls Needs (the same
      filters as resolve_plugin_parameter_display), only while the transport is stopped, capped at steps+1 sets (every
      step, including the last of a 4096-step parameter), restore retried once. Otherwise nothing is set: an Unsafe
      parameter refuses option text (use step_index), a playing transport refuses by name. */
   const plugin_parameter_values::ProbeVerdict verdict=plugin_parameter_values::classifyProbe(ctl,[&]{ControllerParameterInfo i=scope->binding.info;if(i.id!=pid){i=ControllerParameterInfo{};i.id=pid;i.stepCount=steps;}return i;}());   /* unknown info: flags 0 -> Unsafe if it ignores the value */
   if(verdict.need==plugin_parameter_values::ProbeNeed::Unsafe){optionNamesRead=false;return "plugin_point_option_text_needs_probe_unsafe_use_step_index";}
   const bool ignores=verdict.need==plugin_parameter_values::ProbeNeed::Needs;
   if(ignores){if(const char*refused=pluginProbeTransportRefusal()){optionNamesRead=false;return !strcmp(refused,"probe_refused_transport_playing_or_recording")?"plugin_point_option_probe_refused_transport_playing_or_recording":"plugin_point_option_probe_refused_transport_state_unreadable";}}
   plugin_parameter_values::ProbeCtx probeCtx;probeCtx.enabled=ignores;plugin_parameter_values::ProbeSession probe(ctl,pid,steps+1,&probeCtx);
   for(int32_t k=0;k<=steps;++k){char16_t text[129]={};const double nv=double(k)/double(steps);if((ignores?probe.text(nv,text):plugin_parameter_values::gString(ctl,pid,nv,text))!=0)continue;text[128]=0;std::string u=pluginPointUtf8(text,128);optionNames[size_t(k)]=u;}
   if(ignores&&!probe.finish())return "plugin_point_option_probe_restore_failed";}
  auto fold=[](std::string x){for(auto&c:x)if(c>='A'&&c<='Z')c=char(c-'A'+'a');return x;};
  int exact=-1,exactCount=0,folded=-1,foldedCount=0;const std::string want=fold(name);
  for(size_t k=0;k<optionNames.size();++k){if(optionNames[k].empty())continue;if(optionNames[k]==name){exact=int(k);++exactCount;}if(fold(optionNames[k])==want){folded=int(k);++foldedCount;}}
  if(exactCount==1){index=exact;return nullptr;}if(exactCount>1)return "plugin_point_option_text_matches_several_steps";
  if(foldedCount==1){index=folded;return nullptr;}return foldedCount>1?"plugin_point_option_text_matches_several_steps":"plugin_point_option_text_not_a_display_string_of_this_parameter";
 }
 const char*encodeValue(const PpxSpec&s,float&native){
  const auto&c=scope->codec;const int32_t steps=c.stepCount;
  if(pluginRequest.valueUnit==PpxNormalized&&steps<=0){float roundtrip=0;if(!pluginLaneContinuousEncode(c.minimum,c.maximum,s.normalized,native,roundtrip))return "plugin_point_continuous_normalized_codec_rejected";return nullptr;}
  if(steps<=0)return "plugin_point_step_index_or_option_text_needs_a_stepped_parameter";
  int k=-1;if(pluginRequest.valueUnit==PpxStepIndex)k=s.stepIndex;else if(pluginRequest.valueUnit==PpxOptionText){if(auto e=optionIndex(s.option,k))return e;}else k=pluginLaneStepOfNormalized(s.normalized,steps);
  if(k<0||k>steps)return "plugin_point_step_index_outside_0_to_step_count";double normalized=0;
  if(!pluginLaneStepEncode(c.minimum,c.maximum,steps,k,native,normalized))return "plugin_point_stepped_codec_rejected";int back=-1;if(!pluginLaneStepDecode(c.minimum,c.maximum,steps,native,back)||back!=k)return "plugin_point_stepped_value_does_not_read_back_as_its_step";
  return nullptr;
 }
 bool precommit(){return same()&&scope->stableProject()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==prior&&midiNoteTimeEditModeZero(edit,(const unsigned char*)base)&&scope->capture(queued)&&apxFrameEqual(before,queued)&&ppxStateToken(queued,*scope)==pluginRequest.expectedFrame&&apxBuildExpected(before,pluginRequest,canonical,expected);}
 bool noop(){return apxFrameEqual(before,expected);}
 bool readAfter(){return same()&&scope->capture(after,&afterHeld,false);}
 // Unknown partial effects must remain inspectable. Never auto-Undo a frame
 // whose unexpected changes might belong to another actor.
 bool recoverImmediately(){return false;}
 uint64_t storeReceipt(bool verified,bool read){auto n=ApxBackend::storeReceipt(verified,read);apxReceipt.capturePolicy.swap(preparedCapture);return n;}
 uint64_t rememberUnowned(){auto n=storeReceipt(false,false);apxReceipt.unowned=true;return n;}
};
