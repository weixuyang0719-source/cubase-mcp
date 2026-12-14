#pragma once
struct CcEnvelopeContent{uintptr_t eventId=0;int kind=-1;float xyw[3]={};};
// build 45: heap rows (were three fixed arrays of 512)
struct CcEnvelopeSnapshot:MidiUnifiedSnapshot{GrowArray<CcEnvelopeContent> curves;GrowIdIndex curveLookup;int curveCount=0;unsigned long long nativePart[2]={};GrowArray<unsigned long long> nativeStarts,nativeNoteLengths;};
static bool ccEnvelopeRead(void*,uintptr_t a,void*out,size_t n){if(!readableNative((void*)a,n))return false;memcpy(out,(void*)a,n);return true;}
static bool ccEnvelopePartSnapshot(BridgeUnknown*p,uintptr_t part,const unsigned char*host,CcEnvelopeSnapshot&out,const char**error){
 out.curveCount=0;if(!midiUnifiedPartSnapshot(p,part,host,out,error))return false;
 if(part<0x20||!ccEnvelopeRead(nullptr,part-0x20+0x48,out.nativePart,sizeof(out.nativePart))){out.complete=false;return false;}
 for(int i=0;i<out.read.count;++i)if(out.read.rows[i].eventId<0x20||!ccEnvelopeRead(nullptr,out.read.rows[i].eventId-0x20+0x58,&out.nativeStarts[i],8)){out.complete=false;return false;}
 for(int i=0;i<out.read.count;++i){out.nativeNoteLengths[i]=0;if(out.read.rows[i].vtableMatchesNoteClass&&!ccEnvelopeRead(nullptr,out.read.rows[i].eventId-0x20+0xb8,&out.nativeNoteLengths[i],8)){out.complete=false;return false;}}
 for(int i=0;i<out.read.count;++i){const auto&r=out.read.rows[i];auto*x=midiUnifiedExtra(out,r.eventId);if(!x||x->kind<2||x->kind>6)continue;
  auto store=ccReadOpaqueStore(nullptr,ccEnvelopeRead,r.eventId-0x20,(uintptr_t)host);if(store.available&&!store.payload){auto&c=out.curves[out.curveCount++];c=CcEnvelopeContent{};c.eventId=r.eventId;c.kind=-1;continue;}auto s=ccReadCurveShape(nullptr,ccEnvelopeRead,store.payload,(uintptr_t)host);
  if(!store.available||!s.available){out.complete=false;if(error)*error="all_cc_shape_snapshot_required";return false;}
  auto&c=out.curves[out.curveCount++];c=CcEnvelopeContent{};c.eventId=r.eventId;
  if(s.parameterNamesVerified){c.kind=1;c.xyw[0]=s.x;c.xyw[1]=s.y;c.xyw[2]=s.w;}
  else if(s.interpolatorVtable==(uintptr_t)host+0x6668380)c.kind=0;
  else if(s.interpolatorVtable==(uintptr_t)host+0x66683c0)c.kind=2;
  else{out.complete=false;if(error)*error="unknown_simple_interpolator_prevents_curve_write";return false;}
 }return true;
}
static const CcEnvelopeContent*ccEnvelopeFind(const CcEnvelopeSnapshot&s,uintptr_t id){int i=s.curveLookup.find(id,s.curveCount,[&](int k){return s.curves[k].eventId;},s.curves.generation());return i<0?nullptr:&s.curves[i];}
static bool ccEnvelopeContentEqual(const CcEnvelopeContent&a,const CcEnvelopeContent&b){return a.eventId==b.eventId&&a.kind==b.kind&&(a.kind!=1||! compat_pins::compare(a.xyw,b.xyw,sizeof(a.xyw)));}
static bool ccEnvelopeNativeEqual(const CcEnvelopeSnapshot&a,const CcEnvelopeSnapshot&b){return a.read.count==b.read.count&&! compat_pins::compare(a.nativePart,b.nativePart,sizeof(a.nativePart))&&growBytesEqual(a.nativeStarts,b.nativeStarts,size_t(a.read.count))&&growBytesEqual(a.nativeNoteLengths,b.nativeNoteLengths,size_t(a.read.count));}
static bool ccEnvelopeEqual(const CcEnvelopeSnapshot&a,const CcEnvelopeSnapshot&b){if(!midiUnifiedEqual(a,b)||a.curveCount!=b.curveCount)return false;for(int i=0;i<a.curveCount;++i){auto c=ccEnvelopeFind(b,a.curves[i].eventId);if(!c||!ccEnvelopeContentEqual(a.curves[i],*c))return false;}return true;}
struct CcEnvelopeItem{uintptr_t eventId=0;};
struct CcEnvelopeRequest{MidiNoteReadArgument part;CcEnvelopeItem items[1];int count=1,kind=-1,family=2;float xyw[3]={};const char*error="invalid_curve_request";};
static bool parseCcEnvelopeRequest(const char*argument,CcEnvelopeRequest&r){
 char scope[4096]={};size_t used=0;bool type=false,seen[3]={};
 for(const char*c=argument?argument:"";*c;){auto e=strchr(c,':');size_t n=e?(size_t)(e-c):strlen(c);if(!n||n>=4096)return false;char s[4096]={};memcpy(s,c,n);
  if(!strncmp(s,"curve=",6)){if(type)return false;type=true;r.kind=!strcmp(s+6,"linear")?0:!strcmp(s+6,"bezier")?1:!strcmp(s+6,"hold")?2:-1;if(r.kind<0)return false;}
  else if((s[0]=='x'||s[0]=='y'||s[0]=='w')&&s[1]=='='){int at=s[0]=='x'?0:s[0]=='y'?1:2;if(seen[at])return false;seen[at]=true;char*tail=nullptr;errno=0;float v=strtof(s+2,&tail);if(tail==s+2||*tail||errno||!std::isfinite(v))return false;r.xyw[at]=v;}
  else{if(used+n+2>=sizeof(scope))return false;if(used)scope[used++]=':';memcpy(scope+used,s,n);used+=n;}
  if(!e)break;c=e+1;if(!*c)return false;
 }
 if(!type||(r.kind==1&&!(seen[0]&&seen[1]&&seen[2]))||(r.kind!=1&&(seen[0]||seen[1]||seen[2])))return false;
 CcCurveDiagnosticRequest q;if(!parseCcCurveDiagnosticRequest(scope,q)){r.error=q.error;return false;}if(!midiNoteReadArgument(q.partSelector,&r.part)){r.error=r.part.error;return false;}r.items[0].eventId=q.eventId;r.family=q.family;r.error=nullptr;return true;
}

static bool ccEnvelopeStrictEqual(const CcEnvelopeSnapshot&a,const CcEnvelopeSnapshot&b){return ccEnvelopeNativeEqual(a,b)&&ccEnvelopeEqual(a,b);}
