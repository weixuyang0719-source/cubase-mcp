#pragma once
#include "track-remove-action-tag-core.hpp"
namespace track_remove_action_tag_native {
struct State{uintptr_t image=0;};
static bool profile(void*c){auto b=((State*)c)->image;unsigned char got[64]{};
 {static constexpr const auto& expected = ::compat_pins::tokens.k891;if(!nativeWindowContextRead(b+0x46ab060,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1319;if(!nativeWindowContextRead(b+0x46ab190,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1320;if(!nativeWindowContextRead(b+0x46ab3e0,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1321;if(!nativeWindowContextRead(b+0x46ab440,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1322;if(!nativeWindowContextRead(b+0x35a8a83,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1323;if(!nativeWindowContextRead(b+0x28f7c70,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1324;if(!nativeWindowContextRead(b+0x60f6f80,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1325;if(!nativeWindowContextRead(b+0x46aa964,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k1326;if(!nativeWindowContextRead(b+0x46aa9d4,got,sizeof(expected))|| compat_pins::compare(got,expected,sizeof(expected)))return false;}
 return true;}
static bool role(void*c,void*p){repeat_action_native::State s{((State*)c)->image};return repeat_action_native::role(&s,p);}
static bool contains(void*c,void*p){using F=bool(*)(void*,const char*);return((F)(((State*)c)->image+0x46ab440))(p,"No Dialog");}
static bool add(void*c,void*p){repeat_action_native::State s{((State*)c)->image};return repeat_action_native::setInt(&s,p,"No Dialog",1);}
static int64_t value(void*c,void*p){repeat_action_native::State s{((State*)c)->image};return repeat_action_native::getInt(&s,p,"No Dialog");}
static bool remove(void*c,void*p){using F=bool(*)(void*,const char*);return((F)(((State*)c)->image+0x46ab3e0))(p,"No Dialog");}
static uint32_t release(void*c,void*p){repeat_action_native::State s{((State*)c)->image};return repeat_action_native::release(&s,p);}
static track_remove_action_tag::Api api(State&s){return{&s,profile,role,contains,add,value,remove,release};}
static void emit(FILE*f,const track_remove_action_tag::Result&r){fprintf(f,"{\"policy\":\"source_pinned_private_GAction_No_Dialog_integer1\",\"explicit_include_contents_only\":true,\"action_local_tag_requested\":%s,\"tag_absent_before\":%s,\"tag_integer1_verified_before_dispatch\":%s,\"tag_removed_before_private_action_release\":%s,\"private_action_release_called\":%s,\"global_warning_preference_changed\":false,\"dialog_button_action_sent\":false,\"ownerless_dialog_generalized\":false,\"error\":",r.required?"true":"false",r.absentBefore?"true":"false",r.verified?"true":"false",r.removed?"true":"false",r.released?"true":"false");jsonString(f,r.error);fputc('}',f);}
}
