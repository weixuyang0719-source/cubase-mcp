#pragma once
#include <cmath>
namespace piano_inspector_transpose_plan {
struct Settings{int amount=0,top=127,bottom=0,key=0,scale=0,oldKey=0,oldScale=0;bool range=false,scaleCorrection=false;};
struct Result{bool available=false,referencePrewrite=false,pitchCommand=false;int pitch=0,reference=0;const char*error=nullptr;};
// Original1b8d6ac..1b8d890, current-provider (not explicit TransposeParams) branch.
// Mapping/nearest are supplied by original scale services, never a guessed GUI enum.
template<class Mapping,class Nearest>Result predict(const Settings&s,int stored,int reference,Mapping map,Nearest nearest){Result r;r.pitch=stored;r.reference=reference;
 if(stored<0||stored>127||s.amount< -127||s.amount>127||s.bottom<0||s.top>127||s.bottom>s.top){r.error="invalid_stored_pitch_or_provider_range";return r;}
 int pitch=stored+s.amount;
 if(s.scaleCorrection){
  // Original4407440 is an unbounded table index. Reject the group before calling
  // native code if the intermediate operand cannot address its128-element table.
  if(pitch<0||pitch>127){r.error="scale_intermediate_pitch_outside_original_table_0_to127";return r;}
  if(s.amount==0){int original=reference;if(!original){original=pitch;r.referencePrewrite=true;r.reference=pitch;}int candidate=std::abs(pitch-original)<=3?original:pitch;
   if(candidate&&nearest(pitch)!=pitch)pitch=candidate;
  }
  if(pitch<0||pitch>127){r.error="reference_candidate_outside_original_scale_table";return r;}pitch=map(pitch);
 }
 if(s.range){if(pitch>s.top)pitch-=12*((pitch-s.top-1)/12+1);if(pitch<s.bottom)pitch+=12*((s.bottom-pitch-1)/12+1);if(pitch>s.top)pitch=s.top;else if(pitch<s.bottom)pitch=s.bottom;}
 if(pitch<0||pitch>127){r.error="original_result_outside_MIDI_pitch_domain";return r;}
 r.pitch=pitch;r.pitchCommand=stored!=pitch;if(r.pitchCommand)r.reference=pitch;r.available=true;return r;
}
}
