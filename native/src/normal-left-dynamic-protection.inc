#pragma once
#include "midi-dynamic-frame-capture.inc"
// Read-only whole-project protection. Existing bounded geometry writers keep
// their own PartStartFrame/NormalLeftFrame ABI; no setter is redirected here.
struct DynamicPartProtectionFrame {MidiDynamicFrame all;double nativeStart=0,nativeLength=0;std::vector<double>childNativeStart,childNativeLength;};
struct DynamicNormalLeftFrame {DynamicPartProtectionFrame part;double offset=0,end=0,contentOrigin=0,childOrigin=0;TimeRawDescriptor childDescriptor{},childOriginDescriptor{};};
static bool readDynamicPartNativeGeometry(uintptr_t part,const unsigned char*host,double&start,double&length){ auto main=(unsigned char*)(part-0x20);if(part<0x20||!readableNative(main+0x48,16))return false;void*vt=nullptr,*g=nullptr;if(!nativePointerAt(main,0,&vt)||vt!=host+0x5f3f960||!nativePointerAt(vt,27*8,&g)||g!=host+0x31baa00||!nativePointerAt(vt,29*8,&g)||g!=host+0x31baa20)return false;memcpy(&start,main+0x48,8);memcpy(&length,main+0x50,8);return true;}
static bool finishDynamicPartProtection(uintptr_t part,const unsigned char*host,DynamicPartProtectionFrame&out){
 out.childNativeStart.resize(out.all.read.count);out.childNativeLength.resize(out.all.read.count);
 if(!readDynamicPartNativeGeometry(part,host,out.nativeStart,out.nativeLength))return false;void*vt=nullptr,*g=nullptr;
 for(int i=0;i<out.all.read.count;++i){auto&r=out.all.read.rows[i];if(r.eventId<0x20)return false;auto b=(unsigned char*)(r.eventId-0x20);if(!nativePointerAt(b,0,&vt)||!nativePointerAt(vt,27*8,&g)||g!=host+0x1baea10||!readableNative(b+0x58,8))return false;memcpy(&out.childNativeStart[i],b+0x58,8);out.childNativeLength[i]=0;if(r.vtableMatchesNoteClass){if(!nativePointerAt(vt,29*8,&g)||g!=host+0x1bb29d0||!readableNative(b+0xb8,8))return false;memcpy(&out.childNativeLength[i],b+0xb8,8);}}
 return std::isfinite(out.nativeStart)&&std::isfinite(out.nativeLength);}
static bool captureDynamicPartProtection(BridgeUnknown*project,uintptr_t part,const unsigned char*host,DynamicPartProtectionFrame&out){
 const char*e=nullptr;return midiDynamicPartSnapshot(project,part,host,out.all,&e)&&finishDynamicPartProtection(part,host,out);
}
// Shared formal geometry. Bounds-only reads leave all.complete false: no event payload was observed.
static bool captureDynamicNormalLeftGeometryResolved(BridgeUnknown*event,BridgeUnknown*parentContext,BridgeUnknown*partContext,const unsigned char*h,DynamicNormalLeftFrame&out,bool payloadCaptured){
 uintptr_t part=(uintptr_t)event;BridgeUnknown*pc=nullptr,*cc=nullptr;auto done=[&]{if(pc)pc->release();if(cc)cc->release();};
 if(!event||!parentContext||!partContext){done();return false;}
auto pp=probeMidiTimeContext(parentContext,h),cp=probeMidiTimeContext(partContext,h);if(pp.error||cp.error){done();return false;}pc=normalLeftPrimary(parentContext,h);cc=normalLeftPrimary(partContext,h);if(!pc||!cc||(uintptr_t)pc!=pp.primary_id||(uintptr_t)cc!=cp.primary_id){done();return false;}double s=0,l=0;if(!normalLeftRawFields(event,s,l,out.offset)||(payloadCaptured&&(s!=out.part.nativeStart||l!=out.part.nativeLength))){done();return false;}using Get=double(*)(void*,void*);if(!payloadCaptured){auto image=midiCensusImage();if((uintptr_t)event!=part||!readDynamicPartNativeGeometry(part,h,out.part.nativeStart,out.part.nativeLength)||s!=out.part.nativeStart||l!=out.part.nativeLength||!midiCensusCallable(image,event,20,nullptr)||!midiCensusCallable(image,event,22,nullptr)){done();return false;}out.part.all.partId=part;out.part.all.partStart=slot<Get>(event,20)(event,parentContext);out.part.all.partDuration=slot<Get>(event,22)(event,parentContext);if(!std::isfinite(out.part.all.partStart)||!std::isfinite(out.part.all.partDuration)){done();return false;}}out.end=((Get)(h+0x31882c0))(pc,(void*)(part-0x20));out.contentOrigin=((Get)(h+0x3188610))(pc,(void*)(part-0x20));auto snapshot=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)cc,(uintptr_t)h,timeSnapshotCandidateImageSize(h));bool readable=snapshot.legacy.available&&snapshot.originLayoutPinned&&snapshot.origin.observed;out.childDescriptor=snapshot.legacy.descriptor58;out.childOriginDescriptor=snapshot.origin.descriptor88;out.childOrigin=snapshot.origin.coordinate;done();return readable&&std::isfinite(out.end)&&std::isfinite(out.contentOrigin)&&std::isfinite(out.childOrigin);}
static bool captureDynamicNormalLeftGeometry(BridgeUnknown*project,uintptr_t part,const unsigned char*h,DynamicNormalLeftFrame&out,bool payloadCaptured){
 MidiNoteReadArgument arg;arg.hasPartId=true;arg.partId=part;MidiCensusFind fresh;MidiDynamicFindLease lease{fresh};
 return midiNoteTimeResolve(project,arg,fresh)&&(uintptr_t)fresh.event==part&&captureDynamicNormalLeftGeometryResolved(fresh.event,fresh.parentContext,fresh.partContext,h,out,payloadCaptured);
}


static bool captureDynamicNormalLeftUnchecked(BridgeUnknown*project,uintptr_t part,const unsigned char*h,DynamicNormalLeftFrame&out){return normalLeftProfile(h)&&captureDynamicPartProtection(project,part,h,out.part)&&captureDynamicNormalLeftGeometry(project,part,h,out,true);}
static bool captureNormalLeftBounds(BridgeUnknown*project,uintptr_t part,const unsigned char*h,DynamicNormalLeftFrame&out){out=DynamicNormalLeftFrame{};return normalLeftProfile(h)&&captureDynamicNormalLeftGeometry(project,part,h,out,false);}

static bool dynamicProtectionDataIdentity(uintptr_t part,const unsigned char*h,uintptr_t&data){
 // Preserve the former TrackFolder census's formal Data getter qualification.
 uintptr_t primary=part-0x20,pvt=0,gvt=0,method=0,dataVT=0;unsigned char bytes[5]{};
 static constexpr const auto& leaf = ::compat_pins::tokens.k253;
 bool identity=part>=0x20&&nativeWindowContextRead(primary,&pvt,8)&&pvt==(uintptr_t)h+0x5f3f960&&nativeWindowContextRead(part,&gvt,8)&&gvt==(uintptr_t)h+0x5f3fd10&&nativeWindowContextRead(pvt+0x230,&method,8)&&method==(uintptr_t)h+0x1bc0400&&nativeWindowContextRead((uintptr_t)h+0x31baef0,bytes,5)&&! compat_pins::compare(bytes,leaf,5)&&nativeWindowContextRead(primary+0x58,&data,8)&&data&&nativeWindowContextRead(data,&dataVT,8);
 return identity;
}
static bool captureNormalLeftFrame(BridgeUnknown*project,uintptr_t part,const unsigned char*h,DynamicNormalLeftFrame&out)try{
 out=DynamicNormalLeftFrame{};bool complete=captureDynamicNormalLeftUnchecked(project,part,h,out);
 out.part.all.complete=out.part.all.complete&&complete;return complete;
}catch(const std::bad_alloc&){out.part.all.complete=false;return false;}catch(const std::length_error&){out.part.all.complete=false;return false;}
// One already qualified graph node: reuse the walk's retained interfaces for
// payload AND geometry; keep the complete MIDI snapshot and all comparison fields.
static bool captureNormalLeftFrameResolved(BridgeUnknown*event,BridgeUnknown*parentContext,BridgeUnknown*partContext,const unsigned char*h,DynamicNormalLeftFrame&out)try{
 out=DynamicNormalLeftFrame{};const char*error=nullptr;
 bool complete=normalLeftProfile(h)&&midiDynamicPartSnapshotResolved(event,parentContext,partContext,h,out.part.all,&error)&&
   finishDynamicPartProtection((uintptr_t)event,h,out.part)&&captureDynamicNormalLeftGeometryResolved(event,parentContext,partContext,h,out,true);
 out.part.all.complete=out.part.all.complete&&complete;return complete;
}catch(const std::bad_alloc&){out.part.all.complete=false;return false;}catch(const std::length_error&){out.part.all.complete=false;return false;}
static bool normalLeftFramesEqual(const DynamicNormalLeftFrame&a,const DynamicNormalLeftFrame&b){
 const auto&x=a.part;const auto&y=b.part;
 if(!x.all.complete||!y.all.complete||x.all.read.count<0||y.all.read.count<0||
    x.all.read.rows.size()!=size_t(x.all.read.count)||y.all.read.rows.size()!=size_t(y.all.read.count)||
    x.childNativeStart.size()!=x.all.read.rows.size()||x.childNativeLength.size()!=x.all.read.rows.size()||
    y.childNativeStart.size()!=y.all.read.rows.size()||y.childNativeLength.size()!=y.all.read.rows.size()||
    x.all.read.count!=y.all.read.count||x.nativeStart!=y.nativeStart||x.nativeLength!=y.nativeLength||
    a.offset!=b.offset||a.end!=b.end||a.contentOrigin!=b.contentOrigin||a.childOrigin!=b.childOrigin||
    !normalLeftDescriptorEqual(a.childDescriptor,b.childDescriptor)||!normalLeftDescriptorEqual(a.childOriginDescriptor,b.childOriginDescriptor))return false;
 for(int i=0;i<x.all.read.count;++i)if(x.all.read.rows[i].eventId!=y.all.read.rows[i].eventId||x.childNativeStart[i]!=y.childNativeStart[i]||x.childNativeLength[i]!=y.childNativeLength[i])return false;
 // Same exact unified typed payload + CC envelope fields as the bounded frame.
 return ccEnvelopeEqual(x.all,y.all);
}
