#pragma once
// Native EQ alias provider only; descriptors/current values remain standard SDK reads.
#ifndef STRIP_EQ_ALIAS_RESOLVE
#define STRIP_EQ_ALIAS_RESOLVE parameterInScope
#endif
static bool stripEqAliasKey(uint32_t id,char*key,size_t n){
 if(id==3){strcpy_s(key,n,"eqs:bypass");return true;}
 const char*names[]={"on","type","gain","freq","q"};for(int g=0;g<5;++g){uint32_t first=23+g*4;if(id>=first&&id<first+4){sprintf_s(key,n,"eqs:band%u:%s",id-first+1,names[g]);return true;}}return false;
}
static bool stripEqAliasProfile(const StripStandardSnapshot&s){
 // Match the observed built-in four-band EQ semantic descriptors, not arbitrary Strip slot numbers.
 const char16_t*names[]={u"On",u"Type",u"Gain",u"Freq",u"Q"};
 for(int g=0;g<5;++g)for(int b=0;b<4;++b){auto*r=stripStandardRow(s,23+g*4+b);if(!r||stripStandardPolicy(r->info)!=0)return false;char16_t expected[64]={u'E',u'Q',u' ',(char16_t)(u'1'+b),u' '};for(int k=0;names[g][k];++k)expected[5+k]=names[g][k];if( compat_pins::compare(r->info.title,expected,sizeof(expected)))return false;}
 auto*b=stripStandardRow(s,3);return b&&(b->info.flags&(1<<16))&&stripStandardPolicy(b->info)==0;
}
static constexpr double kStripEqAliasSdkTol = 1e-6;
static double stripEqAliasExpectedSdk(void* ctrl, uint32_t id, double aliasNorm) {
 double plain = slot<double(*)(void*,uint32_t,double)>(ctrl, 12)(ctrl, id, aliasNorm);
 if (!std::isfinite(plain)) return aliasNorm;
 double rt = slot<double(*)(void*,uint32_t,double)>(ctrl, 13)(ctrl, id, plain);
 return (std::isfinite(rt) && rt >= 0 && rt <= 1) ? rt : aliasNorm;
}
static bool stripEqAliasSdkMatches(void* ctrl, uint32_t id, double aliasNorm, double sdkNorm) {
 if (!std::isfinite(aliasNorm) || !std::isfinite(sdkNorm) || sdkNorm < 0 || sdkNorm > 1) return false;
 if (sdkNorm == aliasNorm) return true;
 if (id >= 35 && id <= 38) {
  double expected = stripEqAliasExpectedSdk(ctrl, id, aliasNorm);
  if (fabs(sdkNorm - expected) <= 1e-9) return true;
 }
 return fabs(sdkNorm - aliasNorm) <= kStripEqAliasSdkTol;
}
static StripStandardEditResult stripEqAliasGesture(StripStandardTarget&t,uint32_t id,double value){
 StripStandardEditResult r;char key[80],resolved[256];int depth=0;if(!stripEqAliasKey(id,key,sizeof(key))){r.error="strip_eq_alias_parameter_not_supported";return r;}
 BridgeUnknown*p=STRIP_EQ_ALIAS_RESOLVE(t.channel,key,resolved,sizeof(resolved),&depth);if(!p){r.error="strip_eq_alias_unavailable";return r;}
 using Get=float(*)(void*);using Edit=void(*)(void*,bool);using Set=void(*)(void*,float,bool);
 double sdkBefore=slot<double(*)(void*,uint32_t)>(t.controller,14)(t.controller,id);float before=slot<Get>(p,28)(p);float wanted=(float)value;
 if(!std::isfinite(before)||before<0||before>1||!stripEqAliasSdkMatches(t.controller,id,(double)before,sdkBefore)||!std::isfinite(wanted)){p->release();r.error="strip_eq_alias_and_controller_baseline_disagree";return r;}
 slot<Edit>(p,15)(p,true);r.begin=OK;slot<Set>(p,29)(p,wanted,true);r.set=OK;r.notificationAttempted=true;
 float observed=slot<Get>(p,28)(p);slot<Edit>(p,15)(p,false);r.end=OK;
 r.after=slot<double(*)(void*,uint32_t)>(t.controller,14)(t.controller,id);
 r.controllerVerified=std::isfinite(observed)&&observed==wanted&&stripEqAliasSdkMatches(t.controller,id,(double)observed,r.after);
 r.accepted=r.controllerVerified?r.after:(double)observed;
 if(!r.controllerVerified){r.error="strip_eq_alias_sdk_cross_readback_failed";if(observed!=before){slot<Edit>(p,15)(p,true);slot<Set>(p,29)(p,before,true);float rollback=slot<Get>(p,28)(p);slot<Edit>(p,15)(p,false);if(rollback!=before)r.error="strip_eq_alias_local_rollback_failed";}}p->release();return r;
}
static bool stripEqAliasRestoreBaseline(StripStandardTarget&t,const StripStandardSnapshot&before,StripStandardSnapshot&after,const char**error){
 StripStandardSnapshot current;if(!stripStandardSnapshot(t.controller,current,error)||!stripEqAliasProfile(current))return false;
 std::vector<unsigned char> restoredRow(before.count > 0 ? (size_t)before.count : 0, 0);
 for(int i=0;i<before.count;++i){auto&x=before.rows[i];auto*y=stripStandardRow(current,x.info.id);if(!y||!stripStandardInfoEqual(x.info,y->info))return false;if(y->value==x.value||stripStandardPolicy(x.info)==1||stripStandardPolicy(x.info)==2)continue;
 if(fabs((double)(float)x.value-x.value)>kStripEqAliasSdkTol){if(error)*error="strip_eq_alias_baseline_not_exact_float";return false;}auto g=stripEqAliasGesture(t,x.info.id,x.value);if(g.error){if(error)*error=g.error;return false;}restoredRow[(size_t)i]=1;}
 if(!stripStandardSnapshot(t.controller,after,error)||!before.complete||!after.complete||before.count!=after.count){if(error)*error="strip_eq_alias_exact_compensation_unverified";return false;}
 for(int i=0;i<before.count;++i){
  auto&x=before.rows[i];auto&y=after.rows[i];
  if(!stripStandardInfoEqual(x.info,y.info)){if(error)*error="strip_eq_alias_exact_compensation_unverified";return false;}
  if(stripStandardPolicy(x.info)==1||stripStandardPolicy(x.info)==2)continue;
  const bool okVal = y.value == x.value || (restoredRow[(size_t)i] && stripEqAliasSdkMatches(t.controller, x.info.id, (double)(float)x.value, y.value));
  if(!okVal){if(error)*error="strip_eq_alias_exact_compensation_unverified";return false;}
 }
 if(error)*error=nullptr;return true;
}
