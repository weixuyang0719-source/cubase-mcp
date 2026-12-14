#pragma once
#include <memory>
namespace midi_note_transform {
struct Request{ExistingDeleteRequest scope;int semitones=0,velocity=0;};
static bool parse(const std::string&body,Request&r){auto at=body.find(":transpose_semitones=");if(at==std::string::npos)return false;int n=0;if(sscanf(body.c_str()+at,":transpose_semitones=%d:velocity_delta=%d:%n",&r.semitones,&r.velocity,&n)!=2||!n||r.semitones< -127||r.semitones>127||r.velocity< -127||r.velocity>127||(!r.semitones&&!r.velocity))return false;char canonical[96];snprintf(canonical,sizeof(canonical),":transpose_semitones=%d:velocity_delta=%d:",r.semitones,r.velocity);if((size_t)n!=strlen(canonical)||body.compare(at,n,canonical))return false;auto selection=body.substr(0,at)+":"+body.substr(at+n);return parseExistingDeleteRequest(selection.c_str(),r.scope)&&r.scope.count>=1&&r.scope.count<=midiNoteBatchCap;}
static const char*plan(const MidiUnifiedSnapshot&before,const Request&r,MidiNoteBatchRequest&out){if(!before.complete||r.scope.count<1||r.scope.count>midiNoteBatchCap)return "complete_known_transform_source_required";out={};out.part=r.scope.part;out.count=r.scope.count;
 for(int i=0;i<out.count;++i){auto id=r.scope.ids[i];auto x=midiUnifiedExtra(before,id);const MidiNoteRow*row=nullptr;for(int j=0;j<before.read.count;++j)if(before.read.rows[j].eventId==id)row=&before.read.rows[j];if(!x||x->kind!=MidiUnifiedNote||!row||!row->vtableMatchesNoteClass||!row->valuesRead||!row->timeRead)return "transform_targets_must_be_explicit_readable_stored_Notes";for(int j=0;j<i;++j)if(r.scope.ids[j]==id)return "duplicate_transform_target";
  auto&t=out.items[i];t.eventId=id;t.pitch=r.semitones!=0;t.velocity=r.velocity!=0;t.pitchValue=row->pitch+r.semitones;t.velocityValue=row->velocity+r.velocity;
  if((t.pitch&&(t.pitchValue<0||t.pitchValue>127))||(t.velocity&&(t.velocityValue<1||t.velocityValue>127)))return "transform_out_of_range_refuse_entire_batch_no_clipping";
 }return nullptr;
}
template<class Read>static void updateRead(Read&read,const MidiNoteBatchItem*items,int count){for(int i=0;i<count;++i)for(int j=0;j<read.count;++j)if(read.rows[j].eventId==items[i].eventId){auto&r=read.rows[j];if(items[i].pitch)r.pitch=items[i].pitchValue;if(items[i].velocity){r.velocity=items[i].velocityValue;r.velocityNormalized=midiExpectedEncodedValue(items[i].velocityValue);}}}
template<class Snapshot>static bool update(Snapshot&s,const MidiNoteBatchItem*items,int count){updateRead(s.read,items,count);for(int i=0;i<count;++i){auto x=midiUnifiedExtra(s,items[i].eventId);if(!x)return false;if(items[i].pitch)x->typedWord=(unsigned short)items[i].pitchValue;if(items[i].velocity)x->typedNorm=midiExpectedEncodedValue(items[i].velocityValue);}return true;}
static bool effect(const part_geometry::Frame&before,const part_geometry::Frame&after,const MidiNoteBatchItem*items,int count){auto expected=std::make_unique<part_geometry::Frame>(before);return update(expected->part.all,items,count)&&update(expected->curves,items,count)&&part_geometry::same(*expected,after);}
struct Protection{unsigned pid=0;uintptr_t root=0,part=0;part_geometry::Frame before,after;GrowVec<MidiNoteBatchItem> items;int count=0;bool afterCaptured=false;
 bool boundary(int phase){if(pid!=GetCurrentProcessId())return false;auto project=currentProjectOwned();if(!project||(uintptr_t)project!=root){if(project)project->release();return false;}auto frame=std::make_unique<part_geometry::Frame>();bool known=part_geometry::capture(project,part,(const unsigned char*)GetModuleHandleW(nullptr),*frame);project->release();if(!known)return false;
  if(phase==0||phase==3)return part_geometry::same(before,*frame);
  if(phase==1){after=*frame;afterCaptured=true;return effect(before,after,items,count);}
  return afterCaptured?part_geometry::same(after,*frame):effect(before,*frame,items,count);
 }
};
}
