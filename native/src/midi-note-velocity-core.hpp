#pragma once
// Explicit stored-data processing through existing typed native setters.
// Not a modifier preview/Freeze, current InsertVelocity or undocumented dialog rounding.
namespace midi_note_velocity{
struct Request{ExistingDeleteRequest scope;std::string mode,rounding,policy;int fixed=0,low=0,high=0,percent=0,first=0,last=0;};
static bool parse(const std::string&body,Request&r){
 r={};auto at=body.find(":velocity_processing=");if(at==std::string::npos)return false;auto end=body.find(':',at+21);if(end==std::string::npos)return false;std::string value=body.substr(at+21,end-at-21);char canonical[160]{};int n=0;
 if(sscanf(value.c_str(),"fixed,%d%n",&r.fixed,&n)==1&&n==(int)value.size()&&r.fixed>=1&&r.fixed<=127){r.mode="fixed";snprintf(canonical,sizeof(canonical),"fixed,%d",r.fixed);}
 else if(sscanf(value.c_str(),"limit,%d,%d%n",&r.low,&r.high,&n)==2&&n==(int)value.size()&&r.low>=1&&r.high<=127&&r.low<=r.high){r.mode="limit";snprintf(canonical,sizeof(canonical),"limit,%d,%d",r.low,r.high);}
 else if(value.rfind("ramp_by_native_onset,",0)==0){char round[16]{};n=0;if(sscanf(value.c_str(),"ramp_by_native_onset,%d,%d,%15[a-z_]%n",&r.first,&r.last,round,&n)!=3||n!=(int)value.size()||r.first<1||r.first>127||r.last<1||r.last>127)return false;r.mode="ramp_by_native_onset";r.rounding=round;if(r.rounding!="floor"&&r.rounding!="half_up")return false;snprintf(canonical,sizeof(canonical),"ramp_by_native_onset,%d,%d,%s",r.first,r.last,round);}
 else{char round[16]{},policy[32]{};n=0;if(sscanf(value.c_str(),"scale,%d,%15[^,],%31[a-z0-9_]%n",&r.percent,round,policy,&n)!=3||n!=(int)value.size()||r.percent<0||r.percent>300)return false;r.mode="scale";r.rounding=round;r.policy=policy;if((r.rounding!="floor"&&r.rounding!="half_up")||(r.policy!="refuse_entire_batch"&&r.policy!="clamp_1_127"))return false;snprintf(canonical,sizeof(canonical),"scale,%d,%s,%s",r.percent,round,policy);}
 if(value!=canonical)return false;auto selection=body;selection.erase(at,end-at);return parseExistingDeleteRequest(selection.c_str(),r.scope)&&r.scope.count>=1&&r.scope.count<=midiNoteBatchCap;
}
static bool desired(const Request&r,int before,int&out){if(before<0||before>127)return false;if(r.mode=="fixed")out=r.fixed;else if(r.mode=="limit")out=(std::max)(r.low,(std::min)(r.high,before));else if(r.mode=="scale"){int product=before*r.percent;out=(product+(r.rounding=="half_up"?50:0))/100;if(r.policy=="clamp_1_127")out=(std::max)(1,(std::min)(127,out));}else return false;return out>=1&&out<=127;}
static bool rampDesired(const Request&r,double onset,double low,double high,int&out){
 if(r.mode!="ramp_by_native_onset"||!std::isfinite(onset)||!std::isfinite(low)||!std::isfinite(high)||!(high>low)||!std::isfinite(high-low)||onset<low||onset>high)return false;
 if(onset==low)out=r.first;else if(onset==high)out=r.last;else{double fraction=(onset-low)/(high-low),value=r.first+(r.last-r.first)*fraction;if(!std::isfinite(value))return false;out=(int)std::floor(value+(r.rounding=="half_up"?0.5:0.0));}return out>=1&&out<=127;
}
static const char*plan(const MidiUnifiedSnapshot&s,const Request&r,MidiNoteBatchRequest&out,const GrowArray<double>*nativeOnsets=nullptr){out={};out.part=r.scope.part;if(!s.complete||r.scope.count<1||r.scope.count>midiNoteBatchCap)return "complete_known_velocity_source_required";
 GrowVec<const MidiNoteRow*> targets;GrowVec<int> indices;targets.resize(size_t(r.scope.count));indices.resize(size_t(r.scope.count));double low=0,high=0;
 for(int i=0;i<r.scope.count;++i){auto id=r.scope.ids[i];for(int j=0;j<i;++j)if(id==r.scope.ids[j])return "duplicate_velocity_target";auto x=midiUnifiedExtra(s,id);for(int j=0;j<s.read.count;++j)if(s.read.rows[j].eventId==id){targets[i]=&s.read.rows[j];indices[i]=j;}auto row=targets[i];if(!x||x->kind!=MidiUnifiedNote||!row||!row->vtableMatchesNoteClass||!row->valuesRead||!row->timeRead)return "velocity_targets_must_be_explicit_readable_stored_Notes";
  if(r.mode=="ramp_by_native_onset"){if(!nativeOnsets||!std::isfinite((*nativeOnsets)[indices[i]]))return "stored_native_onset_source_required";double t=(*nativeOnsets)[indices[i]];if(!i)low=high=t;else{low=(std::min)(low,t);high=(std::max)(high,t);}}
 }
 if(r.mode=="ramp_by_native_onset"&&(!(high>low)||!std::isfinite(high-low)))return "ramp_requires_two_distinct_finite_native_onsets_no_submission";
 for(int i=0;i<r.scope.count;++i){auto row=targets[i];int next=0;bool valid=r.mode=="ramp_by_native_onset"?rampDesired(r,(*nativeOnsets)[indices[i]],low,high,next):desired(r,row->velocity,next);if(!valid)return "velocity_result_out_of_range_refuse_entire_batch_no_submission";if(next==row->velocity)continue;auto&t=out.items[out.count++];t.eventId=row->eventId;t.velocity=true;t.velocityValue=next;}return nullptr;
}

// Fresh formal Part resolution at every original transaction/recovery boundary.
// Frame owns values only; no context or event interface escapes the request.
static std::shared_ptr<note_expression_census::Frame> nestedSnapshot(BridgeUnknown*p,uintptr_t part,const unsigned char*h){
 if(!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!noteExpressionAttributesBinary(h))return {};
 MidiNoteReadArgument selector;selector.hasPartId=true;selector.partId=part;MidiCensusFind find;
 bool found=midiNoteTimeResolve(p,selector,find)&&(uintptr_t)find.event==part;
 std::shared_ptr<note_expression_census::Frame> frame;
 if(found)frame=std::make_shared<note_expression_census::Frame>(note_expression_census::capture(p,find,h));
 releaseMidiCensusFind(find);
 if(!frame||!frame->complete)return {};return frame;
}
static bool nestedUnchanged(const std::shared_ptr<note_expression_census::Frame>&before,const std::shared_ptr<note_expression_census::Frame>&now){return before&&now&&before->complete&&now->complete&&note_expression_census::sameNested(*before,*now);}
struct Protection{
 unsigned pid=0;uintptr_t root=0,part=0;part_geometry::Frame before,after;midi_note_mute::States muteBefore,muteAfter;GrowVec<MidiNoteBatchItem> items;int count=0;bool afterCaptured=false;std::shared_ptr<note_expression_census::Frame> nestedBefore;
 bool captureBefore(BridgeUnknown*p){auto h=(const unsigned char*)GetModuleHandleW(nullptr);if(!part_geometry::capture(p,part,h,before)||!midi_note_mute::collect(before,h,muteBefore))return false;nestedBefore=nestedSnapshot(p,part,h);return nestedBefore&&midiUnifiedEqual(before.part.all,*nestedBefore->part);}
 const char*plan(const Request&r,MidiNoteBatchRequest&out){auto e=midi_note_velocity::plan(before.part.all,r,out,&before.part.childNativeStart);if(e)return e;count=out.count;for(int i=0;i<count;++i)items[i]=out.items[i];return nullptr;}
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto frame=std::make_unique<part_geometry::Frame>();midi_note_mute::States mute;auto h=(const unsigned char*)GetModuleHandleW(nullptr);bool known=part_geometry::capture(p,part,h,*frame)&&midi_note_mute::collect(*frame,h,mute);auto nested=known?nestedSnapshot(p,part,h):nullptr;p->release();if(!known||!nestedUnchanged(nestedBefore,nested)||!midiUnifiedEqual(frame->part.all,*nested->part))return false;
  if(phase==0||phase==3)return part_geometry::same(before,*frame)&&midi_note_mute::same(muteBefore,mute);
  if(phase==1){after=*frame;muteAfter=mute;afterCaptured=true;return midi_note_transform::effect(before,after,items,count)&&midi_note_mute::same(muteBefore,muteAfter);}
  return afterCaptured?part_geometry::same(after,*frame)&&midi_note_mute::same(muteAfter,mute):midi_note_transform::effect(before,*frame,items,count)&&midi_note_mute::same(muteBefore,mute);
 }
 void emit(FILE*f,const Request&r){fputs("\"velocity_processing_mode\":",f);jsonString(f,r.mode.c_str());fprintf(f,",\"changed_target_count\":%d,\"requested_target_count\":%d,\"modifier_preview_or_Freeze\":false,\"InsertVelocity_default_consumed\":false,\"all_known_Note_mute_states_guarded\":true,\"nested_NoteExpression_preservation_verified\":false,\"nested_NoteExpression_boundary_guard_qualified\":true,\"nested_NoteExpression_guard_scope\":\"all_complete_Note_owned_attributes_streams_points_curves_in_target_Part_original_receipt_boundaries\",\"velocity_processing_plan\":[",count,r.scope.count);for(int i=0;i<r.scope.count;++i){if(i)fputc(',',f);auto id=r.scope.ids[i];for(int j=0;j<before.part.all.read.count;++j){auto&row=before.part.all.read.rows[j];if(row.eventId!=id)continue;int next=row.velocity;for(int k=0;k<count;++k)if(items[k].eventId==id)next=items[k].velocityValue;fprintf(f,"{\"event_id\":\"%llx\",\"before_velocity\":%d,\"desired_velocity\":%d,\"changed\":%s}",(unsigned long long)id,row.velocity,next,next!=row.velocity?"true":"false");}}fputs("],\"velocity_unit\":\"stored_MIDI1_note_on_integer_1_to127\",\"scale_rounding\":",f);jsonString(f,r.rounding.c_str());fputs(",\"scale_range_policy\":",f);jsonString(f,r.policy.c_str());if(r.mode=="ramp_by_native_onset"){fputs(",\"ramp_time_basis\":\"same_Part_stored_native_Note_onset_fraction_no_seconds_or_PPQ_conversion\",\"ramp_native_onsets\":[",f);for(int i=0;i<r.scope.count;++i){if(i)fputc(',',f);auto id=r.scope.ids[i];for(int j=0;j<before.part.all.read.count;++j)if(before.part.all.read.rows[j].eventId==id)fprintf(f,"{\"event_id\":\"%llx\",\"native_onset\":%.17g}",(unsigned long long)id,before.part.childNativeStart[j]);}fputc(']',f);}fputc(',',f);}
};
}
