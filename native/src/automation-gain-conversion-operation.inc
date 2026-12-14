static void convertAutomationVolumeValues(FILE*f,const char*arg){
 if(!arg||strncmp(arg,"direction=",10)){controlError(f,"invalid_gain_conversion_request");return;}
 const char*values=strstr(arg+10,":values=");bool nativeToLinear=false;
 if(!values){controlError(f,"invalid_gain_conversion_request");return;}
 size_t n=(size_t)(values-(arg+10));
 if(n==16&&! compat_pins::compare(arg+10,"native_to_linear",16))nativeToLinear=true;
 else if(n!=16|| compat_pins::compare(arg+10,"linear_to_native",16)){controlError(f,"invalid_gain_conversion_direction");return;}
 // build 52: was double source[16] / bool success[16] / double output[16],stored[16] with a 16-value refusal; now dynamic up to the request ceiling
 std::vector<double> source;int count=0;const char*cursor=values+8;
 while(*cursor){if(count>=bridge_ceiling::kRequestItems){controlError(f,"gain_conversion_values_exceed_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT);return;}const char*end=strchr(cursor,',');if(!end)end=cursor+strlen(cursor);source.push_back(0.0);if(!parseRawDouble(cursor,end,&source[count])||!std::isfinite(source[count])||(!nativeToLinear&&source[count]<0)){controlError(f,"invalid_gain_conversion_value");return;}++count;if(!*end)break;cursor=end+1;if(!*cursor){controlError(f,"invalid_gain_conversion_value");return;}}
 if(!count){controlError(f,"gain_conversion_values_required");return;}
 AutomationGainConverterV5 converter;auto base=(uintptr_t)GetModuleHandleW(nullptr);auto error=automationResolveGainConverterV5(liveBroker,base,converter);if(error){controlError(f,error);return;}
 std::vector<char> success((size_t)count,0);bool all=true;std::vector<double> output((size_t)count,0.0),stored((size_t)count,0.0);
 for(int i=0;i<count;++i){float native=(float)source[i];if(nativeToLinear){stored[i]=(double)native;success[i]=std::isfinite(native)&&automationNativeToLinearGainV5(converter,base,native,output[i]);}else{success[i]=automationLinearGainToNativeV5(converter,base,source[i],native)?1:0;output[i]=(double)native;stored[i]=(double)native;}all=all&&success[i];}
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"write_invoked\":false,\"configuration_read\":%s,\"mode_source\":\"%s\",\"configuration_value\":",all?"true":"false",converter.configRead?"true":"false",converter.hostDefault?"host_default":"setting");if(converter.configRead)fprintf(f,"%.17g",converter.observedSetting);else fputs("null",f);fprintf(f,",\"converter_mode\":%d,\"direction\":",converter.mode);jsonString(f,nativeToLinear?"native_to_linear":"linear_to_native");fputs(",\"rows\":[",f);
 for(int i=0;i<count;++i){if(i)fputc(',',f);fprintf(f,"{\"index\":%d,\"input\":%.17g,\"converted\":",i,source[i]);if(success[i])fprintf(f,"%.17g",output[i]);else fputs("null",f);fputs(",\"native_storage_float\":",f);if(std::isfinite(stored[i]))fprintf(f,"%.17g",stored[i]);else fputs("null",f);fprintf(f,",\"conversion_succeeded\":%s}",success[i]?"true":"false");}fputs("],\"parameter_owner_join_verified\":false,\"time_unit_verified\":false}",f);
}
