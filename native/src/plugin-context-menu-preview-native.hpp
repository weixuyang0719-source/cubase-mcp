#pragma once
#include "plugin-context-menu-preview-core.hpp"
#include "plugin-context-menu-preview-profile.hpp"
namespace plugin_menu_preview {
// Caller must freshly acquire the exact plugin instance/node/controller/SDK parameter,
// retain that instance for the entire call, and run on its validated host GUI thread.
// Read must reject inaccessible spans; Window must freshly verify native manager membership,
// formal UWindow/HWND/PID/UI thread/project binding. No active-window fallback is used.
template<class Read,class Fresh,class Window>struct NativeApi {
 Word base;void*node;Read read;Fresh scopeFresh;Window windowVerified;
 Owned rootLease,hostLease;const char*why="not_acquired";Word root=0,hostView=0,state=0,rawView=0;bool pinned=false;
 using Trace=void(*)(void*,const char*);Trace traceSink=nullptr;void*traceContext=nullptr;
 NativeApi(Word b,void*n,Read a,Fresh f,Window v,Trace trace=nullptr,void*ctx=nullptr):base(b),node(n),read(a),scopeFresh(f),windowVerified(v),traceSink(trace),traceContext(ctx){}
 void phase(const char*p){if(traceSink)traceSink(traceContext,p);}
 bool word(Word p,Word&v){return p&&read(p,&v,8);}
 const char*error()const{return why;}
 bool fresh(){phase("menu.api.fresh.scope.begin");bool scope=scopeFresh();phase("menu.api.fresh.scope.end");if(!scope)return false;phase("menu.api.fresh.window.begin");bool window=!root||windowVerified(root);phase("menu.api.fresh.window.end");return window&&(!hostView||sameView());}
 bool sameView(){Word s=0,v=0;return word(hostView+0x88,s)&&s==state&&word(s+0x20,v)&&v==rawView;}
 struct NativeArray{Word data=0,bytes=0,capacity=0;};
 bool acquire(void*&handler,void*&view,Result&r){
  if(!node||!profile(base,read)){why="source_pinned_host_profile_required";return false;}pinned=true;
  phase("menu.acquire.handler_QI.begin");auto handlerResult=query(node,handler3ID,&handler);phase("menu.acquire.handler_QI.end");if(handlerResult!=0||!handler){why="official_IComponentHandler3_unavailable";return false;}
  Word vt=0;if(!word((Word)handler,vt)||vt!=base+0x6175dd8){why="host_handler3_ABI_not_profiled";return false;}
  r.handler=(Word)handler;
  Word manager=0,mvt=0;if(!word(base+0x77c0740,manager)||!word(manager,mvt)||mvt!=base+0x65c9b08){why="native_window_manager_unavailable";return false;}
  // Exact original 2bda222..23e path after QI proven adjustment thunk.
  phase("menu.acquire.owner_window.begin");root=((Word(*)(void*,void*))(base+0x4741820))((void*)manager,(void*)((Word)handler-0x400));phase("menu.acquire.owner_window.end");
  if(!root){why="no_existing_exact_owner_window";return false;}
  phase("menu.acquire.window_verify.begin");bool validWindow=windowVerified(root);phase("menu.acquire.window_verify.end");if(!validWindow){why="exact_owner_window_GUI_project_binding_required";return false;}retain((void*)root);rootLease.p=(void*)root;r.window=root;
  NativeArray a{};
  phase("menu.acquire.view_enum.begin");((void*(*)(void*,NativeArray*,const char*,bool))(base+0x2c29fd0))((void*)root,&a,"UPlugView",true);phase("menu.acquire.view_enum.end");
  // Native enumerable owns one ref per element. Original host releases all rows then
  // 44439e0 frees its three-word native array. Keep this scope through view QI.
  struct ArrayScope{NativeApi*self;NativeArray*a;~ArrayScope(){self->phase("menu.acquire.array_release.begin");if(a->bytes%8==0&&a->bytes<=65536*8&&a->data){for(Word i=0;i<a->bytes;i+=8){Word p=0;if(self->word(a->data+i,p)&&p)release((void*)p);}}((void(*)(NativeArray*))(self->base+0x44fb7e0))(a);self->phase("menu.acquire.array_release.end");}} cleanup{this,&a};
  if(a.bytes%8||a.bytes>512*8||a.bytes>a.capacity||(a.bytes&&!a.data)){why="existing_view_enumeration_bounds_unavailable";return false;}
  unsigned found=0;
  for(Word i=0;i<a.bytes;i+=8){Word p=0,pvt=0;if(!word(a.data+i,p)||!p||!word(p,pvt)){why="existing_view_row_unreadable";return false;}
   if(!method<bool(*)(void*,const char*,bool)>((void*)p,7)((void*)p,"UPlugView",true)){why="enumerated_view_role_mismatch";return false;}
   Word s=0,v=0;if(!word(p+0x88,s)||!s||!word(s+0x20,v)){why="existing_view_storage_unreadable";return false;}
   if(!v)continue;++found;hostView=p;state=s;rawView=v;
  }
  if(found!=1){why=found?"multiple_existing_views_for_owner":"no_attached_existing_IPlugView";return false;}
  retain((void*)hostView);hostLease.p=(void*)hostView;
  phase("menu.acquire.view_QI.begin");auto viewResult=query((void*)rawView,plugViewID,&view);phase("menu.acquire.view_QI.end");if(viewResult!=0||!view||(Word)view!=rawView){why="retained_exact_official_IPlugView_required";return false;}
  if(!fresh()){why="existing_view_changed_during_acquisition";return false;}
  r.hostView=hostView;r.plugView=rawView;return true;
 }
 void*create(void*handler,void*view,const uint32_t*id){return method<void*(*)(void*,void*,const uint32_t*)>(handler,3)(handler,view,id);}
 bool menuRole(void*menu){Word vt=0,count=0,item=0;return pinned&&word((Word)menu,vt)&&vt==base+0x61742f8&&word(vt+24,count)&&count==base+0x2c08190&&word(vt+32,item)&&item==base+0x2c081b0;}
};
}
