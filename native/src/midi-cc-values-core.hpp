#pragma once
namespace midi_cc_values{
struct Request{ExistingDeleteRequest scope;std::string mode,rounding,policy,state;int value=0,delta=0,low=0,high=0,percent=0;};
static bool integer(const std::string&s,int low,int high,int&out){if(s.empty()||s.size()>12)return false;char*end=nullptr;long v=strtol(s.c_str(),&end,10);if(!end||*end||v<low||v>high||std::to_string(v)!=s)return false;out=(int)v;return true;}
static bool parse(const std::string&body,Request&r){r={};auto at=body.find(":cc_processing=");if(at==std::string::npos)return false;auto end=body.find(':',at+15);if(end==std::string::npos)return false;auto text=body.substr(at+15,end-at-15);std::vector<std::string>v;size_t p=0;while(true){auto next=text.find(',',p);v.push_back(text.substr(p,next==std::string::npos?next:next-p));if(next==std::string::npos)break;p=next+1;if(v.size()>5)return false;}if(v.size()<3||v[0]!="raw7")return false;r.mode=v[1];
 if(r.mode=="fixed"){if(v.size()!=3||!integer(v[2],0,127,r.value))return false;}
 else if(r.mode=="limit"){if(v.size()!=4||!integer(v[2],0,127,r.low)||!integer(v[3],r.low,127,r.high))return false;}
 else if(r.mode=="sustain_switch"){if(v.size()!=3||(v[2]!="on"&&v[2]!="off"))return false;r.state=v[2];}
 else if(r.mode=="add"){if(v.size()!=4||!integer(v[2],-127,127,r.delta))return false;r.policy=v[3];}
 else if(r.mode=="scale"){if(v.size()!=5||!integer(v[2],0,300,r.percent)||(v[3]!="floor"&&v[3]!="half_up"))return false;r.rounding=v[3];r.policy=v[4];}
 else return false;
 if((r.mode=="add"||r.mode=="scale")&&r.policy!="refuse_entire_batch"&&r.policy!="clamp_0_127")return false;auto selection=body;selection.erase(at,end-at);return parseExistingDeleteRequest(selection.c_str(),r.scope)&&r.scope.count>=1&&r.scope.count<=midiNoteBatchCap;
}
static bool numericAllowed(int number){return number>=0&&number<=127&&number!=0&&number!=6&&number!=32&&number!=38&&!(number>=64&&number<=69)&&number<96;}
static bool desired(const Request&r,int number,int before,int&out){if(number<0||number>127||before<0||before>127)return false;if(r.mode=="sustain_switch"){if(number!=64)return false;out=r.state=="on"?127:0;return true;}if(!numericAllowed(number))return false;
 if(r.mode=="fixed")out=r.value;else if(r.mode=="limit")out=(std::max)(r.low,(std::min)(r.high,before));else if(r.mode=="add")out=before+r.delta;else if(r.mode=="scale")out=(before*r.percent+(r.rounding=="half_up"?50:0))/100;else return false;
 if(r.policy=="clamp_0_127")out=(std::max)(0,(std::min)(127,out));return out>=0&&out<=127;
}
static const char*plan(const MidiUnifiedSnapshot&s,const Request&r,MidiNoteBatchRequest&out){out={};out.part=r.scope.part;if(!s.complete||r.scope.count<1||r.scope.count>midiNoteBatchCap)return "complete_known_CC_value_source_required";
 for(int i=0;i<r.scope.count;++i){auto id=r.scope.ids[i];for(int j=0;j<i;++j)if(id==r.scope.ids[j])return "duplicate_CC_value_target";auto x=midiUnifiedExtra(s,id);const MidiNoteRow*row=nullptr;for(int j=0;j<s.read.count;++j)if(s.read.rows[j].eventId==id)row=&s.read.rows[j];if(!x||x->kind!=MidiUnifiedCC||!row||!row->isController||!row->controllerValuesRead||!row->timeRead)return "CC_value_targets_require_explicit_stored_CC_not_Note_or_other_family";
  if(r.mode=="sustain_switch"?row->controller!=64:!numericAllowed(row->controller))return "CC_number_policy_refuses_switch_bank_parameter_or_channel_mode";int next=0;if(!desired(r,row->controller,row->controllerValue,next))return "CC_value_out_of_range_refuse_entire_batch_no_submission";if(next==row->controllerValue)continue;auto&t=out.items[out.count++];t.eventId=id;t.ccValue=true;t.ccValueValue=next;
 }return nullptr;
}
template<class Snapshot>static bool update(Snapshot&s,const MidiNoteBatchItem*items,int count){for(int i=0;i<count;++i){auto&t=items[i];if(!t.ccValue||t.move||t.length||t.pitch||t.velocity||t.mute)return false;auto x=midiUnifiedExtra(s,t.eventId);if(!x||x->kind!=MidiUnifiedCC)return false;bool found=false;for(int j=0;j<s.read.count;++j)if(s.read.rows[j].eventId==t.eventId){auto&row=s.read.rows[j];if(!row.isController)return false;row.controllerValue=t.ccValueValue;row.controllerNormalized=midiExpectedEncodedValue(t.ccValueValue);x->typedNorm=row.controllerNormalized;found=true;}if(!found)return false;}return true;}
static bool effect(const part_geometry::Frame&a,const part_geometry::Frame&b,const MidiNoteBatchItem*items,int count){auto expected=std::make_unique<part_geometry::Frame>(a);return update(expected->part.all,items,count)&&update(expected->curves,items,count)&&part_geometry::same(*expected,b);}
struct Protection{
 unsigned pid=0;uintptr_t root=0,part=0;part_geometry::Frame before,after;midi_note_mute::States muteBefore,muteAfter;GrowVec<MidiNoteBatchItem> items;int count=0;bool afterCaptured=false;
 bool captureBefore(BridgeUnknown*p){auto h=(const unsigned char*)GetModuleHandleW(nullptr);return part_geometry::capture(p,part,h,before)&&midi_note_mute::collect(before,h,muteBefore);}
 const char*plan(const Request&r,MidiNoteBatchRequest&out){auto e=midi_cc_values::plan(before.part.all,r,out);if(e)return e;count=out.count;for(int i=0;i<count;++i)items[i]=out.items[i];return nullptr;}
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto frame=std::make_unique<part_geometry::Frame>();midi_note_mute::States mute;auto h=(const unsigned char*)GetModuleHandleW(nullptr);bool known=part_geometry::capture(p,part,h,*frame)&&midi_note_mute::collect(*frame,h,mute);p->release();if(!known)return false;
  if(phase==0||phase==3)return part_geometry::same(before,*frame)&&midi_note_mute::same(muteBefore,mute);
  if(phase==1){after=*frame;muteAfter=mute;afterCaptured=true;return effect(before,after,items,count)&&midi_note_mute::same(muteBefore,muteAfter);}
  return afterCaptured?part_geometry::same(after,*frame)&&midi_note_mute::same(muteAfter,mute):effect(before,*frame,items,count)&&midi_note_mute::same(muteBefore,mute);
 }
 void emit(FILE*f,const Request&r){fputs("\"CC_processing_mode\":",f);jsonString(f,r.mode.c_str());fprintf(f,",\"changed_target_count\":%d,\"requested_target_count\":%d,\"resolution\":\"raw_7bit_events\",\"fourteen_bit_pairing_or_NRPN\":false,\"timestamps_order_and_shapes_preserved_by_guard\":true,\"all_known_Note_mute_states_guarded\":true,\"CC_value_plan\":[",count,r.scope.count);for(int i=0;i<r.scope.count;++i){if(i)fputc(',',f);auto id=r.scope.ids[i];for(int j=0;j<before.part.all.read.count;++j){auto&row=before.part.all.read.rows[j];if(row.eventId!=id)continue;int next=0;desired(r,row.controller,row.controllerValue,next);auto x=midiUnifiedExtra(before.part.all,id);fprintf(f,"{\"event_id\":\"%llx\",\"controller\":%d,\"ordinary_midi1_channel\":%d,\"before_value\":%d,\"desired_value\":%d,\"changed\":%s}",(unsigned long long)id,row.controller,x?x->channel:-1,row.controllerValue,next,next!=row.controllerValue?"true":"false");}}fputs("],\"nested_NoteExpression_preservation_verified\":false,\"audible_playback_verified\":false,",f);}
};
}
