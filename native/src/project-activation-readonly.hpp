#pragma once
#include <cstdint>
#include <cstring>
namespace project_activation_candidate {
struct Row{uintptr_t object=0,root=0,rootVtable=0;bool active=false;};
struct Snapshot{bool available=false,busy=false,blocked=false;uintptr_t manager=0,service=0,activeObject=0,activeRoot=0,otherController=0;int count=0;Row rows[64]{};const char*error="not_read";};
template<class Read> bool binary(uintptr_t image,Read read){
 {static constexpr const auto& expected = ::compat_pins::tokens.k1067;unsigned char got[sizeof(expected)];if(!read(image+0x3228ff0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1068;unsigned char got[sizeof(expected)];if(!read(image+0x3229760,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1069;unsigned char got[sizeof(expected)];if(!read(image+0x3227ec0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1070;unsigned char got[sizeof(expected)];if(!read(image+0x32280c1,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1071;unsigned char got[sizeof(expected)];if(!read(image+0x322a810,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1072;unsigned char got[sizeof(expected)];if(!read(image+0x3228fa0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1073;unsigned char got[sizeof(expected)];if(!read(image+0x3228fc0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1074;unsigned char got[sizeof(expected)];if(!read(image+0x4554750,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1075;unsigned char got[sizeof(expected)];if(!read(image+0x32280a4,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1076;unsigned char got[sizeof(expected)];if(!read(image+0x3227d57,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k1077;unsigned char got[sizeof(expected)];if(!read(image+0x4553c00,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{static constexpr const auto& expected = ::compat_pins::tokens.k247;unsigned char got[sizeof(expected)];if(!read(image+0x19b73d0,got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
{uintptr_t v=0;if(!read(image+0x5ede808+0xd0,&v,8)||v!=image+0x19b73d0)return false;}
{uintptr_t v=0;if(!read(image+0x5ede808+0xf0,&v,8)||v!=image+0x4553f00)return false;}
{uintptr_t v=0;if(!read(image+0x5ede808+0x108,&v,8)||v!=image+0x4554750)return false;}
return true;}
template<class Read> Snapshot acquire(uintptr_t image,Read read){Snapshot s;auto ptr=[&](uintptr_t a,uintptr_t&v){return a&&read(a,&v,8);};uintptr_t vt=0,listvt=0,head=0,tail=0;
if(!binary(image,read)){s.error="activation_profile_mismatch";return s;}
if(!ptr(image+0x7765200,s.manager)||!s.manager||!ptr(s.manager,vt)||vt!=image+0x61e6a60||!ptr(s.manager+0x10,vt)||vt!=image+0x61e6b28){s.error="project_manager_role_mismatch";return s;}
s.service=s.manager+0x10;
unsigned char flags[2]{};if(!read(s.manager+0x70,flags,2)||!ptr(s.manager+0xf8,s.activeObject)||!ptr(s.manager+0x100,s.otherController)){s.error="manager_fields_unreadable";return s;}s.busy=flags[0]!=0;s.blocked=flags[1]!=0;
uintptr_t list=s.manager+0x78;if(!ptr(list,listvt)||listvt!=image+0x5ede808||!read(list+0x10,&s.count,4)||s.count<0||s.count>64||!ptr(list+0x18,head)||!ptr(list+0x20,tail)){s.error="open_project_list_unassessed";return s;}
if((s.count==0)!=(head==0)||(s.count==0)!=(tail==0)){s.error="open_project_list_empty_mismatch";return s;}
uintptr_t node=head,last=0,seen[64]{},links[64]{};int matches=0;
for(int i=0;i<s.count;++i){for(int j=0;j<i;++j)if(seen[j]==node){s.error="open_project_list_cycle";return s;}seen[i]=node;uintptr_t next=0;auto&r=s.rows[i];if(!node||!ptr(node,next)||!ptr(node+8,r.object)||!r.object||r.object>UINTPTR_MAX-0x98){s.error="open_project_node_unreadable";return s;}links[i]=next;r.root=r.object+0x98;if(!ptr(r.root,r.rootVtable)||r.rootVtable!=image+0x61d9160){s.error="open_project_root_role_mismatch";return s;}for(int j=0;j<i;++j)if(s.rows[j].object==r.object){s.error="duplicate_project_object";return s;}r.active=r.object==s.activeObject;if(r.active){++matches;s.activeRoot=r.root;}last=node;node=next;}
if(node||last!=tail||(s.activeObject&&matches!=1)){s.error="active_project_membership_mismatch";return s;}
// Re-read every observed edge and payload: unchanged endpoints alone cannot detect a stale middle node.
for(int i=0;i<s.count;++i){uintptr_t n=0,o=0,v=0;if(!ptr(seen[i],n)||n!=links[i]||!ptr(seen[i]+8,o)||o!=s.rows[i].object||!ptr(s.rows[i].root,v)||v!=s.rows[i].rootVtable){s.error="open_project_nodes_changed";return s;}}
uintptr_t again=0,h=0,t=0,a=0,lv=0,ov=0,mv=0,sv=0;int count=0;unsigned char af[2]{};if(!ptr(image+0x7765200,again)||again!=s.manager||!ptr(s.manager,mv)||mv!=image+0x61e6a60||!ptr(s.service,sv)||sv!=image+0x61e6b28||!ptr(list,lv)||lv!=listvt||!ptr(s.manager+0x100,ov)||ov!=s.otherController||!read(list+0x10,&count,4)||count!=s.count||!ptr(list+0x18,h)||h!=head||!ptr(list+0x20,t)||t!=tail||!ptr(s.manager+0xf8,a)||a!=s.activeObject||!read(s.manager+0x70,af,2)|| compat_pins::compare(af,flags,2)){s.error="project_manager_changed";return s;}s.available=true;s.error=nullptr;return s;}
}
