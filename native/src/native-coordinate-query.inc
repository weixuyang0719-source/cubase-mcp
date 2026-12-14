// Native-coordinate query only. Includes existing canonical parser/resolver above.
static void inspectMidiNativeCoordinate(FILE*f,const char*op){
 const char*prefix="inspect_midi_native_coordinate:";if(strncmp(op,prefix,strlen(prefix))){controlError(f,"invalid_native_coordinate_query");return;}
 const char*body=op+strlen(prefix);bool local=false;
 if(!strncmp(body,"space=part_local:",17)){local=true;body+=17;}
 else if(!strncmp(body,"space=project_absolute:",23)){body+=23;}
 else{controlError(f,"explicit_native_coordinate_space_required");return;}
 std::string parsed="inspect_midi_time_canonicalization:";parsed+=body;
 TimeCanonicalRequest req;if(!parseTimeCanonicalRequest(parsed.c_str(),req)||req.hasDuration){controlError(f,"native_query_requires_start_only_no_seconds_duration");return;}
 MidiNoteReadArgument options;if(!midiNoteReadArgument(req.partArgument,&options)||!options.hasPartId||!options.hasPartPath){controlError(f,"exact_Part_ID_and_path_required");return;}
 BridgeUnknown*project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
 MidiCensusFind find;if(!midiNoteTimeResolve(project,options,find)){releaseMidiCensusFind(find);project->release();controlError(f,"fresh_part_resolution_failed");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto cp=probeMidiTimeContext(find.partContext,host);
 if(cp.error){releaseMidiCensusFind(find);project->release();controlError(f,cp.error);return;}
 auto r=queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,cp.primary_id,(uintptr_t)host,timeSnapshotCandidateImageSize(host),req.start,nativeTimeVerifiedCalls((uintptr_t)host),local?NativeTimeInput::PartLocalNative:NativeTimeInput::AbsoluteNative);
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"event_setter_called\":false,\"history_command_submitted\":false,\"query_cache_maintenance_allowed\":true,\"requested_native\":%.17g,\"coordinate_space\":",r.available?"true":"false",req.start);jsonString(f,local?"part_local":"project_absolute");
 if(r.available)fprintf(f,",\"native_absolute_coordinate\":%.17g,\"native_context_local_coordinate\":%.17g,\"context_origin_native\":%.17g,\"project_seconds\":%.17g,\"returned_native_absolute\":%.17g,\"native_roundtrip_delta\":%.17g,\"native_roundtrip_exact\":%s",r.native,r.contextLocalNative,r.contextOriginNative,r.seconds,r.secondNative,r.secondNative-r.native,r.secondNative==r.native?"true":"false");
 fputs(",\"error\":",f);jsonString(f,r.error);emitMidiPartResolution(f,find);fputs(",\"quarter_BBT_identity_proven\":false,\"write_permission\":false}",f);
 releaseMidiCensusFind(find);project->release();
}


// One queued host dispatch, one fresh exact Part resolution, bounded native mapper calls.
// Read-only cache maintenance is permitted; no event setter or history transaction.
struct NativeCoordinateBatchRequest {
 TimeCanonicalRequest selector; std::vector<double> values; int count=0; bool local=false;   // build 45: was values[64]
};
static bool parseNativeCoordinateBatch(const char*op,NativeCoordinateBatchRequest&r){
 const char*prefix="inspect_midi_native_coordinates:";
 if(!op||strncmp(op,prefix,strlen(prefix))||strlen(op)>=bridge_ceiling::kWireBytes)return false;
 const char*body=op+strlen(prefix);
 if(!strncmp(body,"space=part_local:",17)){r.local=true;body+=17;}
 else if(!strncmp(body,"space=project_absolute:",23))body+=23;
 else return false;
 const char*split=strstr(body,":values=");if(!split||strchr(split+8,':'))return false;
 const std::string select(body,(size_t)(split-body));
 const char*v=split+8;if(!*v)return false;
 while(*v){
  if(r.count>=bridge_ceiling::kRequestItems)return false;const char*end=strchr(v,',');if(!end)end=v+strlen(v);
  if(end==v||end-v>=128)return false;
  std::string wire="inspect_midi_time_canonicalization:"+select+":start="+std::string(v,(size_t)(end-v));
  TimeCanonicalRequest one;if(!parseTimeCanonicalRequest(wire.c_str(),one)||one.hasDuration)return false;
  if(!r.count)r.selector=one;r.values.push_back(one.start);++r.count;
  if(!*end)break;v=end+1;if(!*v)return false;
 }
 return r.count>0;
}
static void emitNativeCoordinateBatchRow(FILE*f,const NativeTimeRoundtrip&r,double requested){
 fprintf(f,"{\"ok\":%s,\"requested_native\":%.17g",r.available?"true":"false",requested);
 if(r.available)fprintf(f,",\"native_absolute_coordinate\":%.17g,\"native_context_local_coordinate\":%.17g,\"context_origin_native\":%.17g,\"project_seconds\":%.17g,\"returned_native_absolute\":%.17g,\"native_roundtrip_delta\":%.17g,\"native_roundtrip_exact\":%s",r.native,r.contextLocalNative,r.contextOriginNative,r.seconds,r.secondNative,r.secondNative-r.native,r.secondNative==r.native?"true":"false");
 fputs(",\"error\":",f);jsonString(f,r.error);fputc('}',f);
}
static void inspectMidiNativeCoordinates(FILE*f,const char*op){
 NativeCoordinateBatchRequest req;if(!parseNativeCoordinateBatch(op,req)){controlError(f,"invalid_native_coordinate_batch");return;}
 MidiNoteReadArgument options;
 if(!midiNoteReadArgument(req.selector.partArgument,&options)||!options.hasPartId||!options.hasPartPath){controlError(f,"exact_Part_ID_and_path_required");return;}
 BridgeUnknown*project=currentProjectOwned();if(!project){controlError(f,"no_current_project");return;}
 MidiCensusFind find;if(!midiNoteTimeResolve(project,options,find)){releaseMidiCensusFind(find);project->release();controlError(f,"fresh_part_resolution_failed");return;}
 auto host=(const unsigned char*)GetModuleHandleW(nullptr);auto cp=probeMidiTimeContext(find.partContext,host);
 if(cp.error){releaseMidiCensusFind(find);project->release();controlError(f,cp.error);return;}
 // build 52 (HIGH, build-50 crash 0xC0000409 at ~4,000 values): was `NativeTimeRoundtrip rows[64]` filled up to req.count
 // (parser ceiling 1,048,576) -> stack overrun. Rows now live in dynamic storage sized from the parsed count.
 std::vector<NativeTimeRoundtrip> rows;rows.reserve((size_t)req.count);int done=0;bool ok=true;const char*error=nullptr;
 const auto input=req.local?NativeTimeInput::PartLocalNative:NativeTimeInput::AbsoluteNative;
 const size_t imageSize=timeSnapshotCandidateImageSize(host);const auto calls=nativeTimeVerifiedCalls((uintptr_t)host);
 auto query=[&](double v){return queryVerifiedNativeTimeRoundtrip(nullptr,timeSnapshotCandidateRead,cp.primary_id,(uintptr_t)host,imageSize,v,calls,input);};
 // Build 53 (A5, live d52: ~5.5 ms per value, 4,000 values froze the UI 22 s): every value re-ran the mapping-code pins,
 // a corrected time snapshot read and the tempo-owner profile reads, each through an uncached VirtualQuery. Now: ONE
 // read stretch; the first value takes the full verified query (unchanged); the context is qualified once
 // (NativeTimeContextReadScope: the same pins + snapshot) and every further value is the static tempo-map conversion
 // only (toScalar / fromScalar on the qualified map: in-process math, no host dispatch). The capture is closed by
 // revalidate() (snapshot + first tempo position unchanged) and by the existing final anchor check (a full query).
 bool fastPath=false;
 // build 54: the whole cached window under SEH: a fault is a clean refusal, never a crash
 auto window=[&]{
  NativeRegionCacheScope stretch;NativeTimeReadProfile codeProfile;NativeTimeContextReadScope scope(imageSize);
  for(int i=0;i<req.count;++i){
   if(i==0)rows.push_back(query(req.values[0]));
   else{
    if(i==1){fastPath=scope.qualify(nullptr,timeSnapshotCandidateRead,cp.primary_id,(uintptr_t)host,calls,&codeProfile);
     if(fastPath&&scope.snapshot.origin.coordinate!=rows[0].contextOriginNative)fastPath=false;}
    rows.push_back(fastPath?scope.queryNative(req.values[i],input):query(req.values[i]));
   }
   ++done;
   if(!rows[i].available){ok=false;error=rows[i].error;break;}
   if(i&&rows[i].contextOriginNative!=rows[0].contextOriginNative){ok=false;error="batch_part_origin_changed";break;}
  }
  if(ok&&fastPath&&!scope.revalidate()){ok=false;error=scope.error?scope.error:"retained_time_context_changed_during_read_capture";}
 };
 if(!nativeGuardedWindow(window,"inspect_midi_native_coordinates")){ok=false;error="host_fault_during_cached_read_window_nothing_submitted";done=(int)rows.size();}
 bool anchorStable=false,projectStable=false;
 if(ok){
  auto anchor=query(req.values[0]);
  anchorStable=anchor.available&&anchor.contextOriginNative==rows[0].contextOriginNative&&anchor.native==rows[0].native&&anchor.seconds==rows[0].seconds&&anchor.secondNative==rows[0].secondNative;
  if(!anchorStable){ok=false;error="batch_anchor_changed_or_unavailable";}
 }
 BridgeUnknown*after=currentProjectOwned();projectStable=after&&after==project;if(after)after->release();
 if(!projectStable){ok=false;error="batch_current_project_changed";}
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"event_setter_called\":false,\"history_command_submitted\":false,\"query_cache_maintenance_allowed\":true,\"coordinate_space\":",ok?"true":"false");jsonString(f,req.local?"part_local":"project_absolute");
 fprintf(f,",\"requested_count\":%d,\"processed_count\":%d,\"native_dispatch_count\":1,\"anchor_unchanged\":%s,\"current_project_unchanged\":%s,\"conversion_path\":\"%s\",\"results\":[",req.count,done,anchorStable?"true":"false",projectStable?"true":"false",fastPath?"first_verified_then_qualified_context_revalidated":"verified_query_per_value");
 for(int i=0;i<done;++i){if(i)fputc(',',f);emitNativeCoordinateBatchRow(f,rows[i],req.values[i]);}
 fputs("],\"error\":",f);jsonString(f,error);emitMidiPartResolution(f,find);
 fputs(",\"write_permission\":false,\"atomic_snapshot\":false,\"freshness\":\"one_host_dispatch_same_Part_context_with_origin_and_final_anchor_checks_not_global_edit_lock\"}",f);
 releaseMidiCensusFind(find);project->release();
}
