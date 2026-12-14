#pragma once
#include "midi-family-point-duration-policy.inc"
// Include after cc_envelope_snapshot.inc and PartStartFrame. Serialized host thread only.
// Build 45: ids were a fixed [128] (and the wire 4096 bytes); now any count up to the named memory-safety ceiling.
// idAt maps id -> index for the parsed set (O(1) membership on the UI thread); a hand-built request without it
// falls back to the exact old linear scan.
struct ExistingDeleteRequest{MidiNoteReadArgument part;GrowVec<uintptr_t> ids;int count=0;std::unordered_map<uintptr_t,int> idAt;};
static bool parseExistingDeleteRequest(const char*arg,ExistingDeleteRequest&r){
 r=ExistingDeleteRequest{};if(!arg||!*arg||strlen(arg)>=bridge_ceiling::kWireBytes)return false;char scope[4096]={};size_t used=0;bool seen=false;
 for(const char*c=arg;*c;){const char*e=strchr(c,':');size_t n=e?(size_t)(e-c):strlen(c);if(!n)return false;
  if(n>=10&&! compat_pins::compare(c,"event_ids=",10)){if(seen)return false;seen=true;const char*p=c+10,*end=c+n;
   while(p<end){if(r.count>=bridge_ceiling::kRequestItems)return false;const char*q=(const char*)memchr(p,',',end-p);if(!q)q=end;if(q==p||q-p>16)return false;uintptr_t id=0;
    for(auto x=p;x<q;++x){unsigned d=*x>='0'&&*x<='9'?*x-'0':*x>='a'&&*x<='f'?*x-'a'+10:*x>='A'&&*x<='F'?*x-'A'+10:16;if(d>15||id>(UINTPTR_MAX-d)/16)return false;id=id*16+d;}
    if(!id)return false;if(!r.idAt.emplace(id,r.count).second)return false;r.ids[r.count++]=id;if(q==end)break;p=q+1;if(p==end)return false;
   }
  }else{if(!((n>10&&! compat_pins::compare(c,"part_path=",10))||(n>8&&! compat_pins::compare(c,"part_id=",8))))return false;if(used+n+2>=sizeof(scope))return false;if(used)scope[used++]=':';memcpy(scope+used,c,n);used+=n;}
  if(!e)break;c=e+1;if(!*c)return false;
 }
 return seen&&r.count&&midiNoteReadArgument(scope,&r.part)&&r.part.hasPartPath;
}
static int existingDeleteIndex(const ExistingDeleteRequest&r,uintptr_t id){if(r.idAt.size()==size_t(r.count)){auto it=r.idAt.find(id);return it!=r.idAt.end()&&it->second<r.count&&r.ids[it->second]==id?it->second:-1;}for(int i=0;i<r.count;++i)if(r.ids[i]==id)return i;return -1;}
static bool existingDeleteContains(const ExistingDeleteRequest&r,uintptr_t id){return existingDeleteIndex(r,id)>=0;}
struct ExistingDeleteFrame{PartStartFrame native;CcEnvelopeSnapshot envelope;};
static bool captureExistingDeleteFrame(BridgeUnknown*p,uintptr_t id,const unsigned char*h,ExistingDeleteFrame&out){const char*error=nullptr;return capturePartStartFrame(p,id,h,out.native)&&ccEnvelopePartSnapshot(p,id,h,out.envelope,&error)&&midiUnifiedEqual(out.native.all,out.envelope);}
static bool existingDeleteFrameEqual(const ExistingDeleteFrame&a,const ExistingDeleteFrame&b){return partStartFramesEqual(a.native,b.native)&&ccEnvelopeEqual(a.envelope,b.envelope);}
// Only the authorized after-Submit set-difference effect uses this projection.
// Precommit, receipt after/retain and Undo equality stay exact and unchanged.
static bool existingDeleteSetDifferencePolicy(const ExistingDeleteFrame&expected,const ExistingDeleteFrame&actual,bool derived){static ExistingDeleteFrame projected;projected=actual;return ccNormalizeDerivedDurationProjection(expected.native.all,projected.native.all,derived)&&ccNormalizeDerivedDurationProjection(expected.envelope,projected.envelope,derived)&&existingDeleteFrameEqual(expected,projected);}
static bool existingDeleteSetDifferenceEqual(const ExistingDeleteFrame&expected,const ExistingDeleteFrame&actual,const unsigned char*h){
 bool family=false;for(int i=0;i<expected.native.all.extraCount;++i)family|=expected.native.all.extra[i].kind>=MidiUnifiedProgram;
 if(!family)return existingDeleteSetDifferencePolicy(expected,actual,ccDerivedDurationProfile(h)); // Old Note/CC-only path unchanged.
 static ExistingDeleteFrame projected;projected=actual;
 if(!familyNormalizeDerivedProjection(expected.native.all,projected.native.all,actual.native,h)||!familyNormalizeDerivedProjection(expected.envelope,projected.envelope,actual.native,h))return false;
 return existingDeleteSetDifferencePolicy(expected,projected,ccDerivedDurationProfile(h));
}
// Build an exact set-difference expectation, preserving survivor native time and CC curve bytes.
static bool existingDeleteExpected(const ExistingDeleteFrame&before,const ExistingDeleteRequest&r,ExistingDeleteFrame&out){
 if(!before.native.all.complete||!before.envelope.complete||r.count<=0||r.count>bridge_ceiling::kRequestItems)return false;
 std::unordered_set<uintptr_t> seen;
 for(int i=0;i<r.count;++i){if(!r.ids[i])return false;if(!seen.insert(r.ids[i]).second)return false;if(!midiNoteTimeRow(before.native.all.read,r.ids[i]))return false;}
 out=before;auto filter=[&](MidiUnifiedSnapshot&s){int n=0,notes=0,other=0,factory=0;for(int i=0;i<s.read.count;++i){auto row=s.read.rows[i];if(existingDeleteContains(r,row.eventId))continue;s.read.rows[n++]=row;notes+=row.vtableMatchesNoteClass;other+=!row.vtableMatchesNoteClass;factory+=row.vtableMatchesNoteFactory;}s.read.count=n;s.read.notes=notes;s.read.otherChildren=other;s.read.factoryMatches=factory;n=0;for(int i=0;i<s.extraCount;++i)if(!existingDeleteContains(r,s.extra[i].eventId))s.extra[n++]=s.extra[i];s.extraCount=n;};
 int n=0;for(int i=0;i<before.native.all.read.count;++i)if(!existingDeleteContains(r,before.native.all.read.rows[i].eventId)){out.native.childNativeStart[n]=before.native.childNativeStart[i];out.native.childNativeLength[n++]=before.native.childNativeLength[i];}
 filter(out.native.all);filter(out.envelope);n=0;for(int i=0;i<before.envelope.curveCount;++i)if(!existingDeleteContains(r,before.envelope.curves[i].eventId))out.envelope.curves[n++]=before.envelope.curves[i];out.envelope.curveCount=n;return true;
}
