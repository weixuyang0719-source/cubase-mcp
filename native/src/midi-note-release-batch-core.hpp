#pragma once
#include "midi-note-transform-core.hpp"
#include "midi-note-mute-operation.inc"
#include "midi-note-velocity-core.hpp"
// Fixed raw MIDI1 release values, original command + shared typed batch/receipt.
// Include after midi-note-velocity-core.hpp and native planned typed-field adapter.
namespace midi_release_batch {
struct Request { ExistingDeleteRequest scope; int value=0; };
static bool parse(const std::string&body,Request&r){
 r={};auto at=body.find(":release_velocity=");if(at==std::string::npos)return false;int n=0;int value=-1;
 if(sscanf(body.c_str()+at,":release_velocity=%d:%n",&value,&n)!=1||!n||value<0||value>127)return false;
 char canonical[64]{};snprintf(canonical,sizeof(canonical),":release_velocity=%d:",value);
 if((size_t)n!=strlen(canonical)||body.compare(at,n,canonical))return false;
 auto selection=body.substr(0,at)+":"+body.substr(at+n);
 if(!parseExistingDeleteRequest(selection.c_str(),r.scope)||r.scope.count<1||r.scope.count>midiNoteBatchCap)return false;
 for(int i=0;i<r.scope.count;++i)for(int j=0;j<i;++j)if(r.scope.ids[i]==r.scope.ids[j])return false;
 r.value=value;return true;
}
// Exact mutation of the three existing qualified release fields only. The full
// Unified equality still checks all ordinary fields/native times/families/order.
static bool projectRelease(MidiUnifiedSnapshot&s,const MidiNoteBatchItem*items,int count,int value){
 if(!s.complete||!items||count<0||count>midiNoteBatchCap||value<0||value>127)return false;
 double norm=midiExpectedEncodedValue(value);
 for(int i=0;i<count;++i){auto*x=midiUnifiedExtra(s,items[i].eventId);if(!x||x->kind!=MidiUnifiedNote)return false;
  x->releaseNorm=norm;x->releaseVelocity=value;x->releaseByte=value;}
 return true;
}
static bool effect(const MidiUnifiedSnapshot&before,const MidiUnifiedSnapshot&after,const MidiNoteBatchItem*items,int count,int value){
 auto expected=std::make_unique<MidiUnifiedSnapshot>(before);return projectRelease(*expected,items,count,value)&&midiUnifiedEqual(*expected,after);
}
struct Protection {
 unsigned pid=0;uintptr_t root=0,part=0;part_geometry::Frame before,after;
 midi_note_mute::States muteBefore,muteAfter;GrowVec<MidiNoteBatchItem> items;int count=0,value=0;bool afterCaptured=false;
 std::shared_ptr<note_expression_census::Frame> nestedBefore;
 bool captureBefore(BridgeUnknown*p){auto h=(const unsigned char*)GetModuleHandleW(nullptr);
  if(!part_geometry::capture(p,part,h,before)||!midi_note_mute::collect(before,h,muteBefore))return false;
  nestedBefore=midi_note_velocity::nestedSnapshot(p,part,h);
  return nestedBefore&&midiUnifiedEqual(before.part.all,*nestedBefore->part);
 }
 const char*plan(const Request&r,MidiNoteBatchRequest&out){
  out={};out.part=r.scope.part;value=r.value;count=0;
  if(value<0||value>127||!before.part.all.complete||r.scope.count<1||r.scope.count>midiNoteBatchCap)return "complete_release_batch_source_required";
  for(int i=0;i<r.scope.count;++i){auto id=r.scope.ids[i];auto*x=midiUnifiedExtra(before.part.all,id);auto*row=midiNoteTimeRow(before.part.all.read,id);
   if(!x||x->kind!=MidiUnifiedNote||!row||!row->vtableMatchesNoteClass||!row->valuesRead||!row->timeRead||!std::isfinite(x->releaseNorm)||x->releaseNorm<0||x->releaseNorm>1||x->releaseVelocity<0||x->releaseVelocity>127||x->releaseByte<0||x->releaseByte>127)return "release_targets_must_be_qualified_stored_Notes";
   for(int j=0;j<i;++j)if(r.scope.ids[j]==id)return "duplicate_release_batch_target";
   // Noncanonical normalized values with the same integer are real changes.
   if(x->releaseNorm==midiExpectedEncodedValue(value)&&x->releaseVelocity==value&&x->releaseByte==value)continue;
   out.items[out.count].eventId=id;items[count++]=out.items[out.count++];
  }return nullptr;
 }
 bool frameEffect(const part_geometry::Frame&b,const part_geometry::Frame&a){
  auto expected=std::make_unique<part_geometry::Frame>(b);
  return projectRelease(expected->part.all,items,count,value)&&projectRelease(expected->curves,items,count,value)&&part_geometry::same(*expected,a);
 }
 bool boundary(int phase){
  if(pid!=GetCurrentProcessId())return false;auto p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();return false;}
  auto frame=std::make_unique<part_geometry::Frame>();midi_note_mute::States mute;auto h=(const unsigned char*)GetModuleHandleW(nullptr);
  bool known=part_geometry::capture(p,part,h,*frame)&&midi_note_mute::collect(*frame,h,mute);
  auto nested=known?midi_note_velocity::nestedSnapshot(p,part,h):nullptr;p->release();
  if(!known||!midi_note_velocity::nestedUnchanged(nestedBefore,nested)||!midiUnifiedEqual(frame->part.all,*nested->part))return false;
  if(phase==0||phase==3)return part_geometry::same(before,*frame)&&midi_note_mute::same(muteBefore,mute);
  if(phase==1){after=*frame;muteAfter=mute;afterCaptured=true;return frameEffect(before,after)&&midi_note_mute::same(muteBefore,muteAfter);}
  return afterCaptured?part_geometry::same(after,*frame)&&midi_note_mute::same(muteAfter,mute):frameEffect(before,*frame)&&midi_note_mute::same(muteBefore,mute);
 }
 NativePlannedTypedFieldAdapter adapter(){
  NativePlannedTypedFieldAdapter a;
  a.qualify=[this](const MidiUnifiedSnapshot&s,const MidiNoteBatchItem*rows,int n){
   if(n!=count||!midiUnifiedEqual(before.part.all,s))return false;
   for(int i=0;i<n;++i)if(rows[i].eventId!=items[i].eventId)return false;return true;
  };
  a.stage=[this](BridgeUnknown*const*events,BridgeUnknown*context,BridgeUnknown*edit,const unsigned char*h){
   MidiNoteBatchStage staged{};for(int i=0;i<count;++i){const char*error=nullptr;
    if(!stageMidiNoteReleaseNormalized(events[i],context,edit,h,midiExpectedEncodedValue(value),&error)){staged.error=error;return staged;}
    ++staged.targets;++staged.commands;
   }staged.ready=true;staged.error=nullptr;return staged;
  };
  a.effect=[this](const MidiUnifiedSnapshot&b,const MidiUnifiedSnapshot&a){return effect(b,a,items,count,value);};
  a.emit=[this](FILE*f,const MidiUnifiedSnapshot&s){emitNativePlannedBatchRows(f,s,items,count);};
  a.units="stored_MIDI1_note_release_integer_0_to127; native_normalized_double_separately_reported";
  a.scope="explicit_existing_Note_release_only; original_command_one_Submit_and_shared_batch_owned_recovery";return a;
 }
 void emitPlan(FILE*f,const Request&r){
  fprintf(f,"\"release_velocity\":%d,\"requested_target_count\":%d,\"changed_target_count\":%d,\"all_known_Note_mute_states_guarded\":true,\"nested_NoteExpression_boundary_guard_qualified\":true,",value,r.scope.count,count);
 }
};
}
