#pragma once
#include "actual-time-snapshot-readonly.hpp"
#include <cmath>
struct TimeMappingObservation {bool observed=false,absent=false;uintptr_t object=0,vtable=0,methods[4]={};bool inImage[4]={};int firstMethod=0,methodCount=0;const char*error="not_read";};
struct TimeOriginObservation {bool observed=false;uintptr_t vtable=0;uint32_t referenceCountRaw=0;double coordinate=0;TimeRawDescriptor descriptor88;const char*error="not_read";};
struct CorrectedTimeSnapshot {TimeProviderSnapshot legacy;TimeOriginObservation origin;TimeMappingObservation descriptor58Payload8,descriptor58Payload16;bool originLayoutPinned=false;};
// All method pointers are observed; none are invoked or assigned unproved units/class identities.
static TimeMappingObservation observeTimeMapping(void*c,TimeSnapshotRead rd,uintptr_t obj,uintptr_t host,size_t size,int firstMethod,int methodCount){TimeMappingObservation o;o.firstMethod=firstMethod;o.methodCount=methodCount;o.object=obj;if(!obj){o.absent=true;o.error=nullptr;return o;}if(!rd(c,obj,&o.vtable,8)||!o.vtable||o.vtable>UINTPTR_MAX-0x50){o.error="mapping_vtable_unreadable";return o;}
 const size_t offsets[]={0x28,0x30,0x40,0x48};for(int i=firstMethod;i<firstMethod+methodCount;++i){if(!rd(c,o.vtable+offsets[i],&o.methods[i],8)){o.error="mapping_method_table_unreadable";return o;}o.inImage[i]=o.methods[i]>=host&&o.methods[i]-host<size;}o.observed=true;o.error=nullptr;return o;}
static CorrectedTimeSnapshot readCorrectedTimeSnapshot(void*c,TimeSnapshotRead rd,uintptr_t primary,uintptr_t host,size_t size){CorrectedTimeSnapshot o;o.legacy=readActualTimeSnapshot(c,rd,primary,host,size);if(!o.legacy.available)return o;
 // 33e5430: mov rax,rcx; add rcx,18; movsd xmm2,[rax+10]; jmp33e46c0.
 static constexpr const auto& expected = ::compat_pins::tokens.k165;unsigned char bytes[sizeof(expected)]={};
 if(!rd(c,host+0x3435720,bytes,sizeof(bytes))|| compat_pins::compare(bytes,expected,sizeof(bytes))){o.origin.error="origin_layout_binary_mismatch";return o;}o.originLayoutPinned=true;
 if(!rd(c,primary+0x70,&o.origin.vtable,8)||o.origin.vtable!=host+0x624b780){o.origin.error="origin_time_object_role_mismatch";return o;}
 if(!rd(c,primary+0x78,&o.origin.referenceCountRaw,4)||!rd(c,primary+0x80,&o.origin.coordinate,8)||!rd(c,primary+0x88,&o.origin.descriptor88,24)){o.origin.error="origin_time_object_unreadable";return o;}if(!std::isfinite(o.origin.coordinate)){o.origin.error="nonfinite_origin_coordinate";return o;}o.origin.observed=true;o.origin.error=nullptr;
 if(o.legacy.descriptor58.kind==0||o.legacy.descriptor58.kind==17){o.descriptor58Payload8=observeTimeMapping(c,rd,(uintptr_t)o.legacy.descriptor58.payload8,host,size,0,o.legacy.descriptor58.kind==0?2:0);o.descriptor58Payload16=observeTimeMapping(c,rd,(uintptr_t)o.legacy.descriptor58.payload16,host,size,2,o.legacy.descriptor58.kind==17?2:0);}else{o.descriptor58Payload8.error="scalar_descriptor_no_pointer_role";o.descriptor58Payload16.error="scalar_descriptor_no_pointer_role";}return o;
}