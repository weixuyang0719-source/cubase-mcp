#pragma once
static void stripProcessingOwnerIdentity(FILE*,BridgeUnknown*);
static void stripEmitProcessingComponentCapture(FILE*,BridgeUnknown*);
struct StripCodeModuleIdentity{bool found=false,executable=false;std::string path;uintptr_t relative=0;std::vector<unsigned char>prefix;};
static StripCodeModuleIdentity stripCodeModuleIdentity(uintptr_t address){
 StripCodeModuleIdentity out;if(!address)return out;HMODULE owner=nullptr;
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)address,&owner))return out;
 wchar_t path[32768];DWORD count=GetModuleFileNameW(owner,path,32768);if(!count||count>=32768)return out;
 int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,count,nullptr,0,nullptr,nullptr);if(bytes<=0)return out;out.path.resize(bytes);WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,count,&out.path[0],bytes,nullptr,nullptr);
 out.found=true;out.relative=address-(uintptr_t)owner;MEMORY_BASIC_INFORMATION info{};
 if(VirtualQuery((void*)address,&info,sizeof(info))==sizeof(info)&&info.State==MEM_COMMIT&&!(info.Protect&(PAGE_GUARD|PAGE_NOACCESS))){DWORD p=info.Protect&255;out.executable=p==PAGE_EXECUTE||p==PAGE_EXECUTE_READ||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;if(out.executable){SIZE_T n=0;unsigned char buffer[32];if(ReadProcessMemory(GetCurrentProcess(),(void*)address,buffer,sizeof(buffer),&n)&&n==sizeof(buffer))out.prefix.assign(buffer,buffer+n);}}
 return out;
}
static void stripEmitCodeModuleIdentity(FILE*f,uintptr_t address){auto r=stripCodeModuleIdentity(address);fprintf(f,"{\"available\":%s,\"module_path\":",r.found?"true":"false");if(r.found)jsonString(f,r.path.c_str());else fputs("null",f);fputs(",\"relative_rva\":",f);if(r.found)fprintf(f,"\"%llx\"",(unsigned long long)r.relative);else fputs("null",f);fprintf(f,",\"executable\":%s,\"code_prefix_hex\":\"",r.executable?"true":"false");for(auto b:r.prefix)fprintf(f,"%02x",b);fputs("\"}",f);}
static void stripStateModuleIdentityOperation(FILE*f,void*channels,const char*op){
 static const char prefix[]="inspect_strip_state_module_identity:";if(!op||strncmp(op,prefix,sizeof(prefix)-1)||strlen(op)>768){controlError(f,"invalid_strip_state_module_identity_request");return;}char translated[1024];sprintf_s(translated,"inspect_strip_standard_parameters:%s:offset=0:limit=1",op+sizeof(prefix)-1);StripStandardRequest request;if(!stripStandardParse(translated,request)||request.operation!=0){controlError(f,"invalid_strip_state_module_identity_request");return;}
 StripStandardTarget target;const char*error=nullptr;if(!stripStandardAcquire(channels,request.target,target,false,&error)){controlError(f,error);return;}
 StripMenuOwnerState before,after;if(!captureStripMenuOwner(channels,request.target,before,&error)){stripStandardRelease(target);controlError(f,error);return;}
 fprintf(f,"\"read_only_project\":true,\"controller_source\":");jsonString(f,target.controllerSource);auto**vt=*(void***)target.controller;
 const char*names[]={"controller_vtable","controller_set_component_state","controller_set_state","controller_get_state"};int indices[]={-1,5,6,7};for(int i=0;i<4;++i){fprintf(f,",\"%s\":",names[i]);stripEmitCodeModuleIdentity(f,(uintptr_t)(indices[i]<0?(void*)vt:vt[indices[i]]));}
 stripProcessingOwnerIdentity(f,(BridgeUnknown*)target.node);
 stripEmitProcessingComponentCapture(f,(BridgeUnknown*)target.node);
 bool same=stripStandardSame(channels,request.target,target)&&captureStripMenuOwner(channels,request.target,after,&error)&&stripMenuOwnerEqual(before,after);fprintf(f,",\"ok\":%s,\"controlled_project_state_unchanged\":%s,\"state_getters_executed\":false,\"state_setters_executed\":false,\"undo_kind\":\"not_applicable\"}",same?"true":"false",same?"true":"false");releaseStripMenuOwner(before);releaseStripMenuOwner(after);stripStandardRelease(target);
}
