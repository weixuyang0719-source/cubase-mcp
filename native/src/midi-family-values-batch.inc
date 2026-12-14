#include "bridge-edit-ambient.hpp"
#include "sysex-command-native.inc"
#pragma once
#include "cc_envelope_snapshot.inc"
#include "midi-dynamic-frame-capture.inc"
#include "project-repeat-frame-fingerprint.hpp"
// All-item validation before any original command is enqueued. No object writes.
namespace midi_family_batch {
struct Item {uintptr_t id=0;int kind=0,before=0,value=0,key=-1;std::vector<unsigned char>beforeMessage,message;};
struct Selector {int kind=0,channels=0,value=0,expectedCount=0;double start=0,end=0;std::vector<int>keys;unsigned long long fingerprint=0;};
struct Request {unsigned pid=0;uintptr_t root=0;MidiNoteReadArgument part;std::vector<Item> items;int count=0;bool filtered=false;Selector selector;};
static bool uintToken(const char*s,unsigned long long&v,unsigned base,unsigned long long limit){if(!s||!*s)return false;v=0;for(;*s;++s){unsigned d=*s>='0'&&*s<='9'?*s-'0':*s>='a'&&*s<='f'?*s-'a'+10:*s>='A'&&*s<='F'?*s-'A'+10:99;if(d>=base||v>(limit-d)/base||d>limit)return false;v=v*base+d;}return true;}
static int familyKind(const char*s){return !strcmp(s,"p")?MidiUnifiedProgram:!strcmp(s,"a")?MidiUnifiedPressure:!strcmp(s,"b")?MidiUnifiedPitchBend:!strcmp(s,"y")?MidiUnifiedPolyPressure:0;}
static bool selectorScalar(const char*s,double&v){char*end=nullptr;v=strtod(s,&end);if(!s||!*s||!end||*end||!std::isfinite(v)||v< -1000000||v>1000000)return false;char b[64]{};snprintf(b,sizeof(b),"%.17g",v);return !strcmp(b,s);}
static bool parseSelector(char*s,Selector&r){
 char*parts[5]={};for(int i=0;i<5;++i){parts[i]=s;char*next=strchr(s,',');if(i==4){if(next)return false;}else{if(!next)return false;*next=0;s=next+1;}}
 unsigned long long v=0;r.kind=familyKind(parts[0]);if(!r.kind||!uintToken(parts[1],v,10,65535)||!v||!selectorScalar(parts[2],r.start)||!selectorScalar(parts[3],r.end)||!(r.start<r.end))return false;r.channels=(int)v;
 if(!strcmp(parts[4],"-"))return true;if(r.kind!=MidiUnifiedPolyPressure)return false;
 int previous=-1;for(char*p=parts[4];p;){char*next=strchr(p,'.');if(next)*next=0;if(!uintToken(p,v,10,127)||(int)v<=previous)return false;previous=(int)v;r.keys.push_back(previous);p=next?next+1:nullptr;}return !r.keys.empty();
}
// Reuses the existing native scalar-bit hash primitive, over every field of
// unified equality including full SysEx bytes. This is a freshness fingerprint,
// never a cryptographic authorization or a cached frame/receipt.
template<class Snapshot>static uint64_t fingerprint(const Snapshot&s){
 project_repeat_frame::Hash h;h.add(s.complete);h.add(s.partId);h.add(s.partStart);h.add(s.partDuration);h.add(s.extraCount);h.add(s.read.count);h.add(s.read.notes);h.add(s.read.otherChildren);
 for(int i=0;i<s.read.count;++i){const auto&r=s.read.rows[i];const auto&x=s.extra[i];h.add(r.eventId);h.add(r.vtableRaw);h.add(r.valuesRead);h.add(r.vtableMatchesNoteClass);h.add(r.isController);h.add(r.controllerValuesRead);h.add(r.pitch);h.add(r.velocity);h.add(r.velocityNormalized);h.add(r.controller);h.add(r.controllerValue);h.add(r.controllerNormalized);h.add(r.start);h.add(r.duration);h.add(x.eventId);h.add(x.kind);h.add(x.channel);h.add(x.typedWord);h.add(x.typedNorm);h.add(x.releaseNorm);h.add(x.releaseByte);h.add(x.releaseVelocity);uint64_t n=x.sysex.size();h.add(n);h.bytes(x.sysex.data(),x.sysex.size());}return h.value;
}
static bool parse(const char*arg,Request&r,bool editing,const char**error)try{
 auto bad=[&](const char*e){*error=e;return false;};if(!arg||!*arg||(!editing&&strlen(arg)+strlen("inspect_midi_family_values_batch:")>=8192)||strstr(arg,"%00"))return bad("invalid_family_batch_request");
 char selectors[4096]={};size_t used=0;bool pid=false,root=false,items=false,policy=false,filter=false,value=false,matches=false,frame=false;
 for(const char*p=arg;*p;){const char*end=strchr(p,':');size_t n=end?end-p:strlen(p);if(!n||(n>=4096&&!(editing&&n>=7&&!strncmp(p,"values=",7))))return bad("invalid_family_batch_section");std::string section(p,n);char*text=&section[0];unsigned long long v=0;
  if(!strncmp(text,"expected_pid=",13)){if(pid||!uintToken(text+13,v,10,0xffffffff)||!v)return bad("invalid_expected_pid");r.pid=(unsigned)v;pid=true;}
  else if(!strncmp(text,"expected_root=",14)){if(root||!uintToken(text+14,v,16,~0ULL)||!v)return bad("invalid_expected_root");r.root=(uintptr_t)v;root=true;}
  else if(!strncmp(text,"shared_content_policy=",22)){if(!editing||policy||strcmp(text+22,"allow_linked_parts"))return bad("explicit_linked_content_acknowledgement_required");policy=true;}
  else if(!strncmp(text,"family_selector=",16)){if(!editing||filter||items||!parseSelector(text+16,r.selector))return bad("invalid_closed_family_selector");filter=true;r.filtered=true;}
  else if(!strncmp(text,"value=",6)){if(!editing||value||!uintToken(text+6,v,10,16383))return bad("invalid_family_selector_value");value=true;r.selector.value=(int)v;}
  else if(!strncmp(text,"expected_matches=",17)){if(!editing||matches||!uintToken(text+17,v,10,INT_MAX)||!v)return bad("invalid_expected_family_matches");matches=true;r.selector.expectedCount=(int)v;}
  else if(!strncmp(text,"frame_fingerprint=",18)){if(!editing||frame||strlen(text+18)>16||!uintToken(text+18,v,16,~0ULL))return bad("invalid_family_frame_fingerprint");frame=true;r.selector.fingerprint=v;}
  else if(!strncmp(text,"values=",7)){if(!editing||items||filter)return bad("duplicate_or_unexpected_values");items=true;char*c=text+7;if(!*c)return bad("values_required");
   while(c&&*c){if(r.count==INT_MAX)return bad("family_batch_size_unrepresentable");char*next=strchr(c,';');if(next)*next=0;char*a=strchr(c,',');if(!a)return bad("invalid_family_batch_item");*a++=0;char*b=strchr(a,',');if(!b)return bad("invalid_family_batch_item");*b++=0;char*d=strchr(b,',');if(!d)return bad("invalid_family_batch_item");*d++=0;char*key=strchr(d,',');if(key)*key++=0;if(key&&strchr(key,','))return bad("invalid_family_batch_item");r.items.emplace_back();auto&t=r.items.back();
    if(strlen(c)>16||!uintToken(c,v,16,~0ULL)||!v)return bad("explicit_nonzero_event_ID_required");t.id=(uintptr_t)v;for(int j=0;j<r.count;++j)if(r.items[j].id==t.id)return bad("duplicate_family_batch_event_ID");
    t.kind=!strcmp(a,"p")?MidiUnifiedProgram:!strcmp(a,"a")?MidiUnifiedPressure:!strcmp(a,"b")?MidiUnifiedPitchBend:!strcmp(a,"y")?MidiUnifiedPolyPressure:!strcmp(a,"s")?MidiUnifiedSysex:0;if(!t.kind)return bad("family_must_be_program_pressure_or_pitch_bend14");if(t.kind==MidiUnifiedPolyPressure){if(!key||!uintToken(key,v,10,127))return bad("poly_expected_note_number_required");t.key=(int)v;}else if(key)return bad("unexpected_poly_key");unsigned limit=t.kind==MidiUnifiedPitchBend?16383:127;
    if(t.kind==MidiUnifiedSysex){if(key||!sysexMessageHex(b,t.beforeMessage)||!sysexMessageHex(d,t.message))return bad("exact_expected_and_new_bounded_SysEx_hex_required");}else{if(!uintToken(b,v,10,limit))return bad("expected_value_out_of_family_domain");t.before=(int)v;if(!uintToken(d,v,10,limit))return bad("value_out_of_family_domain");t.value=(int)v;}++r.count;
    if(next&&!next[1])return bad("empty_trailing_family_item");c=next?next+1:nullptr;
   }
  }else if(!strncmp(text,"part_id=",8)||!strncmp(text,"part_path=",10)){if(used+n+2>=sizeof(selectors))return bad("part_selector_too_long");if(used)selectors[used++]=':';memcpy(selectors+used,text,n);used+=n;}
  else return bad("unknown_family_batch_section");if(!end)break;p=end+1;if(!*p)return bad("empty_trailing_section");
 }
 if(!pid||!root||(editing&&(!policy||(!filter&&(!items||!r.count)))))return bad("PID_root_explicit_ID_values_and_linked_policy_required");
 if(filter?(!value||!matches||!frame||items||r.selector.value>(r.selector.kind==MidiUnifiedPitchBend?16383:127)):(value||matches||frame))return bad("closed_family_selector_or_explicit_values_required");if(!midiNoteReadArgument(selectors,&r.part)||!r.part.hasPartId||!r.part.hasPartPath)return bad("fresh_Part_ID_and_path_required");return true;
}catch(const std::bad_alloc&){*error="family_batch_allocation_failed_no_submission";return false;}catch(const std::length_error&){*error="family_batch_size_unrepresentable_no_submission";return false;}
static bool valueMatches(const MidiUnifiedEventExtra&x,int kind,int value){if(x.kind!=kind)return false;return kind==MidiUnifiedProgram?x.typedWord==value:(kind==MidiUnifiedPressure||kind==MidiUnifiedPolyPressure)?x.typedNorm==midiExpectedEncodedValue(value):kind==MidiUnifiedPitchBend?x.typedNorm==midiPitchBend14Normalized(value):false;}
static bool canonicalValue(const MidiUnifiedEventExtra&x,int&value){
 if(x.kind==MidiUnifiedSysex)return false;value=x.kind==MidiUnifiedProgram?x.typedWord:(x.kind==MidiUnifiedPressure||x.kind==MidiUnifiedPolyPressure)?(int)llround(x.typedNorm<=.5?x.typedNorm*128:(x.typedNorm-.5)*126+64):(int)llround(x.typedNorm<=.5?x.typedNorm*16384:(x.typedNorm-.5)*16382+8192);
 return value>=0&&value<=(x.kind==MidiUnifiedPitchBend?16383:127)&&valueMatches(x,x.kind,value);
}
static const char*expandSelector(Request&r,const MidiDynamicFrame&s){
 if(!r.filtered)return nullptr;
 if(!s.complete||fingerprint(s)!=r.selector.fingerprint)return "family_selector_frame_changed_no_submission";
 std::vector<Item>items;
 for(int i=0;i<s.read.count;++i){const auto&row=s.read.rows[i];const auto&x=s.extra[i];auto&q=r.selector;
  if(x.kind!=q.kind||x.channel<0||x.channel>15||!(q.channels&(1<<x.channel))||row.start<q.start||!(row.start<q.end)||(!q.keys.empty()&&!std::binary_search(q.keys.begin(),q.keys.end(),(int)x.typedWord)))continue;
  Item item;item.id=row.eventId;item.kind=x.kind;item.value=q.value;item.key=x.kind==MidiUnifiedPolyPressure?x.typedWord:-1;if(!canonicalValue(x,item.before))return "family_selector_noncanonical_value_no_submission";items.push_back(std::move(item));
 }
 if(items.size()!=size_t(r.selector.expectedCount))return "family_selector_matches_changed_no_submission";
 r.items=std::move(items);r.count=(int)r.items.size();return nullptr;
}
struct Receipt {uintptr_t project=0,history=0,top=0,previous=0,part=0;unsigned long long serial=0;bool valid=false,unowned=false,effectVerified=false;wchar_t label[256]{};Request request;};
static Receipt receipt;static unsigned long long serial=0;
static MidiDynamicFrame before,queued,after,expected,receiptBefore,receiptAfter;
// Preserve the original unified payload contract at every read/write/receipt
// boundary. Geometry-only prerequisites are not added by this capacity migration.
static bool snapshot(BridgeUnknown*p,uintptr_t part,const unsigned char*h,MidiDynamicFrame&out,const char**error){return midiDynamicPartSnapshot(p,part,h,out,error,MidiDynamicCaptureScope::UnifiedPayload);}
static bool pending(){return receipt.valid||receipt.unowned;}
// Retain relinquishes only a known-success receipt. It never restores music and
// must not require the original edit to remain the current history top/frame.
static bool canRetainKnown(const Receipt&r,uintptr_t project){return r.valid&&!r.unowned&&r.effectVerified&&project&&project==r.project;}
static bool retainKnown(FILE*f,uintptr_t project){
 if(!canRetainKnown(receipt,project))return false;
 receipt=Receipt{};fputs("\"ok\":true,\"retained\":true,\"receipt_released\":true,\"original_effect_verified\":true,\"project_content_changed\":false,\"history_command_called\":false,\"history_undo_called\":false,\"saved\":false}",f);return true;
}
// Dispatch entry and confirmed return are different facts on an exception.
// The original receipt remains the only recovery authority in either case.
static void emitFailure(FILE*f,const char*error,bool submitted,bool submitAttempted,bool precommit){
 if(submitAttempted)receipt.effectVerified=false;
 fputs("\"ok\":false,\"error\":",f);jsonString(f,error?error:"family_batch_failed");
 fprintf(f,",\"submitted\":%s,\"submit_count\":%s,\"submit_attempted\":%s,\"result_unknown\":%s,\"precommit_unchanged\":%s,\"pending_owned_or_unknown\":%s",submitted?"true":submitAttempted?"null":"false",submitted?"1":submitAttempted?"null":"0",submitAttempted?"true":"false",submitAttempted?"true":"false",precommit?"true":"false",pending()?"true":"false");
 if(pending())fprintf(f,",\"receipt\":\"%llu\"",receipt.serial);fputc('}',f);
}
static void controlAllocationFailure(FILE*f,const char*error,bool undoAttempted){
 if(undoAttempted){receipt.valid=false;receipt.unowned=true;}
 fputs("\"ok\":false,\"error\":",f);jsonString(f,error);fprintf(f,",\"undo_attempted\":%s,\"result_unknown\":%s,\"pending_owned_or_unknown\":%s,\"receipt\":\"%llu\"}",undoAttempted?"true":"false",undoAttempted?"true":"false",pending()?"true":"false",receipt.serial);
}
template<class Snapshot> static void emitRows(FILE*f,const Snapshot&s){fputc('[',f);bool comma=false;for(int i=0;i<s.extraCount;++i){auto&x=s.extra[i];if(x.kind<MidiUnifiedProgram)continue;if(comma)fputc(',',f);comma=true;
 if(x.kind==MidiUnifiedSysex){const auto*r=midiNoteTimeRow(s.read,x.eventId);fprintf(f,"{\"event_id\":\"%llx\",\"family\":\"sysex\",\"canonical_payload_known\":true,\"channel_applicable\":false,\"ordinary_midi1_channel\":null,\"message_hex\":",(unsigned long long)x.eventId);emitSysexHex(f,x.sysex);fprintf(f,",\"message_byte_count\":%zu,\"start_native_context_seconds\":%.17g}",x.sysex.size(),r?r->start:0);continue;}if(x.kind==MidiUnifiedPolyPressure)fprintf(f,"{\"note_number\":%u,",(unsigned)x.typedWord);int value=0;bool known=canonicalValue(x,value);const auto*row=midiNoteTimeRow(s.read,x.eventId);
 fprintf(f,x.kind==MidiUnifiedPolyPressure?"\"event_id\":\"%llx\",\"family\":\"%s\",\"canonical_value_known\":%s,\"value\":" : "{\"event_id\":\"%llx\",\"family\":\"%s\",\"canonical_value_known\":%s,\"value\":",(unsigned long long)x.eventId,x.kind==MidiUnifiedPolyPressure?"poly_pressure":x.kind==MidiUnifiedProgram?"program_change":x.kind==MidiUnifiedPressure?"channel_pressure":"pitch_bend14",known?"true":"false");if(known)fprintf(f,"%d",value);else fputs("null",f);
 fprintf(f,",\"normalized_scalar\":%.17g,\"typed_word_raw_diagnostic\":%u,\"ordinary_midi1_channel\":%d,\"start_native_context_seconds\":%.17g}",x.typedNorm,(unsigned)x.typedWord,x.channel,row?row->start:0);
 }fputc(']',f);}
template<class Snapshot> static void emitContract(FILE*f,const Snapshot&s){fprintf(f,",\"Part_native_start\":%.17g,\"Part_native_duration\":%.17g,\"Part_getter_start_scalar\":%.17g,\"Part_getter_duration_scalar\":%.17g,\"Part_time_field_contract\":{\"source\":\"original formal generic GetStart/GetDuration in the resolved Part parent context\",\"legacy_native_named_fields_are_getter_scalar_aliases\":true,\"legacy_native_named_fields_are_stored_native_coordinates\":false,\"native_tick_or_BBT_unit_inferred\":false,\"stored_native_endpoint_recipe\":\"cubase_inspect_midi_part_endpoint_frames with the same fresh expected_pid/root/Part path; use Part_start, Part_end, Part_stored_length_native and child-context origins\",\"mapped_end_and_formal_GetStart_plus_GetDuration_must_not_be_conflated\":true},\"time_coordinate_scope\":\"Original formal getters with retained resolved contexts. Part getter scalars are distinct from stored local native coordinates; retain parent/child descriptor and origin, do not reinterpret as ticks, BBT or Part-relative time by field name. Endpoint reader provides native and mapped paths separately.\"",s.partStart,s.partDuration,s.partStart,s.partDuration);int notes=0,cc=0;for(int i=0;i<s.extraCount;++i){notes+=s.extra[i].kind==MidiUnifiedNote;cc+=s.extra[i].kind==MidiUnifiedCC;}fprintf(f,",\"family_event_census_complete\":%s,\"known_mixed_event_count\":%d,\"note_count\":%d,\"cc_count\":%d,\"family_events\":",s.complete?"true":"false",s.extraCount,notes,cc);emitRows(f,s);fprintf(f,",\"family_frame_fingerprint\":\"%llx\"",(unsigned long long)fingerprint(s));fputs(",\"domains\":{\"sysex\":\"variable F0/raw uint8 body/F7 bytes; no channel or numeric CC value; full bytes protected; write2..512bytes\",\"poly_pressure\":\"MIDI1 key0..127 + normalized pressure0..127; per-key point next; no Note-object reference\",\"program_change\":\"MIDI1 unsigned0..127 program number, bank CC distinct\",\"channel_pressure\":\"MIDI1 unsigned0..127; canonical normalized converter authority, raw word diagnostic\",\"pitch_bend\":\"MIDI1 unsigned14bit0..16383, center8192; normalized double authority\"},\"unsupported_families\":[\"MIDI2\"],\"unsupported_is_not_empty\":true",f);}
static bool effect(const Request&r,const MidiDynamicFrame&b,const MidiDynamicFrame&a){expected=b;for(int i=0;i<r.count;++i){auto*x=midiUnifiedExtra(expected,r.items[i].id);if(!x||x->kind!=r.items[i].kind)return false;if(x->kind==MidiUnifiedSysex)x->sysex=r.items[i].message;else if(x->kind==MidiUnifiedProgram)x->typedWord=(unsigned short)r.items[i].value;else x->typedNorm=(x->kind==MidiUnifiedPressure||x->kind==MidiUnifiedPolyPressure)?midiExpectedEncodedValue(r.items[i].value):midiPitchBend14Normalized(r.items[i].value);}return midiUnifiedEqual(expected,a);}
static void operation(FILE*f,unsigned long long requestId,const char*arg,bool editing){
 Request r;const char*error=nullptr;if(!parse(arg,r,editing,&error)){controlError(f,error);return;}
 using Lookup=Result(*)(void*,const unsigned char*,void**);using Mode=Result(*)(void*,int);using Submit=void(*)(void*,void*,const wchar_t*);using Entry=void*(*)(void*);using Flag=bool(*)(void*);
 auto*h=(const unsigned char*)GetModuleHandleW(nullptr);auto*p=currentProjectOwned();BridgeUnknown*edit=nullptr,*prior=nullptr;std::vector<BridgeUnknown*>events;MidiCensusFind find;bool submitted=false,submitAttempted=false,precommit=false;
 auto clean=[&](){for(auto*e:events)if(e)e->release();if(edit)edit->release();if(prior)prior->release();releaseMidiCensusFind(find);if(p)p->release();};
 auto fail=[&](const char*e){emitFailure(f,e,submitted,submitAttempted,precommit);clean();};
 try{
 if(r.pid!=GetCurrentProcessId()||!p||(uintptr_t)p!=r.root){fail("fresh_PID_active_root_required");return;}
 if(editing&&pending()){fail("previous_family_batch_receipt_requires_resolution");return;}
 if(!midiNoteTimeResolve(p,r.part,find)){fail(find.targetError?find.targetError:"Part_resolution_failed");return;}uintptr_t part=(uintptr_t)find.event;
 if(!snapshot(p,part,h,before,&error)){fail(error);return;}
 if(!editing){if(!snapshot(p,part,h,after,&error)||!midiUnifiedEqual(before,after)){fail("family_snapshot_unstable");return;}auto*fresh=currentProjectOwned();bool same=fresh&&fresh==p;if(fresh)fresh->release();if(!same){fail("project_changed_during_read");return;}fputs("\"ok\":true,\"read_only\":true,\"two_complete_reads_stable\":true",f);emitContract(f,after);emitMidiPartResolution(f,find);fputs("}",f);clean();return;}
 if(!midiNoteTimeBinary(h)||!midiEventValueBinary(h)){fail("unsupported_family_batch_binary");return;}
 void*history=checkedProjectHistory(p,&error);if(!history||bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))){fail(error?error:"history_inhibited_or_grouped");return;}const bool takeRec=bridge_edit::recordingWrite()&&bridge_edit::historyBusy(slot<Flag>(history,14)(history));void*previous=bridge_edit::top<Entry>(history);if(previous){if(!supportedHistoryEntry(previous)){fail("unsupported_previous_history_entry");return;}prior=(BridgeUnknown*)previous;prior->addRef();}
 auto same=[&](){auto*q=currentProjectOwned();const char*e=nullptr;bool ok=q&&q==p&&checkedProjectHistory(q,&e)==history;if(q)q->release();return ok;};
 if(auto selectorError=expandSelector(r,before)){fail(selectorError);return;}
 bool changed=false;for(int i=0;i<r.count;++i){auto*x=midiUnifiedExtra(before,r.items[i].id);if(!x||(r.items[i].kind==MidiUnifiedSysex?(x->kind!=MidiUnifiedSysex||x->sysex!=r.items[i].beforeMessage):(!valueMatches(*x,r.items[i].kind,r.items[i].before)||(r.items[i].kind==MidiUnifiedPolyPressure&&x->typedWord!=r.items[i].key)))){fail("event_family_or_expected_canonical_value_conflict");return;}changed|=r.items[i].kind==MidiUnifiedSysex?r.items[i].beforeMessage!=r.items[i].message:r.items[i].before!=r.items[i].value;}if(!changed){fail("entire_family_batch_is_noop_no_submit");return;}
 events.resize(r.items.size(),nullptr);std::unordered_map<uintptr_t,size_t>indices;for(size_t i=0;i<r.items.size();++i)indices.emplace(r.items[i].id,i);
 using Iterator=BridgeUnknown*(*)(void*);using End=bool(*)(void*);using Next=BridgeUnknown*(*)(void*);auto*it=slot<Iterator>(find.event,28)(find.event);bool complete=false;int walked=0;
 if(it){while(!slot<End>(it,4)(it)&&walked<INT_MAX){auto*child=slot<Next>(it,3)(it);if(!child)break;++walked;auto target=indices.find((uintptr_t)child);if(target!=indices.end()){auto&event=events[target->second];if(event)break;child->query(genericEventID,(void**)&event);}}complete=slot<End>(it,4)(it);it->release();}
 if(!complete||walked!=before.read.count){fail("complete_family_batch_iterator_changed");return;}
 for(int i=0;i<r.count;++i)if(!events[i]||(uintptr_t)events[i]!=r.items[i].id){fail("fresh_event_identity_changed");return;}
 if(slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&edit)!=OK||!edit){fail("edit_aggregate_unavailable");return;}void*vt=nullptr;if(!nativePointerAt(edit,0,&vt)||vt!=h+0x61d3c30||slot<Mode>(edit,3)(edit,0)!=OK||!midiNoteTimeEditModeZero(edit,h)){fail("verified_mode0_aggregate_required");return;}
 int commands=0;for(int i=0;i<r.count;++i){auto&t=r.items[i];if(t.kind==MidiUnifiedSysex?t.beforeMessage==t.message:t.before==t.value)continue;bool ok=false;if(t.kind==MidiUnifiedSysex)ok=stageMidiSysexPayload(events[i],find.partContext,edit,h,t.message,&error);else if(t.kind==MidiUnifiedPolyPressure){MidiFamilyPhysicalChange c;c.value7=true;c.value7Value=t.value;auto st=stageMidiFamilyPhysicalFields(events[i],find.partContext,edit,h,c);ok=!st.error;if(!ok)error=st.error;}else if(t.kind==MidiUnifiedProgram){MidiFamilyPhysicalChange c;c.word=true;c.wordValue=t.value;auto st=stageMidiFamilyPhysicalFields(events[i],find.partContext,edit,h,c);ok=!st.error;if(!ok)error=st.error;}else if(t.kind==MidiUnifiedPressure)ok=stageMidiChannelPressure7(events[i],find.partContext,edit,h,t.value,&error);else ok=stageMidiPitchBend14(events[i],find.partContext,edit,h,t.value,&error);if(!ok){fail(error?error:"family_command_stage_failed");return;}++commands;}
 precommit=snapshot(p,part,h,queued,&error)&&midiUnifiedEqual(before,queued)&&same()&&!bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history)))&&bridge_edit::top<Entry>(history)==previous;
 if(!precommit||!commands){fail("family_batch_precommit_snapshot_or_history_changed");return;}
 if(serial==~0ULL){fail("family_batch_serial_exhausted");return;}Receipt next;next.project=(uintptr_t)p;next.history=(uintptr_t)history;next.previous=(uintptr_t)previous;next.part=part;next.serial=++serial;next.request=r;swprintf_s(next.label,L"Codex MIDI family batch %lu %llu %llu",GetCurrentProcessId(),requestId,next.serial);
 receiptBefore=before;receiptAfter=MidiDynamicFrame{};receipt=std::move(next);receipt.unowned=true;submitAttempted=true;bridge_edit::submit(edit,p,receipt.label);submitted=true;void*top=bridge_edit::top<Entry>(history);
 bool owned=same()&&top&&top!=previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,receipt.label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));bool read=snapshot(p,part,h,after,&error);bool verified=read&&effect(r,before,after);const bool takeOk=takeRec&&!owned&&verified,takeNone=takeRec&&!owned&&!verified&&read&&midiUnifiedEqual(before,after);if(takeOk||takeNone){receipt.unowned=false;receipt.valid=false;}
 if(owned&&read){receiptAfter=after;receipt.top=(uintptr_t)top;receipt.valid=true;receipt.unowned=false;receipt.effectVerified=verified;}
 fprintf(f,"\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%d,\"requested_targets\":%d,\"precommit_unchanged\":true,\"history_ownership\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"undo_available\":%s,\"receipt\":\"%llu\",\"recovery_only_receipt\":%s,\"before_family_events\":",(owned||takeOk)&&verified?"true":"false",commands,r.count,owned?"true":"false",verified?"true":"false",read?"true":"false",receipt.valid?"true":"false",receipt.serial,receipt.valid&&!verified?"true":"false");emitRows(f,before);if(read)emitContract(f,after);emitMidiPartResolution(f,find);if(takeRec&&!owned)bridge_edit::takeReplyFields(f,takeOk,takeNone,true);fputs(",\"scope\":\"one explicit existing Part; linked contents acknowledged; full supported mixed Part payload/time/channel/release unchanged except requested family values; no selection/time/channel/create/remove\"}",f);clean();
 }catch(const std::bad_alloc&){fail(submitAttempted?"family_batch_submit_outcome_unknown_allocation_failed":"family_batch_allocation_failed_no_submission");}catch(const std::length_error&){fail(submitAttempted?"family_batch_submit_outcome_unknown_size_unrepresentable":"family_batch_size_unrepresentable_no_submission");}
}
static void control(FILE*f,const char*arg){
 char action[16]={};unsigned long long token=0;int n=0;if(!arg||sscanf(arg,"receipt=%llu:action=%15[a-z]%n",&token,action,&n)!=2||arg[n]||!token||token!=receipt.serial||(!receipt.valid&&!receipt.unowned)){controlError(f,"exact_live_family_batch_receipt_required");return;}
 bool undo=!strcmp(action,"undo"),keep=!strcmp(action,"retain"),inspect=!strcmp(action,"inspect"),reconcile=!strcmp(action,"reconcile");if(!undo&&!keep&&!inspect&&!reconcile){controlError(f,"family_batch_control_action_invalid");return;}
 using Entry=void*(*)(void*);using Flag=bool(*)(void*);auto*p=currentProjectOwned();
 if(keep){bool retained=retainKnown(f,(uintptr_t)p);if(p)p->release();if(!retained)controlError(f,"family_batch_known_success_owner_required_receipt_preserved");return;}
 auto*h=(const unsigned char*)GetModuleHandleW(nullptr);const char*error=nullptr;auto*history=p?checkedProjectHistory(p,&error):nullptr;auto*top=history?bridge_edit::top<Entry>(history):nullptr;
 bool undoAttempted=false;
 try{
 bool owned=receipt.valid&&p&&(uintptr_t)p==receipt.project&&history&&(uintptr_t)history==receipt.history&&top&&(uintptr_t)top==receipt.top&&ownedHistoryLabel(top,receipt.label)&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
 bool read=p&&(uintptr_t)p==receipt.project&&snapshot(p,receipt.part,h,queued,&error);bool unchanged=receipt.valid&&read&&midiUnifiedEqual(receiptAfter,queued);
 if(reconcile){
  if(receipt.valid){if(p)p->release();if(owned&&unchanged){receipt.effectVerified=effect(receipt.request,receiptBefore,queued);fputs("\"ok\":true,\"reconciled\":true,\"submitted\":false,\"already_bound_unchanged\":true}",f);}else controlError(f,"bound_family_receipt_changed_reconcile_will_not_rebase_user_edits");return;}
  read=read&&snapshot(p,receipt.part,h,after,&error)&&midiUnifiedEqual(queued,after);
  auto*current=currentProjectOwned();bool currentSame=current&&current==p;if(current)current->release();
  bool binding=currentSame&&p&&(uintptr_t)p==receipt.project&&history&&(uintptr_t)history==receipt.history&&!bridge_edit::historyBusy(slot<Flag>(history,14)(history));
  bool labelOwned=binding&&top&&(uintptr_t)top!=receipt.previous&&supportedHistoryEntry(top)&&ownedHistoryLabel(top,receipt.label);
  if(labelOwned&&read){receiptAfter=queued;receipt.top=(uintptr_t)top;receipt.valid=true;receipt.unowned=false;bool actual=effect(receipt.request,receiptBefore,queued);receipt.effectVerified=actual;fprintf(f,"\"ok\":true,\"reconciled\":true,\"submitted\":false,\"receipt\":\"%llu\",\"history_ownership\":true,\"effect_verified\":%s,\"recovery_only_receipt\":%s,\"undo_available\":true}",token,actual?"true":"false",actual?"false":"true");p->release();return;}
  bool alreadyRestored=binding&&read&&(uintptr_t)top==receipt.previous&&midiUnifiedEqual(receiptBefore,queued);
  if(alreadyRestored){receipt=Receipt{};fputs("\"ok\":true,\"reconciled\":true,\"submitted\":false,\"already_original_state\":true,\"receipt_resolved\":true}",f);p->release();return;}
  if(p)p->release();controlError(f,"family_batch_reconcile_ownership_or_current_snapshot_unresolved_receipt_preserved");return;
 }
 if(inspect){fprintf(f,"\"ok\":true,\"read_only\":true,\"receipt\":\"%llu\",\"history_ownership\":%s,\"current_matches_owned_after\":%s,\"unowned_submission\":%s,\"undo_available\":%s}",token,owned?"true":"false",unchanged?"true":"false",receipt.unowned?"true":"false",owned&&unchanged?"true":"false");if(p)p->release();return;}
 if(!owned||!unchanged){if(p)p->release();controlError(f,"family_batch_history_or_full_Part_changed_receipt_preserved");return;}
 undoAttempted=true;bool invoked=bridge_edit::step<Flag>(history,5);bool restored=invoked&&snapshot(p,receipt.part,h,queued,&error)&&midiUnifiedEqual(receiptBefore,queued)&&(uintptr_t)bridge_edit::top<Entry>(history)==receipt.previous;auto*fresh=currentProjectOwned();restored=restored&&fresh==p;if(fresh)fresh->release();
 fprintf(f,"\"ok\":%s,\"undo_called\":true,\"undo_result\":%s,\"restored_complete_mixed_snapshot\":%s}",restored?"true":"false",invoked?"true":"false",restored?"true":"false");p->release();if(restored)receipt=Receipt{};else{receipt.valid=false;receipt.unowned=true;}
 }catch(const std::bad_alloc&){if(p)p->release();controlAllocationFailure(f,"family_receipt_allocation_failed_preserved",undoAttempted);}catch(const std::length_error&){if(p)p->release();controlAllocationFailure(f,"family_receipt_size_unrepresentable_preserved",undoAttempted);}
}
}
