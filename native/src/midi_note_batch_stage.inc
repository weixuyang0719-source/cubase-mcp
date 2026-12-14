// Independent batch stage: one caller-owned formal aggregate, no Submit or retained references.
#include "midi-note-mute-stage.inc"
#include "bridge-grow-array.hpp"
static const int midiNoteBatchCap=bridge_ceiling::kRequestItems;   // build 45: was 64 per request; now the named memory-safety ceiling
struct MidiNoteBatchItem{uintptr_t eventId=0;bool move=false,length=false,pitch=false,velocity=false,mute=false,muteValue=false,ccValue=false;double start=0,duration=0;int pitchValue=0,velocityValue=0,ccValueValue=0;};
struct MidiNoteBatchStage{int targets=0,commands=0;bool ready=false;const char*error="not_staged";};
static MidiNoteBatchStage stageMidiNoteBatch(const MidiNoteBatchItem*items,BridgeUnknown*const*events,int count,BridgeUnknown*partContext,BridgeUnknown*edit,const unsigned char*host,bool allowZeroVelocity=false){
 MidiNoteBatchStage out;if(!items||!events||!partContext||!edit||count<1||count>midiNoteBatchCap){out.error="invalid_batch_scope_or_null_edit";return out;}
 if(!midiNoteTimeBinary(host)||!midiEventValueBinary(host)||!midiNoteTimeEditModeZero(edit,host)){out.error="unsupported_batch_binary_or_mode";return out;}
 // Validate every requested existing object before enqueueing the first command.
 std::unordered_set<uintptr_t> seenIds;try{seenIds.reserve(size_t(count));}catch(...){out.error="batch_allocation_failed_no_write";return out;}
 for(int i=0;i<count;++i){const auto&t=items[i];if(!events[i]||(uintptr_t)events[i]!=t.eventId){out.error="batch_existing_event_identity_mismatch";return out;}if(!seenIds.insert(t.eventId).second){out.error="duplicate_batch_note";return out;}
  if(t.ccValue){int number=0,value=0;double normalized=0;if(t.move||t.length||t.pitch||t.velocity||t.mute||t.ccValueValue<0||t.ccValueValue>127||!midiControllerRawFields(events[i],host,midiControllerRawLayout(host),&number,&value,&normalized)){out.error="batch_CC_value_only_role_or_range_mismatch";return out;}continue;}
  int pitch=0,velocity=0;double normalized=0;if(!midiNoteRawFields(events[i],host,midiNoteRawLayout(host),&pitch,&velocity,&normalized)){out.error="batch_target_not_a_stored_note";return out;}
  if(!(t.move||t.length||t.pitch||t.velocity||t.mute)||(t.move&&(!std::isfinite(t.start)||t.start<0||t.start>1000000))||(t.length&&(!std::isfinite(t.duration)||t.duration<=0||t.duration>1000000))||(t.pitch&&(t.pitchValue<0||t.pitchValue>127))||(t.velocity&&(t.velocityValue<(allowZeroVelocity?0:1)||t.velocityValue>127))){out.error="batch_field_out_of_range_no_clipping";return out;}}
 out.ready=true;
 for(int i=0;i<count;++i){const auto&t=items[i];if(t.ccValue){MidiEventValueChange change;change.ccValue=true;change.ccValueValue=t.ccValueValue;auto value=stageMidiExistingEventValue(events[i],partContext,edit,host,change);if(value.error){out.error=value.error;return out;}++out.commands;++out.targets;continue;}if(t.move||t.length){auto time=stageMidiExistingNoteTime(events[i],partContext,edit,host,t.move,t.start,t.length,t.duration);if(time.error){out.error=time.error;return out;}out.commands+=(t.move?1:0)+(t.length?1:0);}
  if(t.pitch||t.velocity){MidiEventValueChange change;change.pitch=t.pitch;change.velocity=t.velocity;change.pitchValue=t.pitchValue;change.velocityValue=t.velocityValue;auto value=stageMidiExistingEventValue(events[i],partContext,edit,host,change);if(value.error){out.error=value.error;return out;}out.commands+=(t.pitch?1:0)+(t.velocity?1:0);}if(t.mute){if(!stageMidiNoteMute(events[i],partContext,edit,host,t.muteValue)){out.error="formal_mute_stage_refused";return out;}++out.commands;}++out.targets;}
 out.error=nullptr;return out;
}
