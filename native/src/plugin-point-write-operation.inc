#pragma once
#include "plugin-point-write-backend.hpp"
#include "p0_channel_automation_curve_wire.hpp"
struct PpxWire {MixerAutomationBindingRequest selector;PpxRequest edit;uint64_t loadReceipt=0;};
static bool ppxParse(const char*op,bool edit,PpxWire&r){const char*prefix=edit?"edit_plugin_automation_points:":"preview_plugin_automation_points:";size_t n=strlen(prefix);if(!op||strncmp(op,prefix,n)||strlen(op)>=size_t(bridge_ceiling::kWireBytes))return false;const char*tail=strstr(op+n,":load_receipt=");if(!tail)return false;std::string bindingWire(op+n,tail);if(!mixerAutomationBindingParse(bindingWire.c_str(),r.selector,true)||!r.selector.observeIdentity||(r.selector.inserts&&r.selector.target.child)||r.selector.offset!=0||r.selector.limit!=1)return false;
 char bindingCanonical[512];snprintf(bindingCanonical,sizeof(bindingCanonical),"inspect_mixer_automation_parameter_bindings:%llx-%u:section=%s:slot=%d:child=%d:offset=0:limit=1:parameter_id=%u",r.selector.target.epoch,r.selector.target.serial,mixerParameterSection(r.selector),r.selector.target.slot,r.selector.target.child,r.selector.parameterID);if(bindingWire!=bindingCanonical)return false;
 unsigned long long load=0,root=0,lane=0,descriptor=0,frame=0;unsigned pid=0;int used=0;if(edit){char units[16]={};if(sscanf(tail,":load_receipt=%llu:expected_pid=%u:expected_root=%llx:expected_lane=%llx:expected_descriptor=%llx:expected_frame=%llx:time_unit=project_seconds:value_unit=%15[A-Za-z_]:edits=%n",&load,&pid,&root,&lane,&descriptor,&frame,units,&used)!=7||!used)return false;
  /* build 53: value_unit=SDK_normalized | step_index | option_text */ if(!strcmp(units,"SDK_normalized"))r.edit.valueUnit=PpxNormalized;else if(!strcmp(units,"step_index"))r.edit.valueUnit=PpxStepIndex;else if(!strcmp(units,"option_text"))r.edit.valueUnit=PpxOptionText;else return false;}else{if(sscanf(tail,":load_receipt=%llu:expected_pid=%u:expected_root=%llx%n",&load,&pid,&root,&used)!=3||!used||tail[used])return false;}
 if(!pid||!root||(!r.selector.inserts&&load))return false;r.loadReceipt=load;r.edit.expectedPid=pid;r.edit.expectedRoot=root;r.edit.expectedLane=lane;r.edit.expectedDescriptor=descriptor;r.edit.expectedFrame=frame;
 char expected[320];if(edit)snprintf(expected,sizeof(expected),":load_receipt=%llu:expected_pid=%u:expected_root=%llx:expected_lane=%llx:expected_descriptor=%llx:expected_frame=%llx:time_unit=project_seconds:value_unit=%s:edits=",load,pid,root,lane,descriptor,frame,ppxValueUnitName(r.edit.valueUnit));else snprintf(expected,sizeof(expected),":load_receipt=%llu:expected_pid=%u:expected_root=%llx",load,pid,root);if(strncmp(tail,expected,strlen(expected))||size_t(used)!=strlen(expected))return false;
 if(edit){const char*at=tail+used;while(*at){if(r.edit.edits.size()==size_t(bridge_ceiling::kRequestItems))return false;const char*end=strchr(at,'|');if(!end)end=at+strlen(at);std::string text(at,end);PpxSpec s;unsigned long long id=0,t=0,v=0;int consumed=0;
   if(r.edit.valueUnit==PpxOptionText){
    /* build 53: option_text row = action,id,time_bits,<UTF-8 option name as lowercase hex, at most 128 bytes; empty for time/remove> */
    if(sscanf(text.c_str(),"%d,%llx,%llx,%n",&s.action,&id,&t,&consumed)!=3||!consumed)return false;const std::string hex=text.substr((size_t)consumed);if(hex.size()%2||hex.size()>256)return false;
    for(size_t k=0;k<hex.size();k+=2){auto d=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};int hi=d(hex[k]),lo=d(hex[k+1]);if(hi<0||lo<0||(hi==0&&lo==0))return false;s.option.push_back(char(hi*16+lo));}
    char head[96];snprintf(head,sizeof(head),"%d,%llx,%016llx,",s.action,id,t);if(text.compare(0,(size_t)consumed,head)!=0)return false;
    const bool writes=s.action==1||s.action==2||s.action==4;if(writes==s.option.empty())return false;
   }else{
    if(sscanf(text.c_str(),"%d,%llx,%llx,%llx%n",&s.action,&id,&t,&v,&consumed)!=4||text[consumed])return false;char canonical[128];snprintf(canonical,sizeof(canonical),"%d,%llx,%016llx,%016llx",s.action,id,t,v);if(text!=canonical)return false;
    if(r.edit.valueUnit==PpxStepIndex){double k=0;memcpy(&k,&v,8);const bool writes=s.action==1||s.action==2||s.action==4;if(writes){if(!std::isfinite(k)||k<0||k>1000000||std::floor(k)!=k)return false;s.stepIndex=int(k);}else if(v)return false;v=0;}
   }
   s.id=id;memcpy(&s.time,&t,8);if(r.edit.valueUnit==PpxNormalized)memcpy(&s.normalized,&v,8);r.edit.edits.push_back(s);if(!*end)break;at=end+1;if(!*at)return false;}if(ppxValidate(r.edit))return false;}
 return true;}
// Build 53: stepped parameters also read back as step_index + display_text (the plug-in's own string for k/N); every
// row of a qualified project-seconds lane also carries project_tick (one tempo-map read per frame).
static void ppxEmitRows(FILE* out, const ApxFrame& frame, const PluginLaneValueCodec& codec, void* controller = nullptr, uint32_t parameterId = 0) {
    std::vector<double> ticks;
    if (!frame.rows.empty()) { std::vector<double> secs; try { for (auto& r : frame.rows) secs.push_back(r.time); } catch (...) { secs.clear(); } if (secs.size() != frame.rows.size() || !positionSecondsToTicks(secs, ticks)) ticks.clear(); }
    using namespace p0_channel_automation_curve;
    const auto base = uintptr_t(GetModuleHandleW(nullptr));
    fputc('[', out);
    for (size_t index = 0; index < frame.rows.size(); ++index) {
        const auto& row = frame.rows[index];
        float normalized = 0;
        bool decoded = pluginLaneContinuousDecode(codec.minimum, codec.maximum, row.value, normalized);
        if (index) fputc(',', out);
        fprintf(out, "{\"point_id\":\"%llx\",\"project_seconds\":%.17g,\"native_float_value\":%.9g,\"SDK_normalized\":",
                (unsigned long long)row.id, row.time, double(row.value));
        if (decoded) fprintf(out, "%.17g", double(normalized));
        else fputs("null", out);
        fprintf(out, ",\"native_flags\":%u,\"property_store\":\"%llx\",\"shape_kind\":%d,"
                     "\"shape_vtable\":\"%llx\",\"interpolator_vtable\":\"%llx\","
                     "\"shape_xyw\":[%.9g,%.9g,%.9g],\"curve_shape\":",
                row.flags, (unsigned long long)row.propertyStore, row.shape, (unsigned long long)row.shapeVT,
                (unsigned long long)row.interpolatorVT, double(row.xyw[0]), double(row.xyw[1]), double(row.xyw[2]));
        const int kind = observedKind(row, base);
        jsonString(out, kind < 0 ? nullptr : shapeName(Shape(kind)));
        if (index < ticks.size() && std::isfinite(ticks[index])) fprintf(out, ",\"project_tick\":%.17g", ticks[index]);
        if (codec.stepCount > 0) {
            int step = -1; const bool stepped = pluginLaneStepDecode(codec.minimum, codec.maximum, codec.stepCount, row.value, step);
            fputs(",\"step_index\":", out); if (stepped) fprintf(out, "%d", step); else fputs("null", out);
            fputs(",\"display_text\":", out);
            char16_t text[129] = {};
            if (stepped && controller && plugin_parameter_values::gString(controller, parameterId, double(step) / double(codec.stepCount), text) == 0) { text[128] = 0; plugin_parameter_values::text16(out, text); }
            else fputs("null", out);
        }
        fputc('}', out);
    }
    fputc(']', out);
}
static void pluginPointWriteOperation(FILE*f,void*channels,uint64_t request,const char*op,bool profile,bool gui){bool edit=op&&!strncmp(op,"edit_plugin_automation_points:",30);PpxWire wire;if(!ppxParse(op,edit,wire)){controlError(f,"canonical_explicit_plugin_point_scope_units_and_edits_required");return;}if(!profile||!gui||wire.edit.expectedPid!=GetCurrentProcessId()||!apxPointNativeBinary((const unsigned char*)GetModuleHandleW(nullptr))){controlError(f,"plugin_point_GUI_source_profile_and_fresh_PID_required");return;}auto scope=std::make_shared<PluginPointBinding>();if(!scope->resolve(channels,wire.selector,wire.edit.expectedRoot,wire.loadReceipt)){fprintf(f,"\"ok\":false,\"submitted\":false,\"read_only\":%s,\"error\":",edit?"false":"true");jsonString(f,scope->error);fprintf(f,",\"lane_context_observed\":%s,\"context_primary_token\":\"%llx\",\"context_owner_token\":\"%llx\",\"writer_available\":false}",scope->context?"true":"false",(unsigned long long)scope->contextPrimary,(unsigned long long)scope->contextOwner);return;}
 fprintf(f,"\"section\":\"%s\",\"slot\":%d,\"child\":%d,",mixerParameterSection(wire.selector),wire.selector.target.slot,wire.selector.target.child);if(!edit){ApxFrame a,b;bool read=scope->capture(a)&&scope->capture(b)&&apxFrameEqual(a,b);fprintf(f,"\"ok\":%s,\"automation_read_write_policy\":\"preserve_no_explicit_toggle\",\"automation_read_write_setter_called\":false,\"read_only\":true,\"complete\":%s,\"two_complete_frames_identical\":%s,\"existing_lane_only\":true,\"lane_generic\":\"%llx\",\"descriptor_canonical\":\"%llx\",\"expected_frame\":\"%llx\",\"time_unit\":\"project_seconds\",\"value_unit\":\"SDK_normalized\",\"native_value_domain\":\"%s\",\"step_count\":%d,\"native_min\":%.9g,\"native_max\":%.9g,\"seconds_mapping_source\":\"formal_MEditContext_313d390_kind1_scale1_and_point_315e8f0_315e9a0\",\"parameter_count\":%zu,\"parameter_id\":%u,\"owner_identity\":\"%llx\",\"collection_identity\":\"%llx\",\"node_identity\":\"%llx\",\"controller_identity\":\"%llx\",\"points\":",read?"true":"false",read?"true":"false",read?"true":"false",(unsigned long long)scope->lane,(unsigned long long)scope->descriptor,(unsigned long long)(read?ppxStateToken(a,*scope):0),scope->codec.stepCount>0?"stepped_parameter_float_measured_linear_range":scope->codec.minimum==0&&scope->codec.maximum==32767?"continuous_parameter_float_0_32767":"continuous_parameter_float_measured_linear_range",scope->codec.stepCount,(double)scope->codec.minimum,(double)scope->codec.maximum,scope->parameters.rows.size(),wire.selector.parameterID,(unsigned long long)(uintptr_t)scope->owner,(unsigned long long)(uintptr_t)scope->collectionCanonical,(unsigned long long)(uintptr_t)scope->target.nodeIdentity,(unsigned long long)(uintptr_t)scope->target.controllerIdentity);ppxEmitRows(f,a,scope->codec,(void*)scope->target.controller,wire.selector.parameterID);fputs(",\"error\":",f);jsonString(f,read?nullptr:scope->error?scope->error:"plugin_point_complete_frame_unstable");fputc('}',f);return;}
 PluginPointBackend backend(request,scope);auto result=apxRunWithValidator(backend,wire.edit,ppxValidate);fprintf(f,"\"ok\":%s,\"no_op\":%s,\"submitted\":%s,\"submit_count\":%d,\"queued_edits\":%d,\"precommit_unchanged\":%s,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"receipt_id\":%llu,\"receipt_process_id\":%lu,\"receipt_preserved\":%s,\"failed_effect_automatic_Undo_called\":false,\"original_plugin_load_receipt_consumed\":false,\"time_unit\":\"project_seconds\",\"value_unit\":\"%s\",\"continuous_only\":false,\"step_count\":%d,\"canonical_after_points\":",result.error?"false":"true",result.no_op?"true":"false",result.submitted?"true":"false",result.submitted?1:0,result.queued,result.precommit?"true":"false",result.owned?"true":"false",result.effect?"true":"false",result.readback?"true":"false",(unsigned long long)result.receipt,(unsigned long)GetCurrentProcessId(),result.receipt?"true":"false",ppxValueUnitName(wire.edit.valueUnit),scope->codec.stepCount);if(backend.afterOutput().complete)ppxEmitRows(f,backend.afterOutput(),scope->codec,(void*)scope->target.controller,wire.selector.parameterID);else if(result.no_op)ppxEmitRows(f,backend.beforeOutput(),scope->codec,(void*)scope->target.controller,wire.selector.parameterID);else ppxEmitRows(f,ApxFrame{},scope->codec);fputs(",\"before_points\":",f);ppxEmitRows(f,backend.beforeOutput(),scope->codec,(void*)scope->target.controller,wire.selector.parameterID);fputs(",\"error\":",f);jsonString(f,result.error);if(result.take)bridge_edit::takeReplyFields(f,result.effect,result.takeUnchanged,false);automation_lane_display::emit(f, result, backend.project, backend.context.lane);fputs(",\"recovery\":\"use_exact_existing_automation_points_owned_receipt_controls_no_implicit_plugin_cleanup_or_lane_delete\",\"automation_read_write_policy\":\"preserve_no_explicit_toggle\",\"automation_read_write_setter_called\":false,\"target_current_value_may_follow_Read\":true,\"playback_or_persistence_verified\":false}",f);
}
