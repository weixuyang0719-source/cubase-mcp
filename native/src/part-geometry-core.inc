#pragma once
#include "part-geometry-pins.hpp"
#include "part-layer.hpp"
#include <algorithm>
#include "sizing-moves-left-native.inc"
#include "sizing-moves-right-native.inc"
#include "normal-left-dynamic-protection.inc"
// Defined beside the shared typed track tree after its existing TU dependencies.
static bool captureConcreteMidiPartDirectory(BridgeUnknown*,const unsigned char*,std::vector<uintptr_t>&);
// One boundary-local track traversal supplies freshly retained Part contexts.
// This callback is never stored in a receipt or reused across requests.
using ConcreteMidiPartVisitor=std::function<bool(BridgeUnknown*,BridgeUnknown*,BridgeUnknown*,const std::vector<unsigned>&)>;
static bool captureConcreteMidiPartPeers(BridgeUnknown*,const unsigned char*,uintptr_t,
    std::vector<MidiPartTargetCandidate>&,const ConcreteMidiPartVisitor&);
namespace part_geometry {
enum class Action{Move,Slip,SizeLeft,SizeRight,SizeBatch,MoveBatch,SlipBatch};
static Action action=Action::Move;
// Build 50: every Part of the graph also carries its tree path and its event priority (layer, primary +0x70, pinned
// read part_layer::readPriority). The priority is part of same(): an unselected Part whose layer changed is a change.
struct Peer{uintptr_t id=0,container=0;DynamicNormalLeftFrame frame;std::vector<unsigned>path;int priority=0;bool priorityKnown=false;};
struct Frame:NormalLeftFrame{uintptr_t container=0;std::vector<Peer>peers;std::vector<unsigned>path;int priority=0;bool priorityKnown=false;};
static bool priorityOf(uintptr_t generic,const unsigned char*h,int&out){return part_layer::readPriority([](uintptr_t a,void*o,size_t n){return nativeWindowContextRead(a,o,n);},generic,(uintptr_t)h,out);}
static bool containerOf(uintptr_t generic,uintptr_t&out){void*p=nullptr;if(generic<0x20||!nativePointerAt((void*)(generic-0x20),0x58,&p)||!p)return false;out=(uintptr_t)p;return true;}
// D82. Exactly one synchronous observation. No edit, staging, history
// step, user interaction or submission in this window. Each new boundary
// still traverses and reads every original field. An outer suspension wins.
static bool FrameReadOnly(BridgeUnknown*p,uintptr_t id,const unsigned char*h,Frame&out)try{
 out.peers.clear();out.path.clear();out.priorityKnown=false;out.priority=0;if(!captureNormalLeftFrame(p,id,h,out)||!containerOf(id,out.container))return false;
 std::vector<MidiPartTargetCandidate> observedParts;
 MidiNoteReadArgument scoped;scoped.hasPartId=true;scoped.partId=id;MidiCensusFind fresh;if(!midiNoteTimeResolve(p,scoped,fresh,&observedParts)){releaseMidiCensusFind(fresh);return false;}auto parent=probeMidiTimeContext(fresh.parentContext,h);bool domain=!parent.error&&parent.time_snapshot.origin.observed&&parent.time_snapshot.origin.coordinate==0&&normalLeftDescriptorEqual(parent.time_snapshot.legacy.descriptor58,out.childDescriptor)&&out.childOrigin==out.part.nativeStart-out.offset;releaseMidiCensusFind(fresh);if(!domain)return false;
 return captureConcreteMidiPartPeers(p,h,id,observedParts,[&](BridgeUnknown*event,BridgeUnknown*parent,BridgeUnknown*own,const std::vector<unsigned>&path){
  out.peers.emplace_back();auto&r=out.peers.back();r.id=(uintptr_t)event;r.path=path;r.priorityKnown=priorityOf(r.id,h,r.priority);
  return containerOf(r.id,r.container)&&captureNormalLeftFrameResolved(event,parent,own,h,r.frame);
 })&&[&]{for(auto&row:observedParts)if(row.objectId==id){out.path.assign(row.path,row.path+row.pathLength);break;}out.priorityKnown=priorityOf(id,h,out.priority);return true;}();
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
static bool capture(BridgeUnknown*p,uintptr_t id,const unsigned char*h,Frame&out){
 bool complete=false;
 auto observe=[&]{
  NativeRegionCacheScope regions;
  complete=FrameReadOnly(p,id,h,out);
 };
 return nativeGuardedWindow(observe,"part_geometry_protection_frame")&&complete;
}
// R76/R78 (build 51): peers matched through an id map (was a linear find per peer); priority compared as the ORDER among
// overlapping Parts (layerOrderSame), never as the raw value.
static bool layerOrderSame(const Frame&a,const Frame&b);
static bool peersSame(const Frame&a,const Frame&b){if(a.container!=b.container||a.peers.size()!=b.peers.size())return false;std::unordered_map<uintptr_t,const Peer*>m;m.reserve(b.peers.size());for(auto&y:b.peers)m.emplace(y.id,&y);for(auto&x:a.peers){auto it=m.find(x.id);if(it==m.end())return false;const Peer*found=it->second;if(found->container!=x.container||found->priorityKnown!=x.priorityKnown||!normalLeftFramesEqual(x.frame,found->frame))return false;}return true;}
static bool same(const Frame&a,const Frame&b){return peersSame(a,b)&&a.priorityKnown==b.priorityKnown&&normalLeftFramesEqual(a,b)&&layerOrderSame(a,b);}
// Build 50: the layer of every Part of a graph (anchor + peers), grouped by track (parent path).
struct LayerView{std::vector<uintptr_t>ids;std::vector<part_layer::Layer>layers;std::unordered_map<uintptr_t,size_t>index;   // R78: O(1) lookup
 const part_layer::Layer*of(uintptr_t id)const{auto it=index.find(id);return it==index.end()?nullptr:&layers[it->second];}};
static LayerView layers(const Frame&g){std::vector<part_layer::Row>rows;LayerView v;
 auto add=[&](uintptr_t id,const std::vector<unsigned>&path,double start,double end,bool known,int prio){part_layer::Row r;r.id=id;r.track=part_layer::trackOfVec(path);r.start=start;r.end=end;r.known=known&&!path.empty();r.priority=prio;rows.push_back(r);v.ids.push_back(id);};
 add(g.part.all.partId,g.path,g.part.all.partStart,g.end,g.priorityKnown,g.priority);
 for(auto&p:g.peers)add(p.id,p.path,p.frame.part.all.partStart,p.frame.end,p.priorityKnown,p.priority);
 v.layers=part_layer::compute(rows);v.index.reserve(v.ids.size());for(size_t i=0;i<v.ids.size();++i)v.index.emplace(v.ids[i],i);return v;}
static bool layerOrderSame(const Frame&a,const Frame&b){auto x=layers(a),y=layers(b);if(x.ids.size()!=y.ids.size())return false;for(size_t i=0;i<x.ids.size();++i){auto*l=y.of(x.ids[i]);if(!l||!part_layer::sameOrder(x.layers[i],*l))return false;}return true;}
static bool priorityIn(const Frame&g,uintptr_t id,int&out){if(g.part.all.partId==id){out=g.priority;return g.priorityKnown;}for(auto&p:g.peers)if(p.id==id){out=p.priority;return p.priorityKnown;}return false;}
static bool boundedPeer(const DynamicNormalLeftFrame&from,NormalLeftFrame&to){
 const auto&s=from.part.all;int n=s.read.count;if(!s.complete||s.read.truncated||n<0||n>midiNoteReadCap||s.read.index.size()!=size_t(n)||s.extraCount!=n||s.curveCount<0||s.curveCount>midiNoteReadCap||s.read.rows.size()!=size_t(n)||s.extra.size()!=size_t(n)||s.curves.size()!=size_t(s.curveCount)||from.part.childNativeStart.size()!=size_t(n)||from.part.childNativeLength.size()!=size_t(n)||s.nativeStarts.size()!=size_t(n)||s.nativeNoteLengths.size()!=size_t(n))return false;
 for(int i=0;i<n;++i)if(!s.read.rows[i].eventId||midiDynamicIndex(s.read,s.read.rows[i].eventId)!=i||s.extra[i].eventId!=s.read.rows[i].eventId)return false;
 to=NormalLeftFrame{};auto&x=to.part.all;x.complete=true;x.partId=s.partId;x.partStart=s.partStart;x.partDuration=s.partDuration;x.extraCount=s.extraCount;
 x.read.count=n;x.read.notes=s.read.notes;x.read.otherChildren=s.read.otherChildren;x.read.factoryMatches=s.read.factoryMatches;x.read.truncated=s.read.truncated;x.read.timeUnreadable=s.read.timeUnreadable;x.read.firstChildVtable=s.read.firstChildVtable;x.read.firstOtherVtable=s.read.firstOtherVtable;
 for(int i=0;i<n;++i){x.read.rows[i]=s.read.rows[i];x.extra[i]=s.extra[i];to.part.childNativeStart[i]=from.part.childNativeStart[i];to.part.childNativeLength[i]=from.part.childNativeLength[i];}
 static_cast<MidiUnifiedSnapshot&>(to.curves)=x;to.curves.curveCount=s.curveCount;for(int i=0;i<s.curveCount;++i)to.curves.curves[i]=s.curves[i];for(int i=0;i<n;++i){to.curves.nativeStarts[i]=s.nativeStarts[i];to.curves.nativeNoteLengths[i]=s.nativeNoteLengths[i];}std::copy(s.nativePart,s.nativePart+2,to.curves.nativePart);
 to.part.nativeStart=from.part.nativeStart;to.part.nativeLength=from.part.nativeLength;to.offset=from.offset;to.end=from.end;to.contentOrigin=from.contentOrigin;to.childOrigin=from.childOrigin;to.childDescriptor=from.childDescriptor;to.childOriginDescriptor=from.childOriginDescriptor;return true;
}
static bool assignBoundedPeer(const NormalLeftFrame&from,DynamicNormalLeftFrame&to)try{
 const auto&s=from.part.all;int n=s.read.count;
 if(!s.complete||n<0||n>midiNoteReadCap||s.read.truncated||s.extraCount!=n||from.curves.curveCount<0||from.curves.curveCount>midiNoteReadCap||!midiUnifiedEqual(s,from.curves))return false;
 DynamicNormalLeftFrame out;auto&d=out.part.all;d.partId=s.partId;d.partStart=s.partStart;d.partDuration=s.partDuration;d.extraCount=n;d.curveCount=from.curves.curveCount;
 d.read.count=n;d.read.notes=s.read.notes;d.read.otherChildren=s.read.otherChildren;d.read.factoryMatches=s.read.factoryMatches;d.read.truncated=s.read.truncated;d.read.timeUnreadable=s.read.timeUnreadable;d.read.firstChildVtable=s.read.firstChildVtable;d.read.firstOtherVtable=s.read.firstOtherVtable;
 for(int i=0;i<n;++i){auto id=s.read.rows[i].eventId;auto*x=midiUnifiedExtra(s,id);if(!id||!x||!d.read.index.emplace(id,i).second)return false;d.read.rows.push_back(s.read.rows[i]);d.extra.push_back(*x);out.part.childNativeStart.push_back(from.part.childNativeStart[i]);out.part.childNativeLength.push_back(from.part.childNativeLength[i]);d.nativeStarts.push_back(from.curves.nativeStarts[i]);d.nativeNoteLengths.push_back(from.curves.nativeNoteLengths[i]);}
 for(int i=0;i<d.curveCount;++i){const auto&curve=from.curves.curves[i];if(!d.read.index.count(curve.eventId)||!d.curveIndex.emplace(curve.eventId,i).second)return false;d.curves.push_back(curve);}
 std::copy(from.curves.nativePart,from.curves.nativePart+2,d.nativePart);d.complete=true;
 out.part.nativeStart=from.part.nativeStart;out.part.nativeLength=from.part.nativeLength;out.offset=from.offset;out.end=from.end;out.contentOrigin=from.contentOrigin;out.childOrigin=from.childOrigin;out.childDescriptor=from.childDescriptor;out.childOriginDescriptor=from.childOriginDescriptor;to=std::move(out);return true;
}catch(const std::bad_alloc&){return false;}catch(const std::length_error&){return false;}
static bool nativeContentsSame(const Frame&a,const Frame&b){
 if(!partStartFramesEqual(a.part,b.part,true)||a.curves.curveCount!=b.curves.curveCount)return false;
 for(int i=0;i<a.curves.curveCount;++i){auto other=ccEnvelopeFind(b.curves,a.curves.curves[i].eventId);if(!other||!ccEnvelopeContentEqual(a.curves.curves[i],*other))return false;}
 return normalLeftDescriptorEqual(a.childDescriptor,b.childDescriptor)&&normalLeftDescriptorEqual(a.childOriginDescriptor,b.childOriginDescriptor);
}
static bool admissiblePosition(double value,bool signedOrigin) {
 return std::isfinite(value)&&value>= (signedOrigin?-1000000:0)&&value<=1000000;
}
static NormalLeftPlan plan(BridgeUnknown*g,BridgeUnknown*parent,const unsigned char*h,double requested){
 if(action==Action::SizeRight)return planSizingMovesRight(g,parent,h,requested);
 if(action==Action::SizeLeft){auto r=planNativeNormalLeft(g,parent,h,requested);if(r.available)r.nativeOffset=r.beforeNativeOffset;return r;}
 NormalLeftPlan r;r.requested=requested;if(!admissiblePosition(requested,action==Action::Slip)){r.error="finite_position_in_geometry_coordinate_domain_required";return r;}
 if(!partGeometryBinary(h)||!normalLeftProfile(h)||!midiPartConcreteRole(g,h)||!midiPartConcreteLayout(h)){r.error="unsupported_Part_geometry_binary";return r;}
 auto probe=probeMidiTimeContext(parent,h);auto pc=normalLeftPrimary(parent,h);auto done=[&]{if(pc)pc->release();};if(probe.error||!pc||(uintptr_t)pc!=probe.primary_id||!normalLeftRawFields(g,r.beforeNativeStart,r.beforeNativeLength,r.beforeNativeOffset)){r.error="formal_parent_and_raw_Part_geometry_required";done();return r;}
 void*main=(void*)((uintptr_t)g-0x20);using Get=double(*)(void*,void*);using From=double(*)(void*,double);using Offset=double(*)(void*,void*,double);
 r.owner=probe.owner_id;r.target=(uintptr_t)main;r.nativeStart=r.beforeNativeStart;r.nativeLength=r.beforeNativeLength;r.nativeOffset=r.beforeNativeOffset;
 r.beforeCanonicalEnd=((Get)(h+0x31882c0))(pc,main);r.beforeContentOrigin=((Get)(h+0x3188610))(pc,main);
 if(action==Action::Move){r.nativeStart=((From)(h+0x3187110))(pc,requested);r.canonicalStart=((From)(h+0x3186fe0))(pc,r.nativeStart);}
 else{double start=slot<Get>(g,20)(g,parent);double offsetSeconds=start-requested;r.nativeOffset=((Offset)(h+0x3187d20))(pc,main,offsetSeconds);r.canonicalStart=start+((Offset)(h+0x3188950))(pc,main,-r.nativeOffset);}
 r.targetNativeStart=action==Action::Move?r.nativeStart:r.nativeOffset;r.commandFlags=action==Action::Move?2:8;r.partMetadataUnchanged=true;
 r.available=std::isfinite(r.nativeStart)&&std::isfinite(r.nativeOffset)&&admissiblePosition(r.canonicalStart,action==Action::Slip)&&r.nativeLength>0&&std::isfinite(r.beforeCanonicalEnd)&&std::isfinite(r.beforeContentOrigin);r.error=r.available?nullptr:"native_geometry_plan_nonfinite_or_invalid";done();return r;
}
static NormalLeftPlan stage(BridgeUnknown*g,BridgeUnknown*parent,BridgeUnknown*edit,const unsigned char*h,double requested){
 if(action==Action::SizeRight)return stageSizingMovesRight(g,parent,edit,h,requested);
 if(action==Action::SizeLeft)return stageSizingMovesLeft(g,parent,edit,h,requested);
 auto r=plan(g,parent,h,requested);if(!r.available)return r;if(r.canonicalStart!=requested){r.available=false;r.error="canonical_position_required";return r;}
 if(!midiNoteTimeEditModeZero(edit,h)){r.available=false;r.error="mode0_geometry_aggregate_required";return r;}
 if((action==Action::Move?r.nativeStart==r.beforeNativeStart:r.nativeOffset==r.beforeNativeOffset)){r.available=false;r.error="no_change_requested";return r;}
 using Setter=Result(*)(void*,void*,double,void*);Result result=INVALID;
 if(action==Action::Move){auto staged=stageExistingConcreteMidiPartTime(g,parent,edit,h,true,requested,false,0);result=staged.start_queued?OK:INVALID;}
 else{using Get=double(*)(void*,void*);double start=slot<Get>(g,20)(g,parent);auto setter=slot<Setter>(g,27);if((uintptr_t)setter==(uintptr_t)h+0x31a9670)result=setter(g,parent,start-requested,edit);}
 r.queued=result==OK;r.available=r.queued;r.error=r.queued?nullptr:"native_Part_geometry_setter_rejected";return r;
}
static bool effect(const Frame&a,const Frame&b,const NormalLeftPlan&r){
 if(action==Action::SizeRight){
  if(!r.available||!r.queued||!peersSame(a,b)||b.part.nativeStart!=a.part.nativeStart||b.part.nativeStart!=r.nativeStart||b.part.all.partStart!=a.part.all.partStart||b.part.nativeLength!=r.nativeLength||b.offset!=r.nativeOffset||a.childOrigin!=a.part.nativeStart-a.offset||b.childOrigin!=b.part.nativeStart-b.offset||a.childOrigin==b.childOrigin||b.end==a.end||b.end<=b.part.all.partStart||(r.canonicalStart>r.beforeCanonicalEnd)!=(b.end>a.end))return false;
  static PartStartFrame normalized;normalized=b.part;normalized.nativeLength=a.part.nativeLength;
  if(!partStartFramesEqual(a.part,normalized,true)||a.curves.curveCount!=b.curves.curveCount||!normalLeftDescriptorEqual(a.childDescriptor,b.childDescriptor)||!normalLeftDescriptorEqual(a.childOriginDescriptor,b.childOriginDescriptor))return false;
  for(int i=0;i<a.curves.curveCount;++i){auto c=ccEnvelopeFind(b.curves,a.curves.curves[i].eventId);if(!c||!ccEnvelopeContentEqual(a.curves.curves[i],*c))return false;}
  return true;
 }
 if(action==Action::SizeLeft){
  if(!r.available||!r.queued||!peersSame(a,b)||a.offset!=b.offset||b.part.nativeStart!=r.nativeStart||b.part.nativeLength!=r.nativeLength||b.offset!=r.nativeOffset||b.part.all.partStart!=r.canonicalStart||b.end!=a.end||b.childOrigin!=b.part.nativeStart-b.offset||a.childOrigin!=a.part.nativeStart-a.offset||a.childOrigin==b.childOrigin)return false;
  static PartStartFrame normalized;normalized=b.part;normalized.nativeLength=a.part.nativeLength;
  if(!partStartFramesEqual(a.part,normalized,true)||a.curves.curveCount!=b.curves.curveCount||!normalLeftDescriptorEqual(a.childDescriptor,b.childDescriptor)||!normalLeftDescriptorEqual(a.childOriginDescriptor,b.childOriginDescriptor))return false;
  for(int i=0;i<a.curves.curveCount;++i){auto c=ccEnvelopeFind(b.curves,a.curves.curves[i].eventId);if(!c||!ccEnvelopeContentEqual(a.curves.curves[i],*c))return false;}
  return true;
 }
 if(!r.available||!r.queued||!peersSame(a,b)||!nativeContentsSame(a,b)||b.part.nativeStart!=r.nativeStart||b.part.nativeLength!=r.nativeLength||b.offset!=r.nativeOffset||a.childOrigin!=a.part.nativeStart-a.offset||b.childOrigin!=b.part.nativeStart-b.offset)return false;
 return action==Action::Move?b.part.all.partStart==r.canonicalStart:b.part.all.partStart==a.part.all.partStart&&b.end==a.end&&b.contentOrigin==r.canonicalStart;
}
#include "part-geometry-receipt.inc"
static void cleanup(const char*reason){if(reason&&!strcmp(reason,"bridge_stop"))receiptOnBridgeShutdown();else if(!receipt.unowned)clearReceipt();}
}
