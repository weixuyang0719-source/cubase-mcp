#pragma once
#include <cmath>
#include <cstring>
namespace piano_time_effect {
enum class Action{FixedLengths,QuantizeLengths,StartLeft,StartRight,EndLeft,EndRight,Left,Right,OverlapMono,OverlapPoly,Reverse,DeleteDoubles,Legato};
struct Command{const char*wire,*category,*name,*manual;Action action;};
static const Command commands[]={
 {"fixed_lengths","MIDI","Fixed Lengths","manual:fixing_midi_note_lengths",Action::FixedLengths},
 {"quantize_lengths","Quantize Category","Quantize Lengths","F0236/F1060",Action::QuantizeLengths},
 {"start_left","Nudge","Start Left","F0231",Action::StartLeft},
 {"start_right","Nudge","Start Right","F0232",Action::StartRight},
 {"end_left","Nudge","End Left","F0233",Action::EndLeft},
 {"end_right","Nudge","End Right","F0234",Action::EndRight},
 {"left","Nudge","Left","F0230",Action::Left},
 {"right","Nudge","Right","F0230",Action::Right},
 {"overlap_mono","MIDI","Delete Overlaps (mono)","F1063",Action::OverlapMono},
 {"overlap_poly","MIDI","Delete Overlaps (poly)","F1063",Action::OverlapPoly},
 {"legato","MIDI","Legato","F1060",Action::Legato},
 {"reverse","MIDI","Reverse","F1070",Action::Reverse},
 {"delete_doubles","MIDI","Delete Doubles","F1065",Action::DeleteDoubles}};
inline bool function(Action a){return a==Action::Legato||a==Action::Reverse||a==Action::DeleteDoubles;}
inline bool overlap(Action a){return a==Action::OverlapMono||a==Action::OverlapPoly;}
inline const Command*find(const char*s){for(auto&c:commands)if(!strcmp(c.wire,s))return &c;return nullptr;}
struct Note{double nativeStart=0,nativeLength=0,start=0,duration=0,formalEnd=0;};
inline bool valid(const Note&n){return std::isfinite(n.nativeStart)&&std::isfinite(n.nativeLength)&&n.nativeLength>0&&std::isfinite(n.start)&&std::isfinite(n.duration)&&n.duration>0&&std::isfinite(n.formalEnd)&&n.formalEnd>n.start;}
inline bool role(Action a,const Note&b,const Note&z){
 if(!valid(b)||!valid(z))return false;
 switch(a){
 case Action::Legato:return b.nativeStart==z.nativeStart&&b.start==z.start;
 case Action::Reverse:return b.nativeLength==z.nativeLength;
 case Action::DeleteDoubles:return false;
 case Action::OverlapMono:case Action::OverlapPoly:return b.nativeStart==z.nativeStart&&b.start==z.start&&z.nativeLength<=b.nativeLength&&z.formalEnd<=b.formalEnd;
 case Action::Left:return b.nativeLength==z.nativeLength&&z.nativeStart<=b.nativeStart&&z.start<=b.start;
 case Action::Right:return b.nativeLength==z.nativeLength&&z.nativeStart>=b.nativeStart&&z.start>=b.start;
 case Action::FixedLengths:case Action::QuantizeLengths:return b.nativeStart==z.nativeStart&&b.start==z.start;
 case Action::EndLeft:return b.nativeStart==z.nativeStart&&b.start==z.start&&z.nativeLength<=b.nativeLength&&z.formalEnd<=b.formalEnd;
 case Action::EndRight:return b.nativeStart==z.nativeStart&&b.start==z.start&&z.nativeLength>=b.nativeLength&&z.formalEnd>=b.formalEnd;
 case Action::StartLeft:return z.formalEnd==b.formalEnd&&z.nativeStart<=b.nativeStart&&z.nativeLength>=b.nativeLength&&z.start<=b.start;
 case Action::StartRight:return z.formalEnd==b.formalEnd&&z.nativeStart>=b.nativeStart&&z.nativeLength<=b.nativeLength&&z.start>=b.start;
 }return false;
}
}
