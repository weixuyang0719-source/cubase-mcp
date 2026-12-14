#pragma once
#include <cstdint>
#include <cstring>
struct EditorOwnedViewRow {uintptr_t object=0,vtable=0;bool current=false;};
struct EditorOwnedViews {uintptr_t primary=0,current=0;int count=0;EditorOwnedViewRow rows[128]{};const char*error="not_read";bool complete=false;};
template<class Read>bool readEditorOwnedViews(uintptr_t image,uintptr_t verifiedMTimePrimary,Read read,EditorOwnedViews&out){
 out={};out.primary=verifiedMTimePrimary;auto ptr=[&](uintptr_t a,uintptr_t&v){return a&&a<=UINTPTR_MAX-8&&read(a,&v,8);};auto fail=[&](const char*e){out.error=e;return false;};
 static constexpr const auto& activeGetter = ::compat_pins::tokens.k191;static constexpr const auto& indexGetter = ::compat_pins::tokens.k192;unsigned char bytes[17]{};
 if(!read(image+0x4725c40,bytes,8)|| compat_pins::compare(bytes,activeGetter,8)||!read(image+0x4725ab0,bytes,17)|| compat_pins::compare(bytes,indexGetter,17))return fail("editor_owned_view_binary_mismatch");
 uintptr_t vt=0,head=0,tail=0;const uintptr_t p=verifiedMTimePrimary,list=p+0x280;
 if(!p||p>UINTPTR_MAX-0x2b0||!ptr(p,vt)||vt!=image+0x62c53c8)return fail("not_verified_mtime_primary");
 if(!ptr(list,vt)||vt!=image+0x5ede808||!read(list+0x10,&out.count,4)||out.count<0||out.count>128||!ptr(list+0x18,head)||!ptr(list+0x20,tail)||!ptr(p+0x2a8,out.current))return fail("editor_owned_view_container_invalid");
 if((out.count==0)!=(head==0)||(out.count==0)!=(tail==0))return fail("editor_owned_view_endpoints_invalid");
 uintptr_t nodes[128]{},nexts[128]{},node=head,last=0;int active=0;
 for(int i=0;i<out.count;++i){for(int j=0;j<i;++j)if(node==nodes[j])return fail("editor_owned_view_cycle");nodes[i]=node;auto&r=out.rows[i];if(!ptr(node,nexts[i])||!ptr(node+8,r.object)||!ptr(r.object,r.vtable))return fail("editor_owned_view_item_unreadable");for(int j=0;j<i;++j)if(r.object==out.rows[j].object)return fail("editor_owned_view_duplicate");r.current=r.object==out.current;active+=r.current;last=node;node=nexts[i];}
 if(node||last!=tail||(out.current&&active!=1))return fail("editor_current_view_membership_mismatch");
 for(int i=0;i<out.count;++i){uintptr_t n=0,o=0,v=0;if(!ptr(nodes[i],n)||n!=nexts[i]||!ptr(nodes[i]+8,o)||o!=out.rows[i].object||!ptr(o,v)||v!=out.rows[i].vtable)return fail("editor_owned_view_item_changed");}
 int count=0;uintptr_t a=0,h=0,t=0;if(!read(list+0x10,&count,4)||count!=out.count||!ptr(list+0x18,h)||h!=head||!ptr(list+0x20,t)||t!=tail||!ptr(p+0x2a8,a)||a!=out.current||!ptr(p,vt)||vt!=image+0x62c53c8)return fail("editor_owned_view_changed");
 out.complete=true;out.error=nullptr;return true;
}
// Match evidence, never a selected=true inference. Multiple matches remain independent.
static unsigned editorSelectionExactJoin(const EditorOwnedViews&views,uintptr_t context,uintptr_t view,uintptr_t root,int index){if(!views.complete||index<0||index>=views.count)return 0;uintptr_t o=views.rows[index].object;return (context==o?1u:0u)|(view==o?2u:0u)|(root==o?4u:0u);}
