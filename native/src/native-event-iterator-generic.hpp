#pragma once
#include "note-expression-census-pins.hpp"
// Original NE generic-child contract, shared without changing its branch order.
template<class T>static bool nativeIteratorField(uintptr_t p,size_t offset,T&value){return p&&p<=UINTPTR_MAX-offset&&nativeWindowContextRead(p+offset,&value,sizeof(value));}
static bool nativeIteratorChildGeneric(BridgeUnknown*child,BridgeUnknown*iterator,uintptr_t contents,const unsigned char*h,BridgeUnknown**out){
 *out=nullptr;uintptr_t vt=0;if(!nativeIteratorField((uintptr_t)child,0,vt))return false;
 if(vt==(uintptr_t)h+0x5f32fb0){auto rpm=[](uintptr_t a,void*b,size_t n){return nativeWindowContextRead(a,b,n);};if(!noteExpressionStreamGenericIteratorBinary(h)||!noteExpressionStreamBorrowedRole(rpm,(uintptr_t)child,(uintptr_t)iterator,contents,(uintptr_t)h))return false;child->addRef();*out=child;return true;}
 return child->query(genericEventID,(void**)out)==OK&&*out;
}
// Qualify the parent anchor independently. These are the already-proven NE
// contents-bearing concrete roles, not a guessed iterator owner or raw cast.
static bool nativeIteratorParentContents(BridgeUnknown*parent,const unsigned char*h,uintptr_t&contents){
 contents=0;uintptr_t g=(uintptr_t)parent,main=g>=0x20?g-0x20:0,gv=0,pv=0,tv=0;
 if(!main||!nativeIteratorField(g,0,gv)||!nativeIteratorField(main,0,pv))return false;
 if(gv==(uintptr_t)h+0x5f3bcc8&&pv==(uintptr_t)h+0x5f3b8f8){
  if(!noteExpressionCensusBinary(h))return false;
  return nativeIteratorField(main,0x90,contents)&&contents;
 }
 if(!noteExpressionCensusBinary(h)||!noteExpressionAdditionalStorageBinary(h)||!nativeIteratorField(main,0x40,tv))return false;
 size_t offset=0;
 if(gv==(uintptr_t)h+0x5f3d448&&pv==(uintptr_t)h+0x5f3d078&&tv==(uintptr_t)h+0x5f3d550)offset=0x90;
 else if(gv==(uintptr_t)h+0x5f3ebe0&&pv==(uintptr_t)h+0x5f3e810&&tv==(uintptr_t)h+0x5f3ece8)offset=0x90;
 else if(gv==(uintptr_t)h+0x5f32fb0&&pv==(uintptr_t)h+0x5f32bf8&&tv==(uintptr_t)h+0x5f330b8)offset=0x68;
 else return false;
 return nativeIteratorField(main,offset,contents)&&contents;
}
// Only an exact E_NOINTERFACE stream child may use the proven borrowed role.
static bool nativeIteratorRecoverStreamGeneric(BridgeUnknown*parent,BridgeUnknown*child,BridgeUnknown*iterator,Result queryResult,const unsigned char*h,BridgeUnknown**out){
 uintptr_t vt=0,contents=0;if(!out||*out||queryResult!=NO_INTERFACE||!child||!nativeIteratorField((uintptr_t)child,0,vt)||vt!=(uintptr_t)h+0x5f32fb0)return false;
 if(!nativeIteratorParentContents(parent,h,contents))return false;
 return nativeIteratorChildGeneric(child,iterator,contents,h,out);
}
