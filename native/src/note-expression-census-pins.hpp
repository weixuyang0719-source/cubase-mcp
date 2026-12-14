#pragma once
static bool noteExpressionCensusBinary(const unsigned char*h){unsigned char b[160]{};
static constexpr const auto& p0 = ::compat_pins::tokens.k537;
if(!nativeWindowContextRead((uintptr_t)h+0x1bb0e40,b,sizeof(p0))|| compat_pins::compare(b,p0,sizeof(p0)))return false;
static constexpr const auto& p1 = ::compat_pins::tokens.k575;
if(!nativeWindowContextRead((uintptr_t)h+0x31a9890,b,sizeof(p1))|| compat_pins::compare(b,p1,sizeof(p1)))return false;
static constexpr const auto& p2 = ::compat_pins::tokens.k576;
if(!nativeWindowContextRead((uintptr_t)h+0x31a6820,b,sizeof(p2))|| compat_pins::compare(b,p2,sizeof(p2)))return false;
static constexpr const auto& p3 = ::compat_pins::tokens.k577;
if(!nativeWindowContextRead((uintptr_t)h+0x1bb2540,b,sizeof(p3))|| compat_pins::compare(b,p3,sizeof(p3)))return false;
static constexpr const auto& p4 = ::compat_pins::tokens.k578;
if(!nativeWindowContextRead((uintptr_t)h+0x1bae8c0,b,sizeof(p4))|| compat_pins::compare(b,p4,sizeof(p4)))return false;
static constexpr const auto& p5 = ::compat_pins::tokens.k579;
if(!nativeWindowContextRead((uintptr_t)h+0x1bae970,b,sizeof(p5))|| compat_pins::compare(b,p5,sizeof(p5)))return false;
static constexpr const auto& p6 = ::compat_pins::tokens.k580;
if(!nativeWindowContextRead((uintptr_t)h+0x222d620,b,sizeof(p6))|| compat_pins::compare(b,p6,sizeof(p6)))return false;
static constexpr const auto& p7 = ::compat_pins::tokens.k581;
if(!nativeWindowContextRead((uintptr_t)h+0x222bd50,b,sizeof(p7))|| compat_pins::compare(b,p7,sizeof(p7)))return false;
static constexpr const auto& p8 = ::compat_pins::tokens.k582;
if(!nativeWindowContextRead((uintptr_t)h+0x222bdb0,b,sizeof(p8))|| compat_pins::compare(b,p8,sizeof(p8)))return false;
static constexpr const auto& p9 = ::compat_pins::tokens.k583;
if(!nativeWindowContextRead((uintptr_t)h+0x222bdd0,b,sizeof(p9))|| compat_pins::compare(b,p9,sizeof(p9)))return false;
static constexpr const auto& p10 = ::compat_pins::tokens.k584;
if(!nativeWindowContextRead((uintptr_t)h+0x315c770,b,sizeof(p10))|| compat_pins::compare(b,p10,sizeof(p10)))return false;
return true;}

// Independently traced official One Shot storage constructors and formal getters.
static bool noteExpressionAdditionalStorageBinary(const unsigned char*h){unsigned char b[160]{};
static constexpr const auto& n0 = ::compat_pins::tokens.k585;
if(!nativeWindowContextRead((uintptr_t)h+0x1bb8780,b,sizeof(n0))|| compat_pins::compare(b,n0,sizeof(n0)))return false;
static constexpr const auto& n1 = ::compat_pins::tokens.k586;
if(!nativeWindowContextRead((uintptr_t)h+0x1b6ebc0,b,sizeof(n1))|| compat_pins::compare(b,n1,sizeof(n1)))return false;
static constexpr const auto& n2 = ::compat_pins::tokens.k587;
if(!nativeWindowContextRead((uintptr_t)h+0x1b72be0,b,sizeof(n2))|| compat_pins::compare(b,n2,sizeof(n2)))return false;
static constexpr const auto& n3 = ::compat_pins::tokens.k588;
if(!nativeWindowContextRead((uintptr_t)h+0x1b72ca0,b,sizeof(n3))|| compat_pins::compare(b,n3,sizeof(n3)))return false;
static constexpr const auto& n4 = ::compat_pins::tokens.k589;
if(!nativeWindowContextRead((uintptr_t)h+0x1bbda70,b,sizeof(n4))|| compat_pins::compare(b,n4,sizeof(n4)))return false;
static constexpr const auto& n5 = ::compat_pins::tokens.k590;
if(!nativeWindowContextRead((uintptr_t)h+0x1b72ea0,b,sizeof(n5))|| compat_pins::compare(b,n5,sizeof(n5)))return false;
static constexpr const auto& n6 = ::compat_pins::tokens.k591;
if(!nativeWindowContextRead((uintptr_t)h+0x1b71e50,b,sizeof(n6))|| compat_pins::compare(b,n6,sizeof(n6)))return false;
static constexpr const auto& n7 = ::compat_pins::tokens.k592;
if(!nativeWindowContextRead((uintptr_t)h+0x31a5830,b,sizeof(n7))|| compat_pins::compare(b,n7,sizeof(n7)))return false;
return true;}

// Original intrusive NoteData iterator returns the existing generic subobject directly.
static bool noteExpressionStreamGenericIteratorBinary(const unsigned char*h){struct Pin{uintptr_t rva;size_t n;uint64_t hash;};static const Pin pins[]={
{0x31b9970,123,0x79129e483bf9f65aULL},
{0x31b9a80,100,0x297b598fb3c8047dULL},
{0x3167e20,39,0x2eeee0efa91abd13ULL},
{0x1b739b0,113,0x96868ef3dcf4be4cULL},
{0x1b73a0c,9,0x51d030ab7eefd67aULL},
{0x1b72818,9,0x9700304b4a1d8146ULL},
{0x1b73a38,9,0x9700304b4a1d8146ULL},
{0x1b73a18,9,0xdd248ad8c39dda06ULL},
};unsigned char b[128];for(auto&p:pins){if(p.n>sizeof(b)||!nativeWindowContextRead((uintptr_t)h+p.rva,b,p.n))return false;uint64_t got=1469598103934665603ULL;for(size_t i=0;i<p.n;++i)got=(got^b[i])*1099511628211ULL;if(got!=p.hash)return false;}return true;}
template<class Read>static bool noteExpressionStreamBorrowedRole(Read read,uintptr_t child,uintptr_t iterator,uintptr_t contents,uintptr_t h){
 auto q=[&](uintptr_t a,uintptr_t&v){return a&&a<=UINTPTR_MAX-8&&read(a,&v,8);};uintptr_t vt=0,mainVT=0,typedVT=0,owner=0,iteratorVT=0,iteratorOwner=0,v=0;
 if(child<0x20||!contents||!q(child,vt)||vt!=h+0x5f32fb0||!q(child-0x20,mainVT)||mainVT!=h+0x5f32bf8||!q(child+0x20,typedVT)||typedVT!=h+0x5f330b8||!q(child+0x18,owner)||owner!=contents||!q(iterator,iteratorVT)||iteratorVT!=h+0x61d7c78||!q(iterator+0x18,iteratorOwner)||iteratorOwner!=contents)return false;
 const uintptr_t methods[]={0x1b73a0c,0x1b72818,0x1b73a38};for(int i=0;i<3;++i)if(!q(vt+i*8,v)||v!=h+methods[i])return false;
 return q(mainVT,v)&&v==h+0x1b739b0&&q(typedVT,v)&&v==h+0x1b73a18&&q(iteratorVT+3*8,v)&&v==h+0x3167e20;
}
