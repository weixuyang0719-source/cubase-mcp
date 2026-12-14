#include "media-browser-selected-path.hpp"
// Normalize only the exact native Browser primary or its formally proven +10 interface.
// QI/AddRef/Release all adjust the same receiver; no QI/factory call or reference mutation.
template<class Read>static bool nativeMediaBrowserPrimary(uintptr_t b,uintptr_t token,Read read,uintptr_t&primary){
 primary=0;if(!token)return false;uintptr_t vt=0;if(!read(token,&vt,8))return false;
 struct Pin{uintptr_t rva;size_t n;const unsigned char (&bytes)[9];};static const Pin pins[]={
{0x24849b0,9,::compat_pins::tokens.k378},
{0x2483c08,9,::compat_pins::tokens.k69},
{0x2484a98,9,::compat_pins::tokens.k69},
{0x2483d80,8,::compat_pins::tokens.k379},
 };for(const auto&p:pins){unsigned char bytes[9]{};if(!read(b+p.rva,bytes,p.n)|| compat_pins::compare(bytes,p.bytes,p.n))return false;}
 uintptr_t main=token;if(vt==b+0x604a5a0){
  if(token<0x10)return false;uintptr_t qi=0,add=0,release=0;
  if(!read(vt,&qi,8)||qi!=b+0x24849b0||!read(vt+8,&add,8)||add!=b+0x2483c08||!read(vt+0x10,&release,8)||release!=b+0x2484a98)return false;
  main=token-0x10;
 }else if(vt!=b+0x604a430)return false;
 uintptr_t mainVT=0,ifaceVT=0,getter=0,qi=0,add=0,release=0;
 if(!read(main,&mainVT,8)||mainVT!=b+0x604a430||!read(main+0x10,&ifaceVT,8)||ifaceVT!=b+0x604a5a0||!read(mainVT+0x30,&getter,8)||getter!=b+0x2483d80||!read(mainVT,&qi,8)||qi!=b+0x24847e0||!read(mainVT+8,&add,8)||add!=b+0x2483c00||!read(mainVT+0x10,&release,8)||release!=b+0x2484a90)return false;
 uintptr_t again=0;if(!read(token,&again,8)||again!=vt)return false;primary=main;return true;
}
// Main UI-thread adapter for a fresh exact manager-listed standalone MediaBay owner.
// Intended new diagnostic op: inspect_media_browser_selected_path:expected_pid=N:hwnd=hex
static bool nativeMediaBrowserOwner(uintptr_t b,unsigned pid,uintptr_t hwnd,uintptr_t&owner,uintptr_t&window,const char*&error){
 owner=window=0;if(pid!=GetCurrentProcessId()||!IsWindow((HWND)hwnd)){error="fresh_expected_PID_and_existing_HWND_required";return false;}DWORD observed=0;auto tid=GetWindowThreadProcessId((HWND)hwnd,&observed);if(observed!=pid||tid!=GetCurrentThreadId()){error="MediaBrowser_HWND_PID_or_thread_mismatch";return false;}if(!nativeWindowContextBinary(b)){error="native_window_manager_binary_unverified";return false;}
 native_window_context::Result rows;if(!native_window_context::acquire(b,nativeWindowContextRead,rows)){error=rows.error;return false;}unsigned hits=0;for(unsigned k=0;k<rows.count;++k){auto&r=rows.rows[k];uintptr_t primary=0;if(!nativeMediaBrowserPrimary(b,r.owner,nativeWindowContextRead,primary))continue;NativePlatformDescriptor platform;if(!r.platform||!readNativePlatformDescriptor(b,r.platform,nativeWindowContextRead,platform)||platform.hwnd!=hwnd)continue;uintptr_t ownerNow=0;if(!nativeWindowContextRead(r.window+0x78,&ownerNow,8)||ownerNow!=r.owner)continue;++hits;owner=primary;window=r.window;}
 if(hits!=1){error=hits?"native_MediaBrowser_owner_ambiguous":"no_direct_exact_native_MediaBrowser_owner_for_HWND";return false;}error=nullptr;return true;
}
static void inspectNativeMediaBrowserSelectedPath(FILE*f,const char*arg){
 unsigned pid=0;unsigned long long hwnd=0;int n=0;char canonical[120]{};if(!arg||sscanf(arg,"expected_pid=%u:hwnd=%llx%n",&pid,&hwnd,&n)!=2||arg[n]||!pid||!hwnd){controlError(f,"canonical_expected_PID_and_MediaBrowser_HWND_required");return;}snprintf(canonical,sizeof(canonical),"expected_pid=%u:hwnd=%llx",pid,hwnd);if(strcmp(canonical,arg)){controlError(f,"canonical_expected_PID_and_MediaBrowser_HWND_required");return;}
 uintptr_t b=(uintptr_t)GetModuleHandleW(nullptr),owner=0,window=0;const char*error=nullptr;if(!nativeMediaBrowserOwner(b,pid,(uintptr_t)hwnd,owner,window,error)){controlError(f,error);return;}
 struct Leases{std::vector<BridgeUnknown*>paths;~Leases(){for(auto p:paths)p->release();}}leases;
 // Unsupported IFPath is returned for explicit reader role refusal, never retained/invoked.
 auto acquire=[&](uintptr_t medium)->uintptr_t{using GetPath=void*(*)(void*);uintptr_t iface=(uintptr_t)((GetPath)(b+0x44c04a0))((void*)medium);if(iface<0x10)return 0;uintptr_t main=iface-0x10,vt=0,iv=0,add=0,release=0;if(!media_browser_selected_path::exactPathRole(b,iface,nativeWindowContextRead))return iface;auto path=(BridgeUnknown*)main;path->addRef();leases.paths.push_back(path);return iface;};
 auto s=media_browser_selected_path::inspect(b,owner,nativeWindowContextRead,acquire);uintptr_t ownerAfter=0,windowAfter=0;if(s.stable&&(!nativeMediaBrowserOwner(b,pid,(uintptr_t)hwnd,ownerAfter,windowAfter,error)||ownerAfter!=owner||windowAfter!=window)){s.ok=false;s.stable=false;s.error="native_MediaBrowser_window_owner_changed_during_snapshot";}
 media_browser_selected_path::emit(f,s);
}
