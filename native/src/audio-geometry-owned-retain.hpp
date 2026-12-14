#pragma once
// CAS identity is checked on the host immediately before receipt release.
namespace audio_geometry_owned_retain {
struct Request { unsigned pid=0; unsigned long long root=0,entry=0,request=0; };
inline bool parse(const char*arg,Request&r){
 int n=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:expected_entry=%llx:expected_request_id=%llu%n",&r.pid,&r.root,&r.entry,&r.request,&n)!=4||!n||arg[n]||!r.pid||!r.root||!r.entry||!r.request)return false;
 char canonical[192]{};snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:expected_entry=%llx:expected_request_id=%llu",r.pid,r.root,r.entry,r.request);
 return !strcmp(arg,canonical);
}
inline bool matches(unsigned long long actualRoot,unsigned long long actualEntry,unsigned long long actualRequest,unsigned long long expectedRoot,unsigned long long expectedEntry,unsigned long long expectedRequest){return expectedRoot&&expectedEntry&&expectedRequest&&actualRoot==expectedRoot&&actualEntry==expectedEntry&&actualRequest==expectedRequest;}
}
