#include "linked-family-fields-core.hpp"
static void retainNativePlannedNotesBatch(FILE*);
namespace linked_family_fields {
struct Request{linked_note_mute::Request context;std::vector<Item>items;};
static bool parse(const char*arg,Request&r,bool exclusivePart=false){if(!arg||strlen(arg)>=7800)return false;std::string text=arg;auto at=text.find(":fields=");if(at==std::string::npos)return false;std::string rows=text.substr(at+8),ids,expected;std::vector<uintptr_t>unique;size_t p=0;while(p<rows.size()){auto e=rows.find(';',p);if(e==std::string::npos)e=rows.size();auto row=rows.substr(p,e-p);unsigned long long id=0;int kind=0,field=0,b=0,v=0,n=0;if(sscanf(row.c_str(),"%llx,%d,%d,%d,%d%n",&id,&kind,&field,&b,&v,&n)!=5||n!=(int)row.size())return false;char canonical[100];snprintf(canonical,sizeof(canonical),"%llx,%d,%d,%d,%d",id,kind,field,b,v);if(row!=canonical)return false;
 if(exclusivePart&&(field!=Channel||(kind!=MidiUnifiedNote&&kind!=MidiUnifiedCC)))return false;
 r.items.push_back({(uintptr_t)id,kind,field,b,v});bool seen=false;for(auto x:unique)seen|=x==id;if(!seen){unique.push_back(id);char token[32];snprintf(token,sizeof(token),"%llx",id);if(!ids.empty()){ids+=',';expected+=';';}ids+=token;expected+=std::string(token)+",0";}if(e==rows.size())break;p=e+1;if(p==rows.size())return false;}
 auto scope=text.substr(0,at)+":expected_note_mutes="+expected+":mute_mode=mute:event_ids="+ids;return valid(r.items)&&linked_note_mute::parse(scope.c_str(),r.context,exclusivePart?
        linked_note_mute::MemberPolicy::ExclusivePart:linked_note_mute::MemberPolicy::LinkedCohort);
}
template<class Snapshot>static bool value(const Snapshot&s,const Item&t,int&out){auto*x=midiUnifiedExtra(s,t.id);auto*r=midiNoteTimeRow(s.read,t.id);if(!s.complete||!x||!r||!r->timeRead||x->kind!=t.kind)return false;if(t.field==Channel){out=x->channel;return out>=0&&out<=15;}if(t.kind==MidiUnifiedNote){if(!r->vtableMatchesNoteClass||!r->valuesRead)return false;if(t.field==Pitch)out=r->pitch;else if(t.field==Velocity)out=r->velocity;else if(t.field==Release)out=x->releaseVelocity;else return false;}else if(t.kind==MidiUnifiedCC){if(!r->isController||!r->controllerValuesRead)return false;if(t.field==Number)out=r->controller;else if(t.field==Value)out=r->controllerValue;else return false;}else if(t.field==Value)return midi_family_batch::canonicalValue(*x,out);else return false;return out>=0&&out<=limit(t.kind,t.field);}
template<class Snapshot>static bool applySnapshot(Snapshot&s,const std::vector<Item>&items){for(auto&t:items){if(t.expected==t.value)continue;auto*x=midiUnifiedExtra(s,t.id);MidiNoteRow*r=nullptr;for(int i=0;i<s.read.count;++i)if(s.read.rows[i].eventId==t.id)r=&s.read.rows[i];if(!x||!r||x->kind!=t.kind)return false;if(t.field==Channel)x->channel=t.value;else if(t.kind==MidiUnifiedNote){if(t.field==Pitch){x->typedWord=(unsigned short)t.value;r->pitch=t.value;}else if(t.field==Velocity){x->typedNorm=r->velocityNormalized=midiExpectedEncodedValue(t.value);r->velocity=t.value;}else if(t.field==Release){x->releaseNorm=midiExpectedEncodedValue(t.value);x->releaseVelocity=x->releaseByte=t.value;}else return false;}else if(t.kind==MidiUnifiedCC){if(t.field==Number){x->typedWord=(unsigned short)t.value;r->controller=t.value;}else if(t.field==Value){x->typedNorm=r->controllerNormalized=midiExpectedEncodedValue(t.value);r->controllerValue=t.value;}else return false;}else if(t.field==Value){if(t.kind==MidiUnifiedProgram)x->typedWord=(unsigned short)t.value;else x->typedNorm=t.kind==MidiUnifiedPressure?midiExpectedEncodedValue(t.value):midiPitchBend14Normalized(t.value);}else return false;}return true;}
struct Protection:linked_note_mute::Protection{
 std::vector<Item>items;std::vector<uintptr_t>changedIDs;
 bool exclusivePart=false,effectVerified=false;
 const char*planFields(const Request&r,MidiNoteBatchRequest&out){items=r.items;out={};out.part=r.context.mute.scope.part;for(auto&t:items){auto check=[&](const auto&s)->const char*{int got=-1;if(!value(s,t,got))return "linked_field_exact_family_role_and_complete_value_required";return got==t.expected?nullptr:"linked_field_expected_value_CAS_conflict_before_staging";};for(auto member:cohort){if(member==part){if(auto e=check(before.part.all))return e;}else{unsigned hits=0;for(auto&p:before.peers)if(p.id==member&&p.container==backing){if(auto e=check(p.frame.part.all))return e;++hits;}if(hits!=1)return "linked_field_exact_family_role_and_complete_value_required";}}if(t.value==t.expected)continue;bool seen=false;for(auto id:changedIDs)seen|=id==t.id;if(!seen){changedIDs.push_back(t.id);out.items[out.count++].eventId=t.id;}}return nullptr;}
 bool qualify(const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*targets,int count){if(count!=(int)changedIDs.size())return false;for(int i=0;i<count;++i)if(targets[i].eventId!=changedIDs[i])return false;for(auto&t:items){int got=-1;if(!value(s,t,got)||got!=t.expected)return false;}return true;}
 bool apply(NormalLeftFrame&frame){return applySnapshot(frame.part.all,items)&&applySnapshot(frame.curves,items);}
 bool apply(DynamicNormalLeftFrame&frame){return applySnapshot(frame.part.all,items);}
 bool effectSnapshot(const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){auto wanted=std::make_unique<MidiUnifiedSnapshot>(b);return applySnapshot(*wanted,items)&&midiUnifiedEqual(*wanted,a);}
 bool effect(const part_geometry::Frame&now){
  auto wanted=std::make_unique<part_geometry::Frame>(before);
  if(exclusivePart){
   if(cohort.size()!=1||cohort.front()!=part||wanted->container!=backing||!apply(*wanted))return false;
  }else if(!linked_note_cc_values::projectCohort(*wanted,part,backing,cohort,[&](auto&f){return apply(f);}))return false;
  return part_geometry::same(*wanted,now);
 }
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto*h=(const unsigned char*)GetModuleHandleW(nullptr);auto a=project_part_repeat::census(p,h);auto f=std::make_unique<part_geometry::Frame>();midi_note_mute::States flags;bool known=a.complete&&linked_part_cohort::sameIdentities(identities,rows(a))&&part_geometry::capture(p,part,h,*f)&&midi_note_mute::collect(*f,h,flags)&&midi_note_mute::same(source,flags)&&emptyExpression(p,h);auto b=project_part_repeat::census(p,h);p->release();if(!known||!b.complete||!project_part_repeat::same(a,b)||!linked_part_cohort::sameIdentities(identities,rows(b)))return false;if(phase==0||phase==3)return part_geometry::same(before,*f);if(phase==1){after=*f;afterCaptured=true;return effect(after);}return afterCaptured&&part_geometry::same(after,*f);}
 MidiNoteBatchStage stage(BridgeUnknown*const*events,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h){MidiNoteBatchStage out;out.ready=true;out.error=nullptr;for(size_t i=0;i<changedIDs.size();++i){if(!events[i]||(uintptr_t)events[i]!=changedIDs[i]){out.error="linked_field_current_child_identity_changed";return out;}for(auto&t:items){if(t.id!=changedIDs[i]||t.expected==t.value)continue;const char*error=nullptr;bool ok=false;
   if(t.field==Channel)ok=t.kind<=MidiUnifiedCC?stageMidiEventChannel(events[i],context,edit,h,t.value,&error):midi_family_fields::stage(events[i],context,edit,h,t.kind,true,t.value,false,0,&error);
   else if(t.kind==MidiUnifiedNote){if(t.field==Release)ok=stageMidiNoteReleaseNormalized(events[i],context,edit,h,midiExpectedEncodedValue(t.value),&error);else{MidiEventValueChange c;c.pitch=t.field==Pitch;c.velocity=t.field==Velocity;c.pitchValue=c.velocityValue=t.value;auto s=stageMidiExistingEventValue(events[i],context,edit,h,c);ok=!s.error;error=s.error;}}
   else if(t.kind==MidiUnifiedCC){MidiControllerChange c;c.number=t.field==Number;c.value=t.field==Value;c.numberValue=c.valueValue=t.value;auto s=stageMidiControllerChanges(events[i],context,edit,h,c);ok=!s.error;error=s.error;}
   else if(t.kind==MidiUnifiedProgram){MidiFamilyPhysicalChange c;c.word=true;c.wordValue=t.value;auto s=stageMidiFamilyPhysicalFields(events[i],context,edit,h,c);ok=!s.error;error=s.error;}
   else if(t.kind==MidiUnifiedPressure)ok=stageMidiChannelPressure7(events[i],context,edit,h,t.value,&error);else if(t.kind==MidiUnifiedPitchBend)ok=stageMidiPitchBend14(events[i],context,edit,h,t.value,&error);
   if(!ok){out.error=error?error:"linked_original_typed_field_stage_refused";return out;}++out.commands;
  }++out.targets;}return out;}
 void emit(FILE*f,const MidiUnifiedSnapshot&s){fputc('[',f);for(size_t i=0;i<items.size();++i){auto&t=items[i];int current=-1;bool known=value(s,t,current);fprintf(f,"%s{\"event_id\":\"%llx\",\"kind\":%d,\"field\":%d,\"value_known\":%s,\"value\":",i?",":"",(unsigned long long)t.id,t.kind,t.field,known?"true":"false");if(known)fprintf(f,"%d",current);else fputs("null",f);fputc('}',f);}fputc(']',f);}
};
// The transaction's boundary callback owns the scope until its receipt is cleared.
struct ExclusiveReceiptBinding{
 unsigned long long mutation=0;
 std::weak_ptr<Protection> owner;
};
static ExclusiveReceiptBinding exclusiveReceipt;

static void controlExclusive(FILE*f,const char*arg,bool retain){
 unsigned pid=0;unsigned long long root=0,mutation=0;int end=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:mutation_request_id=%llu%n",&pid,&root,&mutation,&end)!=3||
    !end||arg[end]||!root||!mutation||pid!=GetCurrentProcessId()){
  controlError(f,"current_PID_root_and_original_channel_mutation_request_ID_required");return;
 }
 char canonical[128];
 snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:mutation_request_id=%llu",pid,root,mutation);
 auto owner=exclusiveReceipt.owner.lock();
 const auto& receipt=nativePlannedNoteBatchReceipt;
 if(strcmp(arg,canonical)||!owner||exclusiveReceipt.mutation!=mutation||owner->pid!=pid||owner->root!=root||
    !receipt.valid||receipt.projectToken!=root||receipt.partId!=owner->part){
  controlError(f,"matching_exclusive_channel_receipt_required");return;
 }
 if(retain){
  if(!owner->effectVerified){controlError(f,"verified_exclusive_channel_effect_required_for_retain");return;}
  retainNativePlannedNotesBatch(f);
 }else undoNativePlannedNotesBatchEdit(f);
}

static void run(FILE*f,unsigned long long id,const char*arg,bool exclusivePart=false){Request r;auto fail=[&](const char*e){fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":",f);jsonString(f,e);fputc('}',f);};if(!parse(arg,r,exclusivePart)||r.context.pid!=GetCurrentProcessId()){
 fail(exclusivePart?"exact_single_Part_PID_root_and_Note_or_CC_channel_CAS_required":"closed_fresh_linked_family_field_request_required");return;}if(collectNativeOrdinaryEditPending().any()){fail("finish_pending_receipts_before_linked_fields");return;}auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=r.context.root){if(p)p->release();fail("expected_active_root_required");return;}auto protect=std::make_shared<Protection>();protect->exclusivePart=exclusivePart;protect->pid=r.context.pid;protect->root=r.context.root;protect->part=r.context.mute.scope.part.partId;bool captured=protect->capture(p,r.context);p->release();if(!captured){fail("complete_exact_linked_cohort_known_payload_mutes_and_empty_NE_required");return;}MidiNoteBatchRequest out;if(auto e=protect->planFields(r,out)){fail(e);return;}if(!protect->boundary(0)){fail("linked_field_whole_source_or_cohort_changed_before_delegate");return;}
 if(exclusivePart){
  fprintf(f,"\"scope_guard_verified\":true,\"scope_project_root\":\"%llx\",\"scope_part_id\":\"%llx\",\"shared_content_policy\":\"exclusive_part\",\"formal_backing_token\":\"%llx\",\"ordinary_midi1_channel_base\":0,",
          (unsigned long long)protect->root,(unsigned long long)protect->part,(unsigned long long)protect->backing);
 }
 fprintf(f,"\"semantic_action\":\"%s\",\"cohort_size\":%zu,\"distinct_child_targets\":%d,\"requested_fields\":%zu,\"all_aliases_projected\":true,\"native_positions_lengths_and_CCshape_guarded\":true,\"ordinary_copies_and_mutes_guarded\":true,\"NE_policy\":\"complete_empty_required\",\"implicit_selection_used\":false,\"time_edit_requested\":false,",exclusivePart?"midi_event_channels":"linked_non_time_MIDI_fields",protect->cohort.size(),out.count,r.items.size());if(!out.count){fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true}",f);return;}
 NativePlannedTypedFieldAdapter adapter;adapter.qualify=[protect](const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*t,int n){return protect->qualify(s,t,n);};adapter.stage=[protect](BridgeUnknown*const*events,BridgeUnknown*c,BridgeUnknown*e,const unsigned char*h){return protect->stage(events,c,e,h);};adapter.effect=[protect](const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){return protect->effectVerified=protect->effectSnapshot(b,a);};adapter.emit=[protect](FILE*out,const MidiUnifiedSnapshot&s){protect->emit(out,s);};if(exclusivePart){
  adapter.units="ordinary_MIDI1_channel_zero_based_0_to_15";
  adapter.scope="existing_Note_and_CC_channel_fields_of_one_exclusive_MIDI_Part";
 }
 runNativePlannedNotesBatchTransaction(f,id,out,false,&protect->before.part.all,[protect](int phase){return protect->boundary(phase);},false,false,&adapter);
 if(exclusivePart&&nativePlannedNoteBatchReceipt.valid)exclusiveReceipt={id,protect};
}
}
