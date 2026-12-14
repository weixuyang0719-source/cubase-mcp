#include "semantic-formal-owner-core.hpp"
namespace semantic_owner_discovery {
// Same production discovery API. Every call proves fresh manager membership, not a caller-supplied address.
static Diagnostic decode(uintptr_t b,native_window_context::Row&row,bool(*read)(uintptr_t,void*,size_t)){
 Diagnostic d;auto legacy=decodeStatic(b,row,read);d.fieldLayoutDecoded=legacy.decoded;
 if(!semantic_window_interface::profile(b,read)){row.owner=row.ownerVt=0;d.reason="formal_UWindow_interface_binary_mismatch";return d;}
 native_window_context::Result list;bool member=native_window_context::acquire(b,read,list);if(member){member=false;for(unsigned i=0;i<list.count;++i)if(list.rows[i].window==row.window&&list.rows[i].windowVt==row.windowVt){member=true;break;}}
 struct Predicate{uintptr_t vtable;const char*ownerClass;};Predicate predicate{b+0x65ca2b8,nullptr};using Test=bool(*)(const void*,const void*);using Get=uintptr_t(*)(const void*);
 auto type=[&](uintptr_t w){return ((Test)(b+0x474ba70))(&predicate,(void*)w);};auto owner=[&](uintptr_t w){return ((Get)(b+0x475d4e0))((void*)w);};auto handle=[&](uintptr_t w){return ((Get)(b+0x4760e00))((void*)w);};
 auto valid=[](uintptr_t h){DWORD pid=0;if(!IsWindow((HWND)h))return false;DWORD tid=GetWindowThreadProcessId((HWND)h,&pid);return tid==GetCurrentThreadId()&&pid==GetCurrentProcessId()&&IsWindow((HWND)h);};
 auto supported=[&](uintptr_t vt){for(const auto&r:semantic_binding::roles)if(vt==b+r.ownerVT)return true;return false;};
 return semantic_formal_owner::discover(row,member,d,read,type,owner,handle,valid,supported);
}
}
