namespace part_stretch_content {
// Same inline + nested protection as note_expression_census::Frame, with
// existing dynamic inline storage so an unrelated large Part stays observable.
struct ExpressionFrame:note_expression_census::NestedFrame {MidiDynamicFrame part;};
static ExpressionFrame captureExpression(BridgeUnknown*p,const MidiCensusFind&find,const unsigned char*h){ExpressionFrame f;const char*error=nullptr;
 if(!midiDynamicPartSnapshot(p,(uintptr_t)find.event,h,f.part,&error,MidiDynamicCaptureScope::UnifiedPayload)){f.error=error?error:"complete_known_Part_census_required";return f;}
 static_cast<note_expression_census::NestedFrame&>(f)=note_expression_census::captureNestedForRows(find,h,f.part.read);return f;
}
static bool sameExpression(const ExpressionFrame&a,const ExpressionFrame&b){return midiUnifiedEqual(a.part,b.part)&&note_expression_census::sameNested(a,b);}

struct Frame {part_split::Frame core;std::vector<std::shared_ptr<ExpressionFrame>>expression;std::vector<stretch_command_plan::Target>raw;uintptr_t target=0;bool complete=false;const char*error=nullptr;};
static bool rawTarget(uintptr_t generic,uintptr_t owner,bool isPart,const unsigned char*h,stretch_command_plan::Target&t){
 if(generic<0x20)return false;uintptr_t primary=generic-0x20,vt=0;if(!nativeWindowContextRead(primary,&vt,8)||(isPart?vt!=(uintptr_t)h+0x5f3f960:vt!=(uintptr_t)h+0x5f3b8f8&&vt!=(uintptr_t)h+0x5f3d078))return false;
 using Get=double(*)(void*);t.object=primary;t.owner=owner;t.part=isPart;t.before.start=slot<Get>((void*)primary,0xd8/8)((void*)primary);t.before.length=slot<Get>((void*)primary,0xe8/8)((void*)primary);t.before.offset=slot<Get>((void*)primary,0xf8/8)((void*)primary);t.before.factor=slot<Get>((void*)primary,0x1a0/8)((void*)primary);
 return std::isfinite(t.before.start)&&std::isfinite(t.before.length)&&std::isfinite(t.before.offset)&&std::isfinite(t.before.factor);
}
static bool capture(BridgeUnknown*p,uintptr_t target,const unsigned char*h,Frame&f){
 f={};f.target=target;if(!midiNoteRawLayout(h)||!midiControllerRawLayout(h)||!noteExpressionCensusBinary(h)||!noteExpressionAttributesBinary(h)){f.error="Stretch_complete_native_storage_binary_required";return false;}
 if(!part_split::capture(p,target,h,f.core)){f.error=f.core.error;return false;}auto selected=part_split::find(f.core,target);if(!selected){f.error="Stretch_explicit_target_not_in_complete_project";return false;}
 for(auto&part:f.core.parts){MidiNoteReadArgument arg;arg.hasPartId=true;arg.partId=part.id;MidiCensusFind find;if(!midiNoteTimeResolve(p,arg,find)){releaseMidiCensusFind(find);f.error="Stretch_expression_Part_resolution_failed";return false;}
  auto a=std::make_shared<ExpressionFrame>(captureExpression(p,find,h));auto b=captureExpression(p,find,h);bool ok=a->complete&&sameExpression(*a,b);
  if(part.id==target&&ok){auto pp=probeMidiTimeContext(find.parentContext,h),cp=probeMidiTimeContext(find.partContext,h);ok=!pp.error&&!cp.error;stretch_command_plan::Target raw;
   if(ok)ok=rawTarget(part.id,pp.owner_id,true,h,raw);if(ok)f.raw.push_back(raw);
   for(auto&e:part.target->first.events){if(!ok)break;if(e.kind!=MidiUnifiedNote&&e.kind!=MidiUnifiedCC){f.error="Stretch_first_contract_only_Note_and_CC_children";ok=false;break;}ok=rawTarget(e.id,cp.owner_id,false,h,raw);if(ok)f.raw.push_back(raw);}
  }
  releaseMidiCensusFind(find);if(!ok){f.error=f.error?f.error:a->error?a->error:"Stretch_complete_stable_expression_or_raw_storage_required";return false;}f.expression.push_back(a);
 }
 f.complete=true;return true;
}
static bool same(const Frame&a,const Frame&b){if(!a.complete||!b.complete||a.target!=b.target||!part_split::same(a.core,b.core)||a.expression.size()!=b.expression.size()||a.raw.size()!=b.raw.size())return false;for(size_t i=0;i<a.expression.size();++i)if(!sameExpression(*a.expression[i],*b.expression[i]))return false;for(size_t i=0;i<a.raw.size();++i){auto&x=a.raw[i];auto&y=b.raw[i];if(x.object!=y.object||x.owner!=y.owner||x.part!=y.part||!stretch_command_plan::same(x.before,y.before))return false;}return true;}
static const char*guard(const Frame&f){
 auto p=part_split::find(f.core,f.target);if(!f.complete||!p)return "Stretch_complete_target_frame_required";
 for(auto&other:f.core.parts)if(other.id!=p->id&&other.data==p->data)return "Stretch_shared_source_aliases_require_explicit_future_policy";
 auto&frame=p->target->first;if(frame.events.empty()||frame.events.size()>size_t(bridge_ceiling::kMidiEventsPerPart))return "Stretch_1_or_more_known_children_required";   // build 45: was 1..64
 double lo=frame.start.endpoint.scalar,hi=frame.end.endpoint.scalar;for(auto&e:frame.events)if(e.start.endpoint.scalar<lo||e.start.endpoint.scalar>=hi||(e.durationApplicable&&e.end.endpoint.scalar>hi))return "Stretch_outside_or_boundary_crossing_child_policy_unassessed";
 for(size_t i=0;i<f.core.parts.size();++i)if(f.core.parts[i].id==f.target&&!f.expression[i]->points.empty())return "Stretch_nonempty_expression_queued_commands_not_yet_assessed";
 return nullptr;
}
// Check non-time payloads independently of exact native command time targets.
static bool payload(const part_split::Part&a,const part_split::Part&b){
 auto&x=a.target->first;auto&y=b.target->first;if(a.id!=b.id||a.data!=b.data||!part_split::sameTrack(a,b)||x.events.size()!=y.events.size())return false;
 for(size_t i=0;i<x.events.size();++i){auto id=x.events[i].id;int j=-1;for(size_t k=0;k<y.events.size();++k)if(y.events[k].id==id)j=(int)k;if(j<0)return false;auto&r=x.frame->part.all.read.rows[i];auto&s=y.frame->part.all.read.rows[j];auto u=midiUnifiedExtra(x.frame->part.all,id),v=midiUnifiedExtra(y.frame->part.all,id);
  if(!u||!v||u->kind!=v->kind||u->channel!=v->channel||u->typedWord!=v->typedWord||!stretch_command_plan::bits(u->typedNorm,v->typedNorm)||!stretch_command_plan::bits(u->releaseNorm,v->releaseNorm)||u->releaseByte!=v->releaseByte||u->releaseVelocity!=v->releaseVelocity||r.vtableRaw!=s.vtableRaw||r.vtableMatchesNoteClass!=s.vtableMatchesNoteClass||r.isController!=s.isController||r.pitch!=s.pitch||r.velocityNormalized!=s.velocityNormalized||r.controller!=s.controller||r.controllerNormalized!=s.controllerNormalized)return false;
  if(u->kind==MidiUnifiedCC){auto c=ccEnvelopeFind(x.frame->part.all,id),d=ccEnvelopeFind(y.frame->part.all,id);if(!c||!d||!ccEnvelopeContentEqual(*c,*d))return false;}
 }return true;
}
static bool effect(const Frame&a,const Frame&b,const Stage&s){
 if(!s.queued||!s.factoryReturned||s.error||!a.complete||!b.complete||a.target!=b.target||a.core.parts.size()!=b.core.parts.size()||!stretch_command_plan::matches(s.plan,b.raw))return false;
 for(size_t i=0;i<a.core.parts.size();++i){auto&old=a.core.parts[i];auto next=part_split::find(b.core,old.id);if(!next)return false;if(old.id!=a.target){if(!part_split::samePart(old,*next))return false;}else if(!payload(old,*next))return false;
  size_t j=0;while(j<b.core.parts.size()&&b.core.parts[j].id!=old.id)++j;if(j==b.core.parts.size())return false;auto&x=*a.expression[i];auto&y=*b.expression[j];
  if(old.id!=a.target){if(!sameExpression(x,y))return false;}else{if(!x.complete||!y.complete||!x.points.empty()||!y.points.empty()||x.notes.size()!=y.notes.size())return false;for(auto&n:x.notes){const note_expression_census::Note*z=nullptr;for(auto&q:y.notes)if(q.id==n.id)z=&q;if(!z||n.contents!=z->contents||n.attributes!=z->attributes||n.flags!=z->flags||!note_native_attributes::same(n.attributeFrame,z->attributeFrame))return false;}}
 }return true;
}
}
