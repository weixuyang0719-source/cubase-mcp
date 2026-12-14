#pragma once
static bool noteExpressionFieldsBinary(const unsigned char*h){struct Pin{uintptr_t rva;size_t n;uint64_t hash;};static const Pin pins[]={
{0x31719f0,142,0x13faf904a31f5422ULL},
{0x3171b20,64,0x7543a3a01c262e24ULL},
{0x3171d10,64,0xfaf02c75a0d0d49fULL},
};unsigned char b[64];for(auto&p:pins){uint64_t got=1469598103934665603ULL;for(size_t off=0;off<p.n;){size_t n=p.n-off<64?p.n-off:64;if(!nativeWindowContextRead((uintptr_t)h+p.rva+off,b,n))return false;for(size_t i=0;i<n;++i)got=(got^b[i])*1099511628211ULL;off+=n;}if(got!=p.hash)return false;}return true;}
