#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
namespace piano_inspector_length_core {
enum class Action{ScaleLength,ScaleLegato,Overlap,Freeze};
inline const char*name(Action a){return a==Action::ScaleLength?"scale_length":a==Action::ScaleLegato?"scale_legato":a==Action::Overlap?"overlap":"freeze_length";}
inline bool parse(const char*s,Action&a){if(!strcmp(s,"scale_length"))a=Action::ScaleLength;else if(!strcmp(s,"scale_legato"))a=Action::ScaleLegato;else if(!strcmp(s,"overlap"))a=Action::Overlap;else if(!strcmp(s,"freeze_length"))a=Action::Freeze;else return false;return true;}
inline bool amount(Action a,int n){return a==Action::Overlap?n>=-240&&n<=240:a==Action::Freeze?n==0:n>=0&&n<=100;}
inline int slider(Action a,int n){return a==Action::ScaleLength?n-100:n;}
inline int actionPercentage(int raw){return (raw+101)/2;}
inline int acceptedPercent(int requested){return 2*((requested+1)/2);}
inline bool bits(double a,double b){return ! compat_pins::compare(&a,&b,sizeof(a));}
// Exact original1bb48e0 arithmetic, with the intermediate rounding retained.
inline double correction(double oldCurrent,double oldCorrection,double newCurrent){volatile double original=oldCurrent+oldCorrection;volatile double delta=original-newCurrent;return delta;}
inline bool sourceCorrection(double b,double bc,double z,double zc){return std::isfinite(b)&&std::isfinite(bc)&&std::isfinite(z)&&std::isfinite(zc)&&z>0&&bits(correction(b,bc,z),zc);}
// Original LegatoSliding P<50 branch in kind0. P50 and higher also depend on
// native next-note/chord/Legato mode decisions; do not predict them by this helper.
inline bool predictedScale(int raw,double current,double oldCorrection,double&out){int p=actionPercentage(raw);if(raw< -100||raw>=0||p>=50)return false;volatile double baseline=current+oldCorrection;volatile double factor=double(p)/50.0;volatile double result=baseline*factor;out=result>0?double(result):1.0;return std::isfinite(out)&&out>0;}
enum class Phase{Attempted,Applied,CompensationApplied,UndoReady,MusicUndone,Unknown};
inline const char*phaseName(Phase p){switch(p){case Phase::Attempted:return"original_setter_result_pending";case Phase::Applied:return"applied";case Phase::CompensationApplied:return"formal_preference_compensation_action_applied";case Phase::UndoReady:return"original_owned_Undo_ready";case Phase::MusicUndone:return"music_restored_configuration_compensation_pending";default:return"unknown_no_replay";}}
}
