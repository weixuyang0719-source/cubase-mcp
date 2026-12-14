#pragma once
struct StripGroupRun {bool complete=false,ownedAfter=true;std::unique_ptr<StripStandardSnapshot> expected=std::make_unique<StripStandardSnapshot>();std::vector<StripGroupAttempt>attempts;};
template<class Ops>static StripGroupRun stripGroupExecute(Ops&o,const std::vector<StripGroupValue>&values,const StripStandardSnapshot&before,const char**error){
 StripGroupRun out;*out.expected=before;bool running=true;
 for(auto&v:values){if(!running)break;StripGroupAttempt a;a.id=v.id;a.skipped=v.noop;if(v.noop){out.attempts.push_back(a);continue;}
  if(!o.guard(*out.expected,error)){out.ownedAfter=false;running=false;break;}
  a.gesture=o.gesture(v.id,v.normalized);out.attempts.push_back(a);if(std::isfinite(a.gesture.accepted)&&a.gesture.accepted>=0&&a.gesture.accepted<=1)for(int k=0;k<out.expected->count;++k)if(out.expected->rows[k].info.id==v.id)out.expected->rows[k].value=a.gesture.accepted;
  auto actualStorage=std::make_unique<StripStandardSnapshot>();auto&actual=*actualStorage;const char*readError=nullptr;bool captured=o.snapshot(actual,&readError);bool matches=captured&&stripStandardEqual(*out.expected,actual)&&o.same();
  if(!matches){out.ownedAfter=false;running=false;if(error)*error=readError?readError:"strip_group_callback_coupling_or_identity_changed";break;}
  if(!o.afterStep(error)){out.ownedAfter=false;running=false;break;}
  if(!a.gesture.controllerVerified||a.gesture.error){running=false;if(error)*error=a.gesture.error?a.gesture.error:"strip_group_gesture_unverified";break;}
 }
 out.complete=running;return out;
}
