#pragma once
static bool noteExpressionEmptyStorageBinary(const unsigned char*h){if(!noteExpressionFixtureBinary(h)||!ne_detached_leaf_candidate::binary(const_cast<unsigned char*>(h)))return false;struct Pin{uintptr_t rva;size_t n;uint64_t hash;};static const Pin pins[]={
{0x31957a0,182,0xf8755bb79217ec6bULL},
{0x3186730,269,0xa57c422436a2d188ULL},
{0x318a810,369,0xe9f335231592ced4ULL},
{0x31952f0,220,0x7e13fae91292677eULL},
{0x3195470,384,0x425d9bad65106340ULL},
};unsigned char b[64];for(auto&p:pins){uint64_t got=1469598103934665603ULL;for(size_t off=0;off<p.n;){size_t n=p.n-off<64?p.n-off:64;if(!nativeWindowContextRead((uintptr_t)h+p.rva+off,b,n))return false;for(size_t i=0;i<n;++i)got=(got^b[i])*1099511628211ULL;off+=n;}if(got!=p.hash)return false;}return true;}
