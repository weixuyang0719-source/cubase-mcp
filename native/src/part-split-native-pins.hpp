#pragma once
// Exact installed 15.0.6.139 PE; source evidence in native-ABI-evidence.json.
static bool partSplitNativeProfile(const unsigned char*h){
 struct Pin{uintptr_t rva;size_t size;unsigned long long hash;};const Pin pins[]={
{0x38a5f30,0x158,0xe8dd6621f6871e34ULL},
{0x38afaa0,0xe5,0xc856306dc5819d79ULL},
{0x38b5d60,0x378,0x546f6f72d59fe28fULL},
{0x31803b0,0x50,0x8fc5de498434df02ULL},
{0x3180580,0xd2,0xc044dd442785c98bULL},
{0x319ae00,0x50,0xdd1ccda4a60da73bULL},
{0x1a7c0cf,0x65,0x37c857c9d3e86297ULL},
{0x1a7c15b,0x65,0xf3ca1c254990a555ULL},
{0x1a7b280,0x3b,0xbac0c14bc93a3ab9ULL},
{0x1a7b9b8,0x4,0x848df19c6aeb3412ULL},
{0x1a7b9c8,0x4,0x56e237795b59f594ULL},
{0x1a7b3da,0x27,0xf87afc69d9428515ULL},
{0x1a7b401,0x27,0x9781a58c57cf496bULL},
{0x5efea60,0x12,0x8c6a7b8751878df2ULL},
{0x3891a30,0x2a,0x9ce4ed32d8a61d36ULL},
{0x3841075,0x32,0x4bfda6f2de6145c5ULL},
};for(auto&p:pins){if(!readableNative(h+p.rva,p.size))return false;unsigned long long v=14695981039346656037ULL;for(size_t i=0;i<p.size;++i){v^=h[p.rva+i];v*=1099511628211ULL;}if(v!=p.hash)return false;}return true;}
