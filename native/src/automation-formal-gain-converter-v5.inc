// Formal DAWproject importer converter route. No handwritten gain/db formula.
static const UID automationGainConverterServiceIIDV5={0xa3,0xd8,0x7c,0x23,0x22,0xd4,0xe4,0x43,0x84,0x18,0x7a,0x03,0x46,0x60,0xff,0x4e};
static const UID automationNativeSettingsIIDV5={0x8a,0xcb,0x60,0x7f,0x78,0xb7,0xb5,0x4b,0x94,0x65,0xfb,0xb7,0xf9,0xcc,0xc8,0x27};
static const UID automationConverterConfigValueIIDV5={0x1a,0xcb,0xdd,0x4d,0x37,0x67,0xa2,0x4d,0xb9,0x3e,0xab,0x59,0xc2,0x78,0x7a,0xf8};
// READING THE OBSERVED METHOD RVA INSTEAD OF ONLY SAYING "mismatch". `automationMethodRvaV2`
// returns a bare bool, so a profile mismatch used to produce one named refusal and nothing else -
// which turns "relocate four method addresses" into a guessing game. This sibling returns what the
// slot actually holds, as an RVA, so the refusal can carry the four numbers and the next capture
// can be checked against the binary instead of guessed. It reports 0 when the read itself fails.
static uintptr_t automationObservedMethodRvaV5(void*obj,int index,uintptr_t base){
 uintptr_t vt=0,fn=0;if(!obj||!readableNative(obj,8))return 0;memcpy(&vt,obj,8);
 if(!vt||!readableNative((void*)(vt+index*8),8))return 0;memcpy(&fn,(void*)(vt+index*8),8);
 return fn>=base&&fn-base<0x10000000?fn-base:0;
}
struct AutomationGainConverterV5 {
 BridgeUnknown*service=nullptr;int mode=0;double observedSetting=0;bool configRead=false,hostDefault=true;
 // Diagnostic only: filled before a profile check can fail, so the refusal can say what it saw.
 uintptr_t observedServiceSlot3=0,observedServiceSlot4=0,observedSettingsSlot6=0,observedValueSlot3=0;int profileStage=0;
 ~AutomationGainConverterV5(){if(service)service->release();}
 AutomationGainConverterV5()=default;AutomationGainConverterV5(const AutomationGainConverterV5&)=delete;
 AutomationGainConverterV5&operator=(const AutomationGainConverterV5&)=delete;
};
static void automationApplyConverterSettingV5(AutomationGainConverterV5&out,bool success,double setting){
 out.mode=0;out.hostDefault=true;out.configRead=success&&std::isfinite(setting);out.observedSetting=out.configRead?setting:0;
 if(out.configRead&&setting==2.0){out.mode=0;out.hostDefault=false;}else if(out.configRead&&setting==4.0){out.mode=1;out.hostDefault=false;}
}
static const char*automationResolveGainConverterV5(void*broker,uintptr_t base,AutomationGainConverterV5&out){
 if(!broker||out.service||!automationLaneProfileVerified())return "automation_converter_context_invalid";
 using Lookup=Result(*)(void*,const unsigned char*,void**);
 if(slot<Lookup>(broker,3)(broker,automationGainConverterServiceIIDV5,(void**)&out.service)!=OK||!out.service)return "automation_converter_service_unavailable";
 out.observedServiceSlot3=automationObservedMethodRvaV5(out.service,3,base);
 out.observedServiceSlot4=automationObservedMethodRvaV5(out.service,4,base);out.profileStage=1;
 if(out.observedServiceSlot3!=0x44edd30||out.observedServiceSlot4!=0x44edf00)return "automation_converter_service_profile_mismatch";
 BridgeUnknown*settings=nullptr,*value=nullptr;const char*error=nullptr;
 if(slot<Lookup>(broker,3)(broker,automationNativeSettingsIIDV5,(void**)&settings)!=OK||!settings)error=nullptr;
 else if((out.observedSettingsSlot6=automationObservedMethodRvaV5(settings,6,base))!=0x3396820){out.profileStage=2;error="automation_converter_settings_profile_mismatch";}
 else {using Find=BridgeUnknown*(*)(void*,const char*,int);auto borrowed=slot<Find>(settings,6)(settings,"VST Mixer",0);
  if(!borrowed||borrowed->query(automationConverterConfigValueIIDV5,(void**)&value)!=OK||!value)error=nullptr;
  else if((out.observedValueSlot3=automationObservedMethodRvaV5(value,3,base))!=0x35d62e0){out.profileStage=3;error="automation_converter_configuration_profile_mismatch";}
  else {using Get=Result(*)(void*,double*);double setting=0;if(slot<Get>(value,3)(value,&setting)!=OK||!std::isfinite(setting))error=nullptr;
   else {automationApplyConverterSettingV5(out,true,setting);}}
 }
 if(value)value->release();if(settings)settings->release();return error;
}
static bool automationLinearGainToNativeV5(AutomationGainConverterV5&converter,uintptr_t base,double linearGain,float&out){
 if(!converter.service||converter.mode<0||converter.mode>1||!std::isfinite(linearGain)||linearGain<0||!automationMethodRvaV2(converter.service,3,base,0x44edd30))return false;
 using Convert=double(*)(void*,double,int,bool);double result=slot<Convert>(converter.service,3)(converter.service,linearGain,converter.mode,true);
 if(!std::isfinite(result))return false;out=(float)result;return std::isfinite(out);
}

static bool automationNativeToLinearGainV5(AutomationGainConverterV5&converter,uintptr_t base,float nativeValue,double&out){
 if(!converter.service||converter.mode<0||converter.mode>1||!std::isfinite(nativeValue)||!automationMethodRvaV2(converter.service,4,base,0x44edf00))return false;
 using Convert=double(*)(void*,double,int);out=slot<Convert>(converter.service,4)(converter.service,(double)nativeValue,converter.mode);return std::isfinite(out)&&out>=0;
}
// Reference values come from a native automation fixture.
// This is a service roundtrip observation, not a claim about the currently active project's points.
static void inspectAutomationGainConverterV5(FILE*f,void*broker){
 AutomationGainConverterV5 converter;auto base=(uintptr_t)GetModuleHandleW(nullptr);auto error=automationResolveGainConverterV5(broker,base,converter);
 if(error){fprintf(f,"\"profile_stage\":%d,\"observed_service_slot3_rva\":\"%llx\",\"observed_service_slot4_rva\":\"%llx\",\"observed_settings_slot6_rva\":\"%llx\",\"observed_value_slot3_rva\":\"%llx\",\"pinned_service_slot3_rva\":\"44365e0\",\"pinned_service_slot4_rva\":\"44367b0\",\"pinned_settings_slot6_rva\":\"3346530\",\"pinned_value_slot3_rva\":\"3585af0\",",converter.profileStage,(unsigned long long)converter.observedServiceSlot3,(unsigned long long)converter.observedServiceSlot4,(unsigned long long)converter.observedSettingsSlot6,(unsigned long long)converter.observedValueSlot3);controlError(f,error);return;}
 const double expected[]={1.0,0.682097,0.682097,0.311274,0.311274,0.79638,0.79638,0.464989,0.464989};
 fputs("\"ok\":true,\"read_only_project\":true,\"source\":\"formal_converter_service_reference_roundtrip\",",f);
 fprintf(f,"\"configuration_read\":%s,\"mode_source\":\"%s\",\"configuration_value\":",converter.configRead?"true":"false",converter.hostDefault?"host_default":"setting");if(converter.configRead)fprintf(f,"%.17g",converter.observedSetting);else fputs("null",f);fprintf(f,",\"converter_mode\":%d,\"reference_points\":[",converter.mode);
 for(unsigned i=0;i<sizeof(expected)/sizeof(expected[0]);++i){if(i)fputc(',',f);float nativeValue=0;double linear=0;bool forward=automationLinearGainToNativeV5(converter,base,expected[i],nativeValue);bool inverse=forward&&automationNativeToLinearGainV5(converter,base,nativeValue,linear);
  fprintf(f,"{\"index\":%u,\"reference_xml_linear_gain\":%.17g,\"forward_native_float\":",i,expected[i]);if(forward)fprintf(f,"%.9g",(double)nativeValue);else fputs("null",f);fputs(",\"inverse_linear_gain\":",f);if(inverse)fprintf(f,"%.17g",linear);else fputs("null",f);fprintf(f,",\"roundtrip_absolute_error\":");if(inverse)fprintf(f,"%.17g",fabs(linear-expected[i]));else fputs("null",f);fputc('}',f);
 }
 fputs("],\"active_project_point_join_verified\":false,\"parameter_ID_join_verified\":false,\"time_unit_verified\":false,\"write_invoked\":false}",f);
}
