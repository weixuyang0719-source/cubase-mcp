#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
using SelectionRegistryRead=bool(*)(void*,uintptr_t,void*,size_t);
struct SelectionRegistryRow{uintptr_t root=0,observer=0,context=0,view=0,model=0,list=0;bool contextVerified=false;};
struct SelectionRegistryResult{SelectionRegistryRow rows[256];int count=0,buckets=0;bool complete=false;const char*error="not_read";};
static bool readSelectionRegistry(void*ctx,SelectionRegistryRead read,uintptr_t host,SelectionRegistryResult&out){
 out=SelectionRegistryResult{};auto fail=[&](const char*e){out.error=e;return false;};
 auto word=[&](uintptr_t a,uintptr_t&v){return a<=UINTPTR_MAX-8&&read(ctx,a,&v,8);};
 if(!read||!host||host>UINTPTR_MAX-0x74f45a0)return fail("invalid_image");
 uintptr_t reg=0,vt=0;if(!word(host+0x75ff370,reg)||reg!=host+0x75ff380||!word(reg,vt)||vt!=host+0x6303690)return fail("registry_identity_mismatch");
 unsigned char array[0x28]={};if(!read(ctx,reg+0x38,array,sizeof(array)))return fail("registry_array_unreadable");
 uintptr_t av=0,base=0;int count=0,capacity=0;memcpy(&av,array,8);memcpy(&capacity,array+0x10,4);memcpy(&count,array+0x1c,4);memcpy(&base,array+0x20,8);
 if(av!=host+0x6595b28||count<0||count>128||capacity<count||capacity>16384||count&&(!base||base>UINTPTR_MAX-(uintptr_t)count*8))return fail("invalid_registry_array");out.buckets=count;
 uintptr_t buckets[128]={};if(count&&!read(ctx,base,buckets,(size_t)count*8))return fail("registry_bucket_array_unreadable");
 for(int i=0;i<count;++i){uintptr_t bucket=buckets[i],bvt=0,root=0;if(!bucket||bucket>UINTPTR_MAX-0x40||!word(bucket,bvt)||bvt!=host+0x63038f0||!word(bucket+0x10,root)||!root)return fail("bucket_identity_mismatch");
  unsigned char vector[0x28]={};if(!read(ctx,bucket+0x18,vector,sizeof(vector)))return fail("observer_vector_unreadable");uintptr_t vv=0,data=0;int n=0,cap=0;memcpy(&vv,vector,8);memcpy(&cap,vector+0x10,4);memcpy(&n,vector+0x1c,4);memcpy(&data,vector+0x20,8);
  if(vv!=host+0x6303868||n<0||n>256||cap<n||cap>16384||n&&(!data||data>UINTPTR_MAX-(uintptr_t)n*8)||out.count+n>256)return fail("observer_vector_invalid_or_capacity_exceeded");
  uintptr_t observers[256]={};if(n&&!read(ctx,data,observers,(size_t)n*8))return fail("observer_array_unreadable");
  for(int j=0;j<n;++j){auto&r=out.rows[out.count++];r.root=root;r.observer=observers[j];if(r.observer<0xd0)continue;
   uintptr_t c=r.observer-0xd0,cvt=0,getter=0,provider=0,pvt=0,view=0;if(c>UINTPTR_MAX-0xe0||!word(c,cvt)||cvt>UINTPTR_MAX-0x3d8||!word(cvt+0x3d0,getter)||getter!=host+0x478b220||!word(c+0xb8,provider)||!provider||provider>UINTPTR_MAX-0x18||!word(provider,pvt)||pvt!=host+0x6300e68||!word(provider+0x10,view)||!view)continue;
   uintptr_t current=view,visited[128]={};int walked=0;bool bound=false;
   while(walked<128){for(int k=0;k<walked;++k)if(visited[k]==current)return fail("view_parent_cycle");visited[walked++]=current;uintptr_t parent=0;if(current>UINTPTR_MAX-0x10||!word(current+8,parent))return fail("view_parent_unreadable");if(!parent){bound=current==root;break;}current=parent;}
   if(!bound)continue;r.context=c;r.view=view;r.contextVerified=true;word(c+0xa0,r.model);if(r.model&&r.model<=UINTPTR_MAX-0x18)word(r.model+0x10,r.list);
  }
  unsigned char finalVector[0x28]={};uintptr_t finalObservers[256]={};if(!read(ctx,bucket+0x18,finalVector,sizeof(finalVector))|| compat_pins::compare(vector,finalVector,sizeof(vector))||n&&(!read(ctx,data,finalObservers,(size_t)n*8)|| compat_pins::compare(observers,finalObservers,(size_t)n*8)))return fail("observer_registry_changed");
 }
 unsigned char finalArray[0x28]={};uintptr_t finalBuckets[128]={};if(!read(ctx,reg+0x38,finalArray,sizeof(finalArray))|| compat_pins::compare(array,finalArray,sizeof(array))||count&&(!read(ctx,base,finalBuckets,(size_t)count*8)|| compat_pins::compare(buckets,finalBuckets,(size_t)count*8)))return fail("registry_changed");
 out.complete=true;out.error=nullptr;return true;
}
