#pragma once
static bool partStretchContentProfile(const unsigned char*h){
struct Pin{uintptr_t rva;size_t size;unsigned long long hash;};const Pin pins[]={
{0x1b7a270,0x2273,0xc6fcea5ccd18e771ULL},
{0x3186e10,0x22,0x9b938c28ff66fcedULL},
{0x3183340,0x57,0x512cb1fa9523bbc7ULL},
{0x316c0c0,0x135,0x34ee9aa81ebede95ULL},
{0x316c2a0,0x15,0x6b66fead6dd41c68ULL},
{0x3183740,0x206,0x781504544a921030ULL},
{0x3172500,0x226,0x315359e657c599fcULL},
{0x3762820,0x124,0x6da3bd370ee138b5ULL},
{0x31803b0,0x64,0x46e91380566e53acULL},
{0x3180400,0x125,0xdf627c8aa39d1218ULL},
{0x3180580,0x210,0xfa2085327b475168ULL},
};for(auto&p:pins){if(!readableNative(h+p.rva,p.size))return false;unsigned long long v=14695981039346656037ULL;for(size_t i=0;i<p.size;++i){v^=h[p.rva+i];v*=1099511628211ULL;}if(v!=p.hash)return false;}return true;}