#pragma once
#include <unordered_set>
// Same three value actions and mode contracts. Counts are representability /
// allocation bounds, never a musical target quota. The mailbox remains bounded;
// filtered callers use a short native selector, not a long list of event IDs.
namespace midi_processing_dynamic {
static bool supported(MidiContentAction a){return a==MidiContentAction::ProcessVelocity||a==MidiContentAction::ProcessRelease||a==MidiContentAction::ProcessCCValues;}
struct Selector { int kind=0,channel=-1,low=0,high=127; double start=0,end=0; std::vector<int>controllers; };
struct Request {
 MidiNoteReadArgument part; MidiContentAction action{};
 midi_note_velocity::Request velocity; midi_cc_values::Request cc; midi_release_batch::Request release;
 std::vector<uintptr_t>ids; Selector selector; bool filtered=false; uint64_t fingerprint=0; int expectedCount=0;
};
static bool hex(const std::string&s,uint64_t&out,bool nonzero=true){
 if(s.empty()||s.size()>16)return false;out=0;for(char c:s){unsigned n=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;if(n>15)return false;out=out*16+n;}
 char b[20]{};snprintf(b,sizeof(b),"%llx",(unsigned long long)out);return (!nonzero||out)&&s==b;
}
static std::vector<std::string> split(const std::string&s,char delimiter){std::vector<std::string>v;size_t at=0;for(;;){auto n=s.find(delimiter,at);v.push_back(s.substr(at,n==std::string::npos?n:n-at));if(n==std::string::npos)return v;at=n+1;}}
static bool scalar(const std::string&s,double&out){char*end=nullptr;out=strtod(s.c_str(),&end);if(s.empty()||!end||*end||!std::isfinite(out)||out< -1000000||out>1000000)return false;char canonical[64]{};snprintf(canonical,sizeof(canonical),"%.17g",out);return s==canonical;}
static bool parseSelector(const std::string&s,Selector&out){
 auto v=split(s,',');if(v.size()!=7||!midi_cc_values::integer(v[0],1,2,out.kind)||!midi_cc_values::integer(v[1],-1,15,out.channel)||!scalar(v[2],out.start)||!scalar(v[3],out.end)||!(out.end>out.start)||!midi_cc_values::integer(v[4],0,127,out.low)||!midi_cc_values::integer(v[5],out.low,127,out.high))return false;
 if(out.kind==1)return v[6]=="-";
 if(out.low!=0||out.high!=127)return false;int previous=-1;for(auto&n:split(v[6],'.')){int number=0;if(!midi_cc_values::integer(n,0,127,number)||number<=previous)return false;out.controllers.push_back(number);previous=number;}return !out.controllers.empty();
}
static bool parse(const MidiContentRequest&source,Request&r)try{
 r={};r.action=source.action;if(!supported(r.action))return false;
 auto at=source.body.find(":event_ids=");r.filtered=at==std::string::npos;
 if(r.filtered)at=source.body.find(":processing_selector=");if(at==std::string::npos)return false;
 // Reuse the original exact mode parser with one placeholder ID. Only its
 // parameter parser is used; the placeholder is never a target or native call.
 auto parameterBody=source.body.substr(0,at)+":event_ids=1";bool valid=false;
 if(r.action==MidiContentAction::ProcessVelocity){valid=midi_note_velocity::parse(parameterBody,r.velocity);r.part=r.velocity.scope.part;}
 else if(r.action==MidiContentAction::ProcessCCValues){valid=midi_cc_values::parse(parameterBody,r.cc);r.part=r.cc.scope.part;}
 else{valid=midi_release_batch::parse(parameterBody,r.release);r.part=r.release.scope.part;}
 if(!valid||!r.part.hasPartPath||!r.part.hasPartId||r.part.hasPart)return false;
 if(!r.filtered){std::unordered_set<uintptr_t>seen;for(auto&s:split(source.body.substr(at+11),',')){uint64_t id=0;if(!hex(s,id)||!seen.insert((uintptr_t)id).second||r.ids.size()==INT_MAX)return false;r.ids.push_back((uintptr_t)id);}return !r.ids.empty();}
 auto fields=split(source.body.substr(at+1),':');if(fields.size()!=3||fields[0].rfind("processing_selector=",0)!=0||fields[1].rfind("frame_fingerprint=",0)!=0||fields[2].rfind("expected_matches=",0)!=0)return false;
 if(!parseSelector(fields[0].substr(20),r.selector)||!hex(fields[1].substr(18),r.fingerprint,false)||!midi_cc_values::integer(fields[2].substr(17),1,INT_MAX,r.expectedCount))return false;
 return r.selector.kind==(r.action==MidiContentAction::ProcessCCValues?2:1);
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
static bool matches(const Selector&s,const MidiNoteRow&r,const MidiUnifiedEventExtra&x){return x.kind==s.kind&&(s.channel<0||s.channel==x.channel)&&s.start<=r.start&&r.start<s.end&&(s.kind==1?(s.low<=x.typedWord&&x.typedWord<=s.high):std::binary_search(s.controllers.begin(),s.controllers.end(),(int)x.typedWord));}
struct Plan {std::vector<uintptr_t>requested;std::vector<MidiNoteBatchItem>items;};
static const char*plan(const MidiDynamicFrame&s,const std::vector<double>&nativeOnsets,const Request&r,Plan&out)try{
 out={};if(!s.complete||s.read.count<0||s.read.rows.size()!=size_t(s.read.count)||s.extra.size()!=size_t(s.read.count)||nativeOnsets.size()!=size_t(s.read.count))return "complete_dynamic_processing_source_required";
 if(r.filtered){for(int i=0;i<s.read.count;++i)if(matches(r.selector,s.read.rows[i],s.extra[i]))out.requested.push_back(s.read.rows[i].eventId);if(out.requested.size()!=size_t(r.expectedCount))return "native_filtered_target_count_changed_no_submission";}else out.requested=r.ids;
 if(out.requested.empty())return "nonempty_processing_set_required";
 double low=0,high=0;bool ramp=r.action==MidiContentAction::ProcessVelocity&&r.velocity.mode=="ramp_by_native_onset";
 for(size_t i=0;i<out.requested.size();++i){int at=midiDynamicIndex(s.read,out.requested[i]);if(at<0)return "processing_target_not_in_fresh_Part";auto&row=s.read.rows[at];auto&x=s.extra[at];
  if(r.action==MidiContentAction::ProcessCCValues){if(x.kind!=MidiUnifiedCC||!row.isController||!row.controllerValuesRead||!row.timeRead)return "CC_value_targets_require_explicit_stored_CC_not_other_family";}
  else if(x.kind!=MidiUnifiedNote||!row.vtableMatchesNoteClass||!row.valuesRead||!row.timeRead)return "processing_targets_require_qualified_stored_Notes";
  if(ramp){double t=nativeOnsets[at];if(!std::isfinite(t))return "stored_native_onset_source_required";if(!i)low=high=t;else{low=(std::min)(low,t);high=(std::max)(high,t);}}
 }
 if(ramp&&(!(high>low)||!std::isfinite(high-low)))return "ramp_requires_two_distinct_finite_native_onsets_no_submission";
 // Compute and range-check the ENTIRE matched set before enqueueing anything.
 // Ramp endpoints belong to this whole set, regardless of helper stage slices.
 for(auto id:out.requested){int at=midiDynamicIndex(s.read,id);auto&row=s.read.rows[at];auto&x=s.extra[at];MidiNoteBatchItem item{};item.eventId=id;int next=0;
  if(r.action==MidiContentAction::ProcessVelocity){if(!(ramp?midi_note_velocity::rampDesired(r.velocity,nativeOnsets[at],low,high,next):midi_note_velocity::desired(r.velocity,row.velocity,next)))return "velocity_result_out_of_range_refuse_entire_batch_no_submission";if(next==row.velocity)continue;item.velocity=true;item.velocityValue=next;}
  else if(r.action==MidiContentAction::ProcessCCValues){if(r.cc.mode=="sustain_switch"?row.controller!=64:!midi_cc_values::numericAllowed(row.controller))return "CC_number_policy_refuses_switch_bank_parameter_or_channel_mode";if(!midi_cc_values::desired(r.cc,row.controller,row.controllerValue,next))return "CC_value_out_of_range_refuse_entire_batch_no_submission";if(next==row.controllerValue)continue;item.ccValue=true;item.ccValueValue=next;}
  else{next=r.release.value;if(!std::isfinite(x.releaseNorm)||x.releaseNorm<0||x.releaseNorm>1||x.releaseByte<0||x.releaseByte>127||x.releaseVelocity<0||x.releaseVelocity>127)return "release_targets_must_be_qualified_stored_Notes";if(x.releaseNorm==midiExpectedEncodedValue(next)&&x.releaseByte==next&&x.releaseVelocity==next)continue;}
  out.items.push_back(item);
 }return nullptr;
}catch(const std::bad_alloc&){return "dynamic_processing_allocation_failed_no_submission";}catch(const std::length_error&){return "dynamic_processing_size_unrepresentable_no_submission";}
static bool project(MidiDynamicFrame&s,const Request&r,const Plan&p){
 for(auto&t:p.items){int at=midiDynamicIndex(s.read,t.eventId);if(at<0)return false;auto&row=s.read.rows[at];auto&x=s.extra[at];
  if(r.action==MidiContentAction::ProcessVelocity){row.velocity=t.velocityValue;row.velocityNormalized=midiExpectedEncodedValue(t.velocityValue);x.typedNorm=row.velocityNormalized;}
  else if(r.action==MidiContentAction::ProcessCCValues){row.controllerValue=t.ccValueValue;row.controllerNormalized=midiExpectedEncodedValue(t.ccValueValue);x.typedNorm=row.controllerNormalized;}
  else{x.releaseNorm=midiExpectedEncodedValue(r.release.value);x.releaseVelocity=r.release.value;x.releaseByte=r.release.value;}
 }return true;
}
}
