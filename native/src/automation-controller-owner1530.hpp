#pragma once
#include <cstdint>
#include <cstring>
namespace controller_owner1530 {
constexpr uintptr_t accessOffset=0x4e0;
template<class Read>bool qualify(Read read,uintptr_t base,uintptr_t access,uintptr_t&complete){
 complete=0;if(!base||access<accessOffset)return false;uintptr_t vt=0,methods[4]={};if(!read(access,&vt,8)||!read(vt,methods,sizeof(methods)))return false;
 bool variant=false;
 if(vt==base+0x6175f50){variant=methods[0]==base+0x2c372a8&&methods[1]==base+0x2c330b0&&methods[2]==base+0x2c37500&&methods[3]==base+0x2c1f110;}
 if(vt==base+0x6260ce8){variant=methods[0]==base+0x34b25c0&&methods[1]==base+0x2c330b0&&methods[2]==base+0x2c37500&&methods[3]==base+0x2c1f110;}
 if(vt==base+0x6262840){variant=methods[0]==base+0x34b8668&&methods[1]==base+0x2c330b0&&methods[2]==base+0x2c37500&&methods[3]==base+0x2c1f110;}
 if(vt==base+0x62635e8){variant=methods[0]==base+0x34c28a8&&methods[1]==base+0x34c28b4&&methods[2]==base+0x34c28c0&&methods[3]==base+0x2c1f110;}
 if(!variant)return false;
 if(vt==base+0x6175f50){
 {static constexpr const auto& expected = ::compat_pins::tokens.k97;unsigned char got[sizeof(expected)]{};if(!read(methods[0],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[1],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[2],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 }
 if(vt==base+0x6260ce8){
 {static constexpr const auto& expected = ::compat_pins::tokens.k99;unsigned char got[sizeof(expected)]{};if(!read(methods[0],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[1],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[2],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 }
 if(vt==base+0x6262840){
 {static constexpr const auto& expected = ::compat_pins::tokens.k100;unsigned char got[sizeof(expected)]{};if(!read(methods[0],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[1],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k98;unsigned char got[sizeof(expected)]{};if(!read(methods[2],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 }
 if(vt==base+0x62635e8){
 {static constexpr const auto& expected = ::compat_pins::tokens.k101;unsigned char got[sizeof(expected)]{};if(!read(methods[0],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k102;unsigned char got[sizeof(expected)]{};if(!read(methods[1],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 {static constexpr const auto& expected = ::compat_pins::tokens.k103;unsigned char got[sizeof(expected)]{};if(!read(methods[2],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 }
 {static constexpr const auto& expected = ::compat_pins::tokens.k104;unsigned char got[sizeof(expected)]{};if(!read(methods[3],got,sizeof(got))|| compat_pins::compare(got,expected,sizeof(got)))return false;}
 complete=access-accessOffset;return true;
}
}
