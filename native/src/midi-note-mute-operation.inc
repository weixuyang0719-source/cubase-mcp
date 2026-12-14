#pragma once
#include <vector>
#include <unordered_map>
#include <stdexcept>
namespace midi_note_mute{
struct Request{ExistingDeleteRequest scope;std::string mode;bool hasExpected=false;int expectedCount=0;GrowVec<uintptr_t> expectedIds;GrowVec<unsigned char> expectedMuted;std::unordered_map<uintptr_t,int> expectedAt;};   // build 45: was [64]
static bool parse(const std::string&body,Request&r,bool inspect){
 std::string selection=body;r.mode="inspect";r.hasExpected=false;r.expectedCount=0;const std::string key=":expected_note_mutes=";auto expectedAt=selection.find(key);
 if(expectedAt!=std::string::npos){if(inspect||selection.find(key,expectedAt+1)!=std::string::npos)return false;auto end=selection.find(':',expectedAt+key.size());if(end==std::string::npos)return false;auto values=selection.substr(expectedAt+key.size(),end-expectedAt-key.size());r.hasExpected=true;size_t at=0;
  while(at<values.size()){auto stop=values.find(';',at);if(stop==std::string::npos)stop=values.size();auto row=values.substr(at,stop-at);auto comma=row.find(',');if(r.expectedCount>=midiNoteBatchCap||comma==std::string::npos||comma<1||comma>16||row.size()!=comma+2||(row.back()!='0'&&row.back()!='1'))return false;uintptr_t id=0;for(size_t i=0;i<comma;++i){char c=row[i];unsigned digit=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:16;if(digit>15||id>(UINTPTR_MAX-digit)/16)return false;id=id*16+digit;}if(!id)return false;if(!r.expectedAt.emplace(id,r.expectedCount).second)return false;r.expectedIds[r.expectedCount]=id;r.expectedMuted[r.expectedCount++]=row.back()=='1';if(stop==values.size())break;at=stop+1;if(at==values.size())return false;
  }if(!r.expectedCount)return false;selection.erase(expectedAt,end-expectedAt);
 }
 if(!inspect){auto at=selection.find(":mute_mode=");auto end=at==std::string::npos?at:selection.find(':',at+11);if(at==std::string::npos||end==std::string::npos)return false;r.mode=selection.substr(at+11,end-at-11);if(r.mode!="mute"&&r.mode!="unmute"&&r.mode!="toggle")return false;selection.erase(at,end-at);}
 return parseExistingDeleteRequest(selection.c_str(),r.scope)&&r.scope.count>=1&&r.scope.count<=midiNoteBatchCap&&(!r.hasExpected||r.expectedCount==r.scope.count);
}
struct State{uintptr_t part=0,id=0;bool muted=false;};
using States=std::vector<State>;
template<class Snapshot>static bool append(const Snapshot&s,const unsigned char*h,States&out){if(!s.complete)return false;for(int i=0;i<s.read.count;++i){auto&r=s.read.rows[i];if(!r.vtableMatchesNoteClass)continue;bool value=false;if(!readMidiNoteMute((BridgeUnknown*)r.eventId,h,value))return false;out.push_back({s.partId,r.eventId,value});}return true;}
// D79. Exactly one complete Part's read-only Note run. Same guard as the
// dynamic Part snapshot. No message dispatch, edit, or submit in this window.
// Reuse only page metadata. Each row still qualifies and reads the Note twice.
template<class Snapshot>static bool appendReadOnlyPart(const Snapshot&s,const unsigned char*h,States&out){
 bool ok=false;
 auto read=[&]{
  NativeRegionCacheScope regions;
  ok=append(s,h,out);
 };
 return nativeGuardedWindow(read,"midi_note_mute_part_snapshot")&&ok;
}
// D82. Exactly one synchronous observation. No edit, staging, history
// step, user interaction or submission in this window. Each new boundary
// still traverses and reads every original field. An outer suspension wins.
static bool FrameReadOnly(const part_geometry::Frame&frame,const unsigned char*h,States&out){out.clear();if(!append(frame.part.all,h,out))return false;for(auto&p:frame.peers)if(!append(p.frame.part.all,h,out))return false;return true;}
static bool collect(const part_geometry::Frame&frame,const unsigned char*h,States&out){
 bool complete=false;
 auto observe=[&]{
  NativeRegionCacheScope regions;
  complete=FrameReadOnly(frame,h,out);
 };
 return nativeGuardedWindow(observe,"midi_note_mute_protection_frame")&&complete;
}
static bool same(const States&a,const States&b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(a[i].part!=b[i].part||a[i].id!=b[i].id||a[i].muted!=b[i].muted)return false;return true;}
static const State*find(const States&s,uintptr_t part,uintptr_t id){for(auto&r:s)if(r.part==part&&r.id==id)return &r;return nullptr;}
// D79. A fresh index of the observed rows for this comparison only.
// Match the original find() even for duplicate keys. Order-sensitive callers
// continue to use same(). Index storage is optional, never a size constraint.
struct StateKey{
 uintptr_t part,id;
 bool operator==(StateKey b)const noexcept{return part==b.part&&id==b.id;}
};
struct StateKeyHash{
 size_t operator()(StateKey k)const noexcept{
  return std::hash<uintptr_t>{}(k.part)^(std::hash<uintptr_t>{}(k.id)+0x9e3779b9u+(k.part<<6)+(k.part>>2));
 }
};
static bool sameByKey(const States&expected,const States&observed){
 if(expected.size()!=observed.size())return false;
 if(observed.size()>128){
  try{
   std::unordered_map<StateKey,bool,StateKeyHash> first;
   first.reserve(observed.size());
   for(const auto&row:observed)first.try_emplace(StateKey{row.part,row.id},row.muted);
   for(const auto&row:expected){
    auto it=first.find(StateKey{row.part,row.id});
    if(it==first.end()||it->second!=row.muted)return false;
   }
   return true;
  }catch(const std::bad_alloc&){/* use the allocation-free comparison below */}
   catch(const std::length_error&){/* likewise */}
 }
 for(const auto&row:expected){
  auto*other=find(observed,row.part,row.id);
  if(!other||other->muted!=row.muted)return false;
 }
 return true;
}
struct Protection{
 unsigned pid=0;uintptr_t root=0,part=0;part_geometry::Frame before,after;States source,expected,observed;GrowVec<MidiNoteBatchItem> items;int count=0;bool afterCaptured=false;
 bool captureBefore(BridgeUnknown*p){auto h=(const unsigned char*)GetModuleHandleW(nullptr);return part_geometry::capture(p,part,h,before)&&collect(before,h,source);}
 const char*plan(const Request&r,MidiNoteBatchRequest&out){
  if(r.hasExpected){if(r.expectedCount!=r.scope.count)return "expected_Note_mute_ID_set_must_equal_requested_ID_set";for(int i=0;i<r.scope.count;++i){auto*state=find(source,part,r.scope.ids[i]);int expectedIndex=-1;{auto hit=r.expectedAt.find(r.scope.ids[i]);if(hit!=r.expectedAt.end()&&hit->second<r.expectedCount&&r.expectedIds[hit->second]==r.scope.ids[i])expectedIndex=hit->second;}if(!state||expectedIndex<0||state->muted!=r.expectedMuted[expectedIndex])return "expected_Note_mute_state_CAS_conflict_before_staging";}}
  out={};out.part=r.scope.part;expected=source;count=0;for(int i=0;i<r.scope.count;++i){auto id=r.scope.ids[i];for(int j=0;j<i;++j)if(id==r.scope.ids[j])return "duplicate_Note_mute_ID";auto row=find(source,part,id);if(!row)return "mute_ID_not_a_formally_readable_stored_Note_in_target_Part";if(r.mode=="inspect")continue;bool desired=r.mode=="toggle"?!row->muted:r.mode=="mute";if(desired==row->muted)continue;auto&t=out.items[out.count++];t.eventId=id;t.mute=true;t.muteValue=desired;items[count++]=t;for(auto&e:expected)if(e.part==part&&e.id==id)e.muted=desired;}return nullptr;}
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}auto frame=std::make_unique<part_geometry::Frame>();States now;auto h=(const unsigned char*)GetModuleHandleW(nullptr);bool ok=part_geometry::capture(p,part,h,*frame)&&collect(*frame,h,now);p->release();if(!ok)return false;if(phase==0||phase==3)return part_geometry::same(before,*frame)&&same(now,source);if(phase==1){after=*frame;observed=now;afterCaptured=true;return part_geometry::same(before,after)&&same(now,expected);}return afterCaptured?part_geometry::same(after,*frame)&&same(now,observed):part_geometry::same(before,*frame)&&same(now,expected);}
 void emit(FILE*f,const Request&r){fprintf(f,"\"expected_Note_mute_state_supplied\":%s,\"expected_Note_mute_state_matched\":%s,",r.hasExpected?"true":"false",r.hasExpected?"true":"null");fputs("\"note_mute_state_source\":\"formal_generic_getter14_primary158\",\"mute_action\":",f);jsonString(f,r.mode.c_str());fprintf(f,",\"changed_target_count\":%d,\"requested_note_mute_states\":[",count);for(int i=0;i<r.scope.count;++i){if(i)fputc(',',f);auto id=r.scope.ids[i];auto a=find(source,part,id),b=find(expected,part,id);fprintf(f,"{\"event_id\":\"%llx\",\"known\":true,\"before_muted\":%s,\"requested_muted\":%s}",(unsigned long long)id,a&&a->muted?"true":"false",b&&b->muted?"true":"false");}fputs("],\"all_known_Note_mute_states_guarded\":true,\"nested_NoteExpression_preservation_verified\":false,\"audible_playback_verified\":false,",f);}
};
}
