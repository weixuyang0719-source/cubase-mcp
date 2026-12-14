// Include after semantic-binding-native.inc. UI-thread readonly. No platform/ HWND inference.
namespace semantic_binding_lookup {
static bool profile(uintptr_t b){unsigned char v[16];
 {static constexpr const auto& e = ::compat_pins::tokens.k1185;if(!nativeWindowContextRead(b+0x4741d30,v,16)|| compat_pins::compare(v,e,16))return false;}  // 15.0.30: only the lea disp32 differs from 15.0.6 (0x01e587cd -> 0x01e8857d); the rest of the prologue is byte-identical
 {static constexpr const auto& e = ::compat_pins::tokens.k1186;if(!nativeWindowContextRead(b+0x47413d0,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1187;if(!nativeWindowContextRead(b+0x474ba70,v,16)|| compat_pins::compare(v,e,16))return false;}
 {static constexpr const auto& e = ::compat_pins::tokens.k1188;if(!nativeWindowContextRead(b+0x475d4e0,v,16)|| compat_pins::compare(v,e,16))return false;}
return true;}
}
static void inspectSemanticBindingClassLookup(FILE*f,const char*arg){
 if(arg&&*arg){controlError(f,"class_lookup_takes_no_arguments");return;}
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr),manager=0;
 if(!nativeWindowContextBinary(b)||!semantic_binding::profile(b,nativeWindowContextRead)||!semantic_binding_lookup::profile(b)){controlError(f,"unsupported_semantic_class_lookup_binary");return;}
 native_window_context::Result list;if(!native_window_context::acquire(b,nativeWindowContextRead,list)||!nativeWindowContextRead(b+0x77c0740,&manager,8)){controlError(f,"fresh_native_window_manager_required");return;}
 using Find=uintptr_t(*)(void*,const char*);using GetOwner=uintptr_t(*)(void*);
 const char*names[]={"RepeatEventsParamDialogController","PAudioExportController","PQuantizePanelController"};
 fputs("\"ok\":true,\"read_only\":true,\"source\":\"formal_native_window_manager_class_predicate\",\"first_match_only\":true,\"families\":[",f);
 for(unsigned k=0;k<3;++k){if(k)fputc(',',f);uintptr_t w=((Find)(b+0x4741d30))((void*)manager,names[k]);
 fprintf(f,"{\"class\":\"%s\",\"window_token\":\"%llx\",\"found\":%s",names[k],(unsigned long long)w,w?"true":"false");
 bool member=false;for(unsigned i=0;i<list.count;++i)if(list.rows[i].window==w)member=true;
 fprintf(f,",\"fresh_list_member\":%s,\"hwnd_binding_known\":false",member?"true":"false");
 BridgeUnknown*primary=nullptr;uintptr_t owner=0,ov=0,pv=0;const semantic_binding::Role*role=nullptr;
 if(w&&member){owner=((GetOwner)(b+0x475d4e0))((void*)w);if(owner&&nativeWindowContextRead(owner,&ov,8))for(auto&r:semantic_binding::roles)if(ov==b+r.ownerVT){unsigned char iid[16];memcpy(iid,(void*)(b+0x7794438),16);if(((BridgeUnknown*)owner)->query(iid,(void**)&primary)==OK&&primary&&nativeWindowContextRead((uintptr_t)primary,&pv,8)&&pv==b+r.primaryVT)role=&r;break;}}
 fprintf(f,",\"owner_token\":\"%llx\",\"owner_vtable_rva\":\"%llx\",\"exact_family_QI_verified\":%s",(unsigned long long)owner,(unsigned long long)(ov?ov-b:0),role?"true":"false");
 if(role){uintptr_t c=(uintptr_t)primary+role->offset,cv=0;bool valid=nativeWindowContextRead(c,&cv,8)&&(role->offset?cv==b+0x65bee80:cv==pv);fprintf(f,",\"controller_role_verified\":%s",valid?"true":"false");if(valid){auto page=semantic_binding::inspect(b,c,0,16,nativeWindowContextRead,semantic_binding_native::integer);fprintf(f,",\"total\":%u,\"page_complete\":%s,\"parameters\":[",page.total,page.complete?"true":"false");if(page.complete)for(unsigned n=0;n<page.count;++n){if(n)fputc(',',f);semantic_binding_native::emit(f,b,page.rows[n]);}fputc(']',f);}}
 if(primary)primary->release();fputc('}',f);
 }
 fputs("],\"project_context_verified\":false,\"mutation_attempted\":false,\"undo_kind\":\"NA_project_read_only\"}",f);
}
