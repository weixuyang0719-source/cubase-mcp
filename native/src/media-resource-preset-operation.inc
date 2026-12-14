#pragma once
#include "media-resource-stream-profile.hpp"
#include "media-resource-stream-bytes.hpp"
// Include after selected-path operation and the existing Instrument strict preset parser.
static std::string mediaResourceDigest(const std::vector<unsigned char>&v){auto h=stripBinaryIdentity(v);if(!h.valid)return {};char text[65]{};for(unsigned i=0;i<32;++i)snprintf(text+2*i,3,"%02x",h.digest[i]);return text;}
// Explicit local side effect only; default '-' never opens an output file.
static bool mediaResourceOutputPath(const std::string&hex,std::wstring&out,HANDLE&parent){
 parent=INVALID_HANDLE_VALUE;if(hex=="-"){out.clear();return true;}
 wchar_t decoded[1100]{};
 if(!mixdown_formal_native::utf8Hex(hex.c_str(),decoded,1100))return false;
 out.assign(decoded);
 if(out.size()>1000)return false;
 for(auto&c:out)if(c==L'/')c=L'\\';
 const bool drive=out.size()>=3&&out[1]==L':'&&out[2]==L'\\';
 const bool unc=out.size()>=3&&out[0]==L'\\'&&out[1]==L'\\'&&out[2]!=L'?'&&out[2]!=L'.';
 if(!drive&&!unc)return false;
 if(out.find(L':',2)!=std::wstring::npos||out.find(L"\\.\\")!=std::wstring::npos||out.find(L"\\..\\")!=std::wstring::npos||out.size()<10||_wcsicmp(out.c_str()+out.size()-10,L".vstpreset"))return false;
 wchar_t full[1100]{};DWORD n=GetFullPathNameW(out.c_str(),1100,full,nullptr);if(!n||n>=1100||out!=full)return false;
 auto slash=out.find_last_of(L'\\');if(slash==std::wstring::npos)return false;auto dir=out.substr(0,slash==2?3:slash);auto leaf=out.substr(slash+1);auto stem=leaf.substr(0,leaf.find(L'.'));for(auto&c:stem)c=towupper(c);if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL"||(stem.size()==4&&(stem.substr(0,3)==L"COM"||stem.substr(0,3)==L"LPT")&&stem[3]>=L'1'&&stem[3]<=L'9'))return false;
 parent=CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);if(parent==INVALID_HANDLE_VALUE)return false;
 BY_HANDLE_FILE_INFORMATION info{};
 wchar_t resolved[1200]{};
 n=GetFinalPathNameByHandleW(parent,resolved,1200,FILE_NAME_NORMALIZED);
 if(!n||n>=1200||!GetFileInformationByHandle(parent,&info)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)){
  CloseHandle(parent);parent=INVALID_HANDLE_VALUE;return false;
 }
 // Use the opened directory's normalized identity rather than re-resolving the supplied
 // path through a junction on write. The caller holds the directory until creation and readback.
 out.assign(resolved,n);
 if(out.back()!=L'\\')out+=L'\\';
 out+=leaf;
 return true;
}
static void mediaResourceWriteNew(const std::wstring&outputPath,const std::vector<unsigned char>&bytes,bool&fileCreated,bool&fileWritten,size_t&written,const char*&fileError){
 fileCreated=false;fileWritten=false;written=0;fileError=nullptr;
 if(!outputPath.empty()){
  HANDLE out=CreateFileW(outputPath.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(out==INVALID_HANDLE_VALUE)fileError="unique_destination_create_failed_no_overwrite";
  else{fileCreated=true;while(written<bytes.size()){DWORD got=0;DWORD want=(DWORD)std::min<size_t>(65536,bytes.size()-written);if(!WriteFile(out,bytes.data()+written,want,&got,nullptr)||!got||got>want){fileError="output_write_failed_file_may_be_partial_no_replay";break;}written+=got;}
   if(!fileError&&!FlushFileBuffers(out))fileError="output_flush_failed_file_exists_no_replay";
   if(!fileError){LARGE_INTEGER zero{};if(!SetFilePointerEx(out,zero,nullptr,FILE_BEGIN))fileError="output_verify_seek_failed_file_exists_no_replay";
    std::vector<unsigned char>check(bytes.size());size_t read=0;while(!fileError&&read<check.size()){DWORD got=0,want=(DWORD)std::min<size_t>(65536,check.size()-read);if(!ReadFile(out,check.data()+read,want,&got,nullptr)||!got||got>want){fileError="output_verify_read_failed_file_exists_no_replay";break;}read+=got;}if(!fileError&&check!=bytes)fileError="output_verify_bytes_mismatch_file_exists_no_replay";
   }
   if(!CloseHandle(out)&&!fileError)fileError="output_close_failed_file_exists_no_replay";
   fileWritten=!fileError;
  }
 }
}
static void inspectSelectedMediaPresetResource(FILE*f,const char*arg){
 unsigned pid=0;unsigned long long root=0,hwnd=0,medium=0,iface=0;
 char ref[65]{},output[4097]{},canonical[4500]{};
 int prefixUsed=0,used=0;
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:%n",&pid,&root,&prefixUsed)!=2||!prefixUsed||!root){
  controlError(f,"canonical_pid_root_and_fresh_selected_Medium_IFPath_resource_required");return;
 }
 const char* fields=arg+prefixUsed;
 if(pid!=GetCurrentProcessId()||sscanf(fields,"hwnd=%llx:expected_medium=%llx:expected_ifpath=%llx:expected_resource_ref=%64[0-9a-f]:output_hex=%4096[^:]%n",&hwnd,&medium,&iface,ref,output,&used)!=5||!used||fields[used]||strlen(ref)!=64||!hwnd||!medium||!iface){
  controlError(f,"canonical_fresh_selected_Medium_IFPath_resource_required");return;
 }
 snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:hwnd=%llx:expected_medium=%llx:expected_ifpath=%llx:expected_resource_ref=%s:output_hex=%s",pid,root,hwnd,medium,iface,ref,output);
 if(strcmp(canonical,arg)){controlError(f,"canonical_fresh_selected_Medium_IFPath_resource_required");return;}
 auto sameProject=[&]{
  auto* p=currentProjectOwned();
  const bool same=p&&(uintptr_t)p==root;
  if(p)p->release();
  return same;
 };
 if(!sameProject()){controlError(f,"native_export_requires_expected_active_project_root");return;}
 std::wstring outputPath;HANDLE parentHandle=INVALID_HANDLE_VALUE;if(!mediaResourceOutputPath(output,outputPath,parentHandle)){controlError(f,"explicit_new_vstpreset_in_existing_output_directory_required");return;}
 struct ParentLease{HANDLE h;~ParentLease(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}}parentLease{parentHandle};
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr),owner=0,window=0;const char*error=nullptr;
 if(!nativeMediaBrowserOwner(b,pid,(uintptr_t)hwnd,owner,window,error)){controlError(f,error);return;}
 if(!media_resource_stream_profile::verify(b,nativeWindowContextRead)){controlError(f,"original_resource_service_code_profile_changed");return;}
 struct Refs{std::vector<BridgeUnknown*>v;~Refs(){for(auto*p:v)p->release();}}refs;
 auto acquire=[&](uintptr_t m)->uintptr_t{using Get=void*(*)(void*);auto p=(uintptr_t)((Get)(b+0x44c04a0))((void*)m);if(p<0x10)return 0;if(!media_browser_selected_path::exactPathRole(b,p,nativeWindowContextRead))return p;auto*primary=(BridgeUnknown*)(p-0x10);primary->addRef();refs.v.push_back(primary);return p;};
 auto before=media_browser_selected_path::inspect(b,owner,nativeWindowContextRead,acquire);
 if(!before.stable||before.selection.medium!=medium||before.pathInterface!=iface||media_browser_selected_path::resourceRef(medium,iface,before.parts)!=ref){controlError(f,"fresh_selected_resource_identity_conflict");return;}
 uintptr_t service=0,vt=0,method=0,qi=0,add=0,release=0;
 if(!nativeWindowContextRead(b+0x760f5c8,&service,8)||!service||!nativeWindowContextRead(service,&vt,8)||vt!=b+0x65a0fe0||!nativeWindowContextRead(vt,&qi,8)||qi!=b+0x45ca7d0||!nativeWindowContextRead(vt+8,&add,8)||add!=b+0x45ca0b0||!nativeWindowContextRead(vt+16,&release,8)||release!=b+0x45ca8e0||!nativeWindowContextRead(vt+0xd0,&method,8)||method!=b+0x45c10b0){controlError(f,"exact_original_resource_service_unavailable");return;}
 auto*s=(BridgeUnknown*)service;s->addRef();refs.v.push_back(s);
 // Same original2bc0730(false) open: mode5. Never mode3 (contains write bit).
 using Open=void*(*)(void*,void*,unsigned,void*);auto*opened=(BridgeUnknown*)((Open)method)((void*)service,(void*)before.pathPrimary,5,nullptr);
 if(!opened){controlError(f,"resource_read_stream_unavailable_no_fallback");return;}refs.v.push_back(opened);
 preset_resource_bytes_candidate::Ops ops{
 [](void*p,const unsigned char*i,void**o)->int32_t{return ((BridgeUnknown*)p)->query(i,o);},
 [](void*p){((BridgeUnknown*)p)->release();},
 [](void*p,void*out,int32_t n,int32_t*got)->int32_t{return slot<int32_t(*)(void*,void*,int32_t,int32_t*)>(p,3)(p,out,n,got);},
 [](void*p,int64_t pos,int32_t mode,int64_t*actual)->int32_t{return slot<int32_t(*)(void*,int64_t,int32_t,int64_t*)>(p,5)(p,pos,mode,actual);}};
 std::vector<unsigned char>bytes;if(!preset_resource_bytes_candidate::readBounded(opened,ops,bytes)){controlError(f,"standard_IBStream_or_bounded_complete_read_unsupported");return;}
 instrument_preset_state::Preset preset;std::string why;bool stateEligible=instrument_preset_state::parseContainer(bytes,preset,why);
 // Missing Comp is the final existing parser check: prior complete table/range/duplicate/overlap checks already succeeded.
 bool validContainer=stateEligible||why=="component_chunk_required";
 if(!validContainer){fprintf(f,"\"ok\":false,\"resource_bytes_read\":true,\"resource_bytes\":%zu,\"error\":\"%s\",\"container_parse_error\":\"%s\",\"file_created\":false,\"plugin_state_setter_called\":false}",bytes.size(),why.c_str(),why.c_str());return;}
 auto after=media_browser_selected_path::inspect(b,owner,nativeWindowContextRead,acquire);uintptr_t so=0,oa=0,wa=0;
 if(!after.stable||after.selection.medium!=medium||after.pathInterface!=iface||!media_browser_selected_path::samePathParts(before.parts,after.parts)||media_browser_selected_path::resourceRef(medium,iface,after.parts)!=ref||!nativeWindowContextRead(b+0x760f5c8,&so,8)||so!=service||!nativeMediaBrowserOwner(b,pid,(uintptr_t)hwnd,oa,wa,error)||oa!=owner||wa!=window){controlError(f,"selected_resource_or_service_changed_during_read");return;}
 auto hash=mediaResourceDigest(bytes),ch=stateEligible?mediaResourceDigest(preset.comp):std::string{},ct=preset.hasCont?mediaResourceDigest(preset.cont):std::string{};if(hash.empty()||(stateEligible&&ch.empty())||(preset.hasCont&&ct.empty())){controlError(f,"resource_digest_unavailable");return;}
 if(!sameProject()){controlError(f,"native_preset_resource_project_changed");return;}
 bool fileCreated=false,fileWritten=false;size_t written=0;const char*fileError=nullptr;mediaResourceWriteNew(outputPath,bytes,fileCreated,fileWritten,written,fileError);
 auto u32=[&](size_t q){uint32_t v=0;for(unsigned j=0;j<4;++j)v|=(uint32_t)bytes[q+j]<<(8*j);return v;};
 auto u64=[&](size_t q){uint64_t v=0;for(unsigned j=0;j<8;++j)v|=(uint64_t)bytes[q+j]<<(8*j);return v;};size_t table=(size_t)u64(40);
 fprintf(f,"\"ok\":%s,\"host_read_only\":true,\"resource_bytes_read\":true,\"resource_ref\":\"%s\",\"selected_Medium\":\"%llx\",\"IFPath\":\"%llx\",\"selection_and_service_stable\":true,\"standard_IBStream_QI_succeeded\":true,\"open_mode\":5,\"resource_bytes\":%zu,\"resource_sha256\":\"%s\",\"processor_FUID_ASCII\":\"%.32s\",\"container_valid\":true,\"component_state_eligible\":%s,\"container_state_eligibility_error\":\"%s\",\"chunks\":[",fileError?"false":"true",ref,medium,iface,bytes.size(),hash.c_str(),(const char*)bytes.data()+8,stateEligible?"true":"false",stateEligible?"":why.c_str());
 for(unsigned i=0;i<u32(table+4);++i){size_t q=table+8+20*i;fprintf(f,"%s{\"id\":\"",i?",":"");for(unsigned k=0;k<4;++k){unsigned char c=bytes[q+k];if(c=='\\'||c=='"')fputc('\\',f);fputc(c,f);}auto offset=(size_t)u64(q+4),size=(size_t)u64(q+12);std::vector<unsigned char>chunk(bytes.begin()+offset,bytes.begin()+offset+size);auto digest=mediaResourceDigest(chunk);fprintf(f,"\",\"offset\":%llu,\"bytes\":%llu,\"sha256\":\"%s\"}",(unsigned long long)offset,(unsigned long long)size,digest.c_str());}
 fputs("],\"Comp\":",f);if(stateEligible)fprintf(f,"{\"bytes\":%zu,\"sha256\":\"%s\"}",preset.comp.size(),ch.c_str());else fputs("null",f);fputs(",\"Cont\":",f);
 if(!stateEligible)fputs("{\"projected\":false,\"presence_and_bytes\":\"see_validated_chunks\"}",f);else if(preset.hasCont)fprintf(f,"{\"bytes\":%zu,\"sha256\":\"%s\"}",preset.cont.size(),ct.c_str());else fputs("null",f);
 fprintf(f,",\"file_created\":%s,\"file_written\":%s,\"file_bytes_written\":%zu,\"output_hex\":\"%s\",\"file_error\":\"%s\",\"container_format\":\"strict_version1_VST3\",\"plugin_state_setter_called\":false,\"preset_loaded\":false,\"selection_changed\":false,\"complete_preset_loading_or_sound_claimed\":false}",fileCreated?"true":"false",fileWritten?"true":"false",written,output,fileError?fileError:"");
}
