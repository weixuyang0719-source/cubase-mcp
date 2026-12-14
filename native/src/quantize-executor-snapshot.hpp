#pragma once
#include <array>
#include <cstring>
#include <string>
#include <cmath>
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")
namespace quantize_executor_snapshot {
// Explicit serialized fields from the original MGridQuantize copy constructor,
// excluding padding, observers and refcount. Unmapped fields stay opaque.
struct State{uintptr_t manager=0,model=0;std::array<unsigned char,29> fields{};uint32_t strength=0,defaultValue=0;unsigned char branch=0;bool available=false;const char*error=nullptr;int cc()const{return fields[26];}};
template<class Read>State capture(uintptr_t image,Read read){State s;auto fail=[&](const char*e){s.error=e;return s;};uintptr_t vt=0;
 if(!read(image+0x76e2ac0,&s.manager,8)||!s.manager||!read(s.manager+0x128,&s.model,8)||!s.model)return fail("execution_model_uninitialized_no_ensure_called");
 if(!read(s.model,&vt,8)||vt!=image+0x5f43208)return fail("execution_model_not_exact_MGridQuantize");
 const unsigned offsets[]={0x10,0x12,0x18,0x20,0x28,0x30,0x32,0x34,0x36},sizes[]={2,2,8,2,8,2,2,1,2};size_t at=0;
 for(size_t i=0;i<9;++i){if(!read(s.model+offsets[i],s.fields.data()+at,sizes[i]))return fail("execution_model_fields_unreadable");at+=sizes[i];}
 if(s.cc()>1||!read(s.manager+0x4c,&s.strength,4)||!read(s.manager+0x50,&s.branch,1)||s.branch>1||!read(image+0x62b8288,&s.defaultValue,4))return fail("execution_manager_fields_unreadable_or_invalid");
 float strength=0;memcpy(&strength,&s.strength,4);if(!std::isfinite(strength))return fail("execution_strength_nonfinite");
 uintptr_t manager=0,model=0;if(!read(image+0x76e2ac0,&manager,8)||manager!=s.manager||!read(manager+0x128,&model,8)||model!=s.model)return fail("execution_model_identity_changed_during_capture");s.available=true;return s;
}
inline bool same(const State&a,const State&z){return a.available&&z.available&&a.manager==z.manager&&a.model==z.model&&a.fields==z.fields&&a.strength==z.strength&&a.branch==z.branch&&a.defaultValue==z.defaultValue;}
inline bool sameExceptGrid(const State&a,const State&z){auto e=a;e.fields=z.fields;return same(e,z)&&a.fields[14]==z.fields[14]&&a.fields[15]==z.fields[15]&&a.fields[16]==z.fields[16]&&a.fields[17]==z.fields[17]&&a.fields[18]==z.fields[18]&&a.fields[19]==z.fields[19]&&a.fields[20]==z.fields[20]&&a.fields[21]==z.fields[21]&&a.fields[22]==z.fields[22]&&a.fields[23]==z.fields[23]&&a.fields[24]==z.fields[24]&&a.fields[25]==z.fields[25]&&a.fields[26]==z.fields[26]&&a.fields[27]==z.fields[27]&&a.fields[28]==z.fields[28];}
inline bool ccTransition(const State&a,const State&z,int value){auto e=a;e.fields[26]=(unsigned char)value;return (value==0||value==1)&&same(e,z);}
inline std::string token(const State&s,unsigned pid,uintptr_t root){if(!s.available)return {};std::string bytes="Cubase15-MGrid-executor-v1";auto add=[&](const void*p,size_t n){bytes.append((const char*)p,n);};add(&pid,4);add(&root,8);add(&s.manager,8);add(&s.model,8);add(s.fields.data(),s.fields.size());add(&s.strength,4);add(&s.branch,1);add(&s.defaultValue,4);BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;unsigned char out[32]{};bool ok=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0&&BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0&&BCryptHashData(hash,(PUCHAR)bytes.data(),(ULONG)bytes.size(),0)>=0&&BCryptFinishHash(hash,out,32,0)>=0;if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);if(!ok)return {};char hex[65]{};for(int i=0;i<32;++i)sprintf(hex+2*i,"%02x",out[i]);return hex;}
inline void emit(FILE*f,const State&s,unsigned pid,uintptr_t root){auto t=token(s,pid,root);fprintf(f,"{\"available\":%s,\"state_token\":",s.available&&!t.empty()?"true":"false");if(t.empty())fputs("null",f);else jsonString(f,t.c_str());fprintf(f,",\"execution_model_token\":\"%llx\",\"include_controller\":",(unsigned long long)s.model);if(s.available)fputs(s.cc()?"true":"false",f);else fputs("null",f);fputs(",\"scope\":\"exact_MGrid_native_fields_and_Apply_manager_inputs_not_all_Quantize_features\",\"error\":",f);jsonString(f,s.error);fputc('}',f);}
struct Pin{uintptr_t image=0,model=0;Pin()=default;Pin(const Pin&)=delete;Pin&operator=(const Pin&)=delete;~Pin(){if(model)((unsigned(*)(void*))(image+0x39c19c0))((void*)model);}bool acquire(uintptr_t b,const State&s){uintptr_t vt=0,a=0,r=0;if(!s.available||!nativeWindowContextRead(s.model,&vt,8)||vt!=b+0x5f43208||!nativeWindowContextRead(vt+8,&a,8)||a!=b+0x39c19a0||!nativeWindowContextRead(vt+16,&r,8)||r!=b+0x39c19c0)return false;((unsigned(*)(void*))a)((void*)s.model);image=b;model=s.model;return true;}};
}
