#pragma once
#include "bridge-edit-ambient.hpp"
#include "project-native-coordinate-core.hpp"
// Included after existing time_grid, activation runtime and project history readers.
// Same project tempo owner and verified map slots as timeGridHostMapperProbe.
// build 43 (d): one project-native coordinate -> project seconds, with the SAME pins as inspect_project_native_coordinates
// (fresh active registry, pinned tempo owner, verified map vtable and both mapper slots); converted twice, both
// conversions and the round trip must agree. Read only. Used by create_marker / edit_marker start|end_project_native.
static bool projectNativeToSeconds(unsigned long long root,double native,double&seconds,const char**why){
 using namespace project_native_coordinates;
 *why=nullptr;
 if(!std::isfinite(native)||std::fabs(native)>maximumNativeMagnitude){*why="project_native_value_outside_bridge_query_budget";return false;}
 NativeProjectActivationRuntime runtime;auto registry=runtime.snapshot();
 if(!registry.available||registry.busy||registry.blocked||registry.activeRoot!=root||runtime.brokerRoot()!=root||!runtime.brokerAvailable()){*why="project_native_fresh_active_registry_required";return false;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto owner=tempoMapFindOwner(h);
 struct Finish{TempoMapOwnerFind&o;~Finish(){releaseTempoMapOwnerFind(o);}}finish{owner};
 if(!owner.ok||owner.project!=root||!nativeTimeRoundtripBinary(nullptr,timeSnapshotCandidateRead,(uintptr_t)h)){*why="project_native_pinned_tempo_owner_required";return false;}
 void*vt=nullptr,*forward=nullptr,*inverse=nullptr;
 if(!nativePointerAt((void*)owner.map,0,&vt)||vt!=h+tempoOwnerMapVtableRva||!nativePointerAt(vt,0x30,&forward)||forward!=h+0x31dc850||!nativePointerAt(vt,0x28,&inverse)||inverse!=h+0x31dc430){*why="project_native_verified_mapper_slots_required";return false;}
 auto toSeconds=[&](double n){return ((NativeTimeCall)forward)((void*)owner.map,n);};
 auto toNative=[&](double s){return ((NativeTimeCall)inverse)((void*)owner.map,s);};
 const Row a=query(native,toSeconds,toNative),b=query(native,toSeconds,toNative);
 if(!same(a,b)||!std::isfinite(a.seconds)){*why="project_native_conversion_not_stable";return false;}
 // R32 (build 44): the round trip must agree, not only be computed
 if(!(std::fabs(a.delta)<=1e-9*(std::max)(1.0,std::fabs(native)))){*why="project_native_round_trip_disagrees";return false;}
 seconds=a.seconds;return true;
}
// build 45 (item 3): bar.beat[.tick] -> project-native coordinate, through the project's own time-signature events
// (the same walk and host arithmetic inspect_time_grid uses: event+0x48 is the BAR, units per bar = numerator *
// int(1920/denominator), PPQ 480). The signature list is read twice and must agree; the beat must exist in that bar's
// meter and the tick must lie inside the beat. Read only. Bar and beat are 1-based (bar 1 = project origin, no ruler
// offset applied).
static bool projectBarsBeatsToNative(unsigned long long root,long long bar,long long beat,long long tick,double&native,const char**why){
 *why=nullptr;
 if(bar<1||beat<1||tick<0||bar>100000000||beat>64){*why="bars_beats_outside_bridge_budget";return false;}
 NativeProjectActivationRuntime runtime;auto registry=runtime.snapshot();
 if(!registry.available||registry.busy||registry.blocked||registry.activeRoot!=root||runtime.brokerRoot()!=root||!runtime.brokerAvailable()){*why="bars_beats_fresh_active_registry_required";return false;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto owner=tempoMapFindOwner(h);
 struct Finish{TempoMapOwnerFind&o;~Finish(){releaseTempoMapOwnerFind(o);}}finish{owner};
 if(!owner.ok||owner.project!=root||!owner.projectClass){*why="bars_beats_pinned_project_required";return false;}
 static TimeGridSignature a,b;
 timeGridReadSignature(h,owner.projectClass,0,a);timeGridReadSignature(h,owner.projectClass,0,b);
 TimeSigStarts starts;
 if(!a.ok||!b.ok||a.count!=b.count||!timeGridSignatureNativeAnchors(a,starts)){*why=a.error?a.error:"bars_beats_complete_time_signature_list_required";return false;}
 for(int i=0;i<a.count;++i)if(a.events[i].position!=b.events[i].position||a.events[i].numerator!=b.events[i].numerator||a.events[i].denominator!=b.events[i].denominator){*why="bars_beats_time_signature_list_not_stable";return false;}
 int seg=0;for(int i=1;i<a.count;++i)if(a.events[i].position<=bar-1)seg=i;
 const auto&e=a.events[seg];
 const long long beatSpan=timeSigNativeUnitsPerFourQuarters/e.denominator,barSpan=timeGridHostUnitsPerBar(e.numerator,e.denominator);
 if(beat>e.numerator){*why="beat_exceeds_meter_of_that_bar";return false;}
 if(tick>=beatSpan){*why="tick_exceeds_beat_length";return false;}
 const long long barsInto=bar-1-e.position;
 if(barsInto<0||barsInto>(LLONG_MAX-starts[seg])/(barSpan>0?barSpan:1)){*why="bars_beats_unrepresentable";return false;}
 const long long n=starts[seg]+barsInto*barSpan+(beat-1)*beatSpan+tick;
 native=(double)n;return true;
}
static void inspectProjectNativeCoordinates(FILE*f,const char*arg){
 using namespace project_native_coordinates;Request req;
 if(!parse(arg,req)){controlError(f,"canonical_PID_root_values_native_or_s_seconds_or_b_bar_beat_tick_within_bridge_budget_required");return;}
 if(req.pid!=GetCurrentProcessId()){controlError(f,"project_native_PID_mismatch");return;}
 NativeProjectActivationRuntime runtime;auto registry=runtime.snapshot();auto broker=runtime.brokerRoot();
 if(!registry.available||registry.busy||registry.blocked||registry.activeRoot!=req.root||broker!=req.root||!runtime.brokerAvailable()){controlError(f,"project_native_fresh_active_registry_required");return;}
 auto h=(const unsigned char*)GetModuleHandleW(nullptr);auto owner=tempoMapFindOwner(h);
 auto finish=[&](){releaseTempoMapOwnerFind(owner);};
 if(!owner.ok||owner.project!=req.root||!nativeTimeRoundtripBinary(nullptr,timeSnapshotCandidateRead,(uintptr_t)h)){finish();controlError(f,"project_native_pinned_tempo_owner_required");return;}
 const char*error=nullptr;auto project=(BridgeUnknown*)owner.project;auto history=checkedProjectHistory(project,&error);
 if(!history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))){finish();controlError(f,"project_native_known_idle_history_required");return;}
 auto undo=bridge_edit::top<void*(*)(void*)>(history),redo=bridge_edit::redo<void*(*)(void*)>(history);
 static TempoNativeFrame before,after;float bpmBefore=0,bpmAfter=0;unsigned char modeBefore=0,modeAfter=0;
 if(!captureTempoNativeFrame((BridgeUnknown*)owner.generic,h,before)||before.count<=0||before.nodes[0].positionNative!=0||!timeSnapshotCandidateRead(nullptr,owner.map+tempoMapFastBpmOffset,&bpmBefore,sizeof(bpmBefore))||!timeSnapshotCandidateRead(nullptr,owner.map+tempoMapFastModeOffset,&modeBefore,1)||!std::isfinite(bpmBefore)){finish();controlError(f,"project_native_complete_zero_origin_tempo_frame_required");return;}
 // Existing pin check proves map vtable and both exact method pointers before calls.
 void*vt=nullptr,*forward=nullptr,*inverse=nullptr;
 if(!nativePointerAt((void*)owner.map,0,&vt)||vt!=h+tempoOwnerMapVtableRva||!nativePointerAt(vt,0x30,&forward)||forward!=h+0x31dc850||!nativePointerAt(vt,0x28,&inverse)||inverse!=h+0x31dc430){finish();controlError(f,"project_native_verified_mapper_slots_required");return;}
 auto toSeconds=[&](double n){return ((NativeTimeCall)forward)((void*)owner.map,n);};
 auto toNative=[&](double s){return ((NativeTimeCall)inverse)((void*)owner.map,s);};
 // Build 46: resolve seconds and bars/beats inputs to project native first (seconds through the same verified inverse
 // slot; bars/beats through the project's own signature list, read twice). A value that cannot be resolved stops the
 // list with its reason; nothing after it is converted.
 std::vector<Row>rows;bool converted=true;const char*resolveWhy=nullptr;std::vector<double>secondsBack;
 for(size_t i=0;i<req.inputs.size();++i){auto&in=req.inputs[i];double n=in.number;
  if(in.kind==InputKind::Seconds){n=toNative(in.number);if(!std::isfinite(n)||std::fabs(n)>maximumNativeMagnitude){converted=false;resolveWhy="seconds_to_native_unrepresentable";break;}}
  else if(in.kind==InputKind::BarsBeats){const char*why=nullptr;if(!projectBarsBeatsToNative(req.root,in.bar,in.beat,in.tick,n,&why)){converted=false;resolveWhy=why?why:"bars_beats_conversion_failed";break;}}
  req.values[i]=n;auto row=query(n,toSeconds,toNative);rows.push_back(row);if(!row.ok){converted=false;break;}}
 Row anchor;if(converted)anchor=query(req.values[0],toSeconds,toNative);
 bool anchorSame=converted&&same(rows[0],anchor);
 bool frameSame=captureTempoNativeFrame((BridgeUnknown*)owner.generic,h,after)&&tempoNativeFramesEqual(before,after)&&timeSnapshotCandidateRead(nullptr,owner.map+tempoMapFastBpmOffset,&bpmAfter,sizeof(bpmAfter))&&timeSnapshotCandidateRead(nullptr,owner.map+tempoMapFastModeOffset,&modeAfter,1)&&bpmBefore==bpmAfter&&modeBefore==modeAfter;
 if(frameSame)for(int i=0;i<before.count;++i)if(before.nodes[i].unknown4cRaw!=after.nodes[i].unknown4cRaw){frameSame=false;break;}
 auto finalRegistry=runtime.snapshot();auto finalBroker=runtime.brokerRoot();auto fresh=tempoMapFindOwner(h);
 bool identity=fresh.ok&&fresh.project==owner.project&&fresh.owner==owner.owner&&fresh.map==owner.map&&fresh.collection==owner.collection&&nativeActivationSameRegistry(registry,finalRegistry)&&finalBroker==req.root&&runtime.brokerAvailable();
 releaseTempoMapOwnerFind(fresh);
 bool historySame=identity&&checkedProjectHistory(project,&error)==history&&bridge_edit::top<void*(*)(void*)>(history)==undo&&bridge_edit::redo<void*(*)(void*)>(history)==redo&&!bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history));
 bool ok=converted&&anchorSame&&frameSame&&historySame;
 fprintf(f,"\"ok\":%s,\"read_only\":true,\"write_permission\":false,\"event_setter_called\":false,\"history_command_submitted\":false,\"query_cache_maintenance_allowed\":true,\"coordinate_space\":\"project_absolute\",\"expected_root\":\"%llx\",\"requested_count\":%zu,\"processed_count\":%zu,\"anchor_unchanged\":%s,\"tempo_frame_unchanged\":%s,\"current_project_unchanged\":%s,\"history_unchanged\":%s,\"mapper_binding\":{\"project_root\":\"%llx\",\"tempo_owner\":\"%llx\",\"map_interface\":\"%llx\",\"source\":\"existing_tempoMapFindOwner_and_timeGridHostMapperProbe_slots\"},\"results\":[",ok?"true":"false",req.root,req.values.size(),rows.size(),anchorSame?"true":"false",frameSame?"true":"false",identity?"true":"false",historySame?"true":"false",req.root,(unsigned long long)owner.owner,(unsigned long long)owner.map);
 for(size_t i=0;i<rows.size();++i){if(i)fputc(',',f);auto&r=rows[i];auto&in=req.inputs[i];fprintf(f,"{\"ok\":%s,\"input_kind\":\"%s\"",r.ok?"true":"false",in.kind==InputKind::Seconds?"seconds":in.kind==InputKind::BarsBeats?"bars_beats":"native");
  if(in.kind==InputKind::Seconds)fprintf(f,",\"requested_seconds\":%.17g,\"seconds_roundtrip_delta\":%.17g",in.number,r.ok?r.seconds-in.number:0.0);
  else if(in.kind==InputKind::BarsBeats)fprintf(f,",\"requested_bar\":%lld,\"requested_beat\":%lld,\"requested_tick\":%lld,\"bars_beats_origin\":\"bar1_at_project_zero_no_ruler_offset\"",in.bar,in.beat,in.tick);
  fprintf(f,",\"requested_native\":%.17g",r.native);if(r.ok)fprintf(f,",\"native_absolute_coordinate\":%.17g,\"project_seconds\":%.17g,\"returned_native_absolute\":%.17g,\"native_roundtrip_delta\":%.17g,\"native_roundtrip_exact\":%s",r.native,r.seconds,r.back,r.delta,r.back==r.native?"true":"false");fputc('}',f);}
 fputs("],\"error\":",f);jsonString(f,ok?nullptr:resolveWhy?resolveWhy:"project_native_conversion_or_scope_changed_preserve_partial_results");
 fprintf(f,",\"unresolved_input_index\":%s",resolveWhy?std::to_string(rows.size()).c_str():"null");
 fputs(",\"native_unit\":\"project_tempo_map_native_coordinate_not_yet_quarter_qualified\",\"atomic_snapshot\":false,\"Part_required\":false,\"track_timebase_inferred\":false,\"ruler_offset_applied\":false}",f);finish();
}
