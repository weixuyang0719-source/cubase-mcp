#pragma once
namespace semantic_native_hwnd {
struct Query {uintptr_t hwnd=0,state=0,platform=0,platformVT=0,getter=0;bool available=false;const char*error="not_queried";};
template<class Read,class NativeGet,class Validate>Query query(uintptr_t b,const native_window_context::Row&w,Read read,NativeGet get,Validate validate){
 Query q;auto fail=[&](const char*e){q.error=e;return q;};unsigned char code[29]{};
 static constexpr const auto& pin = ::compat_pins::tokens.k1215;
 if(!read(b+0x4760e00,code,29)|| compat_pins::compare(code,pin,29))return fail("native_UWindow_handle_getter_binary_mismatch");
 if(w.windowVt!=b+0x65cc6c0&&w.windowVt!=b+0x5eeec20&&w.windowVt!=b+0x5fb6f60)return fail("native_UWindow_handle_role_unsupported");
 uintptr_t vt=0,back=0;if(!read(w.window,&vt,8)||vt!=w.windowVt||!read(w.window+0x80,&q.state,8)||!q.state||!read(q.state,&back,8)||back!=w.window||!read(q.state+0x80,&q.platform,8)||!q.platform||!read(q.platform,&q.platformVT,8)||!read(q.platformVT+0x68,&q.getter,8))return fail("native_UWindow_handle_context_invalid");
 // Invoke the actual UWindow method, never an invented platform slot ABI.
 q.hwnd=get(w.window);if(!q.hwnd)return fail("native_UWindow_handle_unavailable");
 uintptr_t state=0,platform=0,pvt=0,getter=0;if(!read(w.window,&vt,8)||vt!=w.windowVt||!read(w.window+0x80,&state,8)||state!=q.state||!read(state,&back,8)||back!=w.window||!read(state+0x80,&platform,8)||platform!=q.platform||!read(platform,&pvt,8)||pvt!=q.platformVT||!read(pvt+0x68,&getter,8)||getter!=q.getter)return fail("native_UWindow_handle_context_changed");
 if(!validate(q.hwnd))return fail("native_UWindow_handle_live_PID_thread_validation_failed");q.available=true;q.error=nullptr;return q;
}
}
