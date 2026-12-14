#pragma once
#include <cstdint>
#include <cstring>
namespace automation1530 {
constexpr uintptr_t controllerGetter=0x2c1f110;
constexpr uintptr_t unitRoot=0x2c254f0;
constexpr uintptr_t flatParameter=0x2c5e7c0;
constexpr uintptr_t nativeKeyLookup=0x2c5e6c0;
constexpr uintptr_t pointPrimary=0x6002838;
constexpr uintptr_t pointGeneric=0x6002bd8;
constexpr uintptr_t pointShape=0x6002ce0;
constexpr uintptr_t pointFloat=0x6002d38;
constexpr uintptr_t pointGet=0x222bdb0;
constexpr uintptr_t pointSet=0x222c4c0;
constexpr uintptr_t pointTime=0x31a8e30;
constexpr uintptr_t aggregateAdd=0x31839b0;
constexpr uintptr_t aggregateRemove=0x3183bf0;
constexpr uintptr_t ownerCollectionGetter=0x31ee4b0;
constexpr uintptr_t ownerGetter=0x31ee4d0;
constexpr uintptr_t collectionLookup=0x2257760;
constexpr uintptr_t ownerIdentifier=0x33197e0;
constexpr uintptr_t ownerCount=0x33154b0;
constexpr uintptr_t ownerKey=0x3563fa0;
constexpr uintptr_t formalSymbolWrapper=0x3315b40;
constexpr uintptr_t formalSymbolDispatch=0x3575e20;
constexpr uintptr_t codecMin=0x1aa9f20;
constexpr uintptr_t codecMax=0x1aa9f10;
constexpr uintptr_t codecNormalized=0x4583980;
constexpr uintptr_t codecNative=0x4583210;
constexpr uintptr_t codecSetter=0x45839b0;
constexpr uintptr_t descriptorPrimary=0x60092f8;
constexpr uintptr_t descriptorView=0x6009430;
constexpr uintptr_t descriptorKey=0x227f740;
template<class Read>bool binary(Read read,uintptr_t base){
{static constexpr const auto& bytes = ::compat_pins::tokens.k104;unsigned char got[sizeof(bytes)]{};if(!read(base+0x2c1f110,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k113;unsigned char got[sizeof(bytes)]{};if(!read(base+0x2c254f0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k114;unsigned char got[sizeof(bytes)]{};if(!read(base+0x2c5e7c0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k115;unsigned char got[sizeof(bytes)]{};if(!read(base+0x33197e0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k116;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31ee4b0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k117;unsigned char got[sizeof(bytes)]{};if(!read(base+0x31ee4d0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k118;unsigned char got[sizeof(bytes)]{};if(!read(base+0x2257760,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k119;unsigned char got[sizeof(bytes)]{};if(!read(base+0x22757f0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k120;unsigned char got[sizeof(bytes)]{};if(!read(base+0x227f740,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k121;unsigned char got[sizeof(bytes)]{};if(!read(base+0x33154b0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k122;unsigned char got[sizeof(bytes)]{};if(!read(base+0x3563fa0,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k123;unsigned char got[sizeof(bytes)]{};if(!read(base+0x3315b40,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k124;unsigned char got[sizeof(bytes)]{};if(!read(base+0x222d620,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
{static constexpr const auto& bytes = ::compat_pins::tokens.k125;unsigned char got[sizeof(bytes)]{};if(!read(base+0x222d860,got,sizeof(got))|| compat_pins::compare(got,bytes,sizeof(bytes)))return false;}
return true;}
}
