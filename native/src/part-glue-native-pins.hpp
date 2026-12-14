#pragma once
// Exact installed 15.0.6.139 PE; source evidence in native-ABI-evidence.json.
static bool partGlueNativeProfile(const unsigned char*h){
 struct Pin{uintptr_t rva;size_t size;unsigned long long hash;};const Pin pins[]={
{0x3840d7f,0x4e,0x26e8fbe078a539aeULL},
{0x38a4ba0,0x359,0xe8a13717095b7324ULL},
{0x38a5260,0x6d4,0x37bebc3b8496257bULL},
{0x31803b0,0x40,0x5d057a0dc55eca82ULL},
{0x3180400,0x7d,0x18d4754e7621ec40ULL},
{0x3180580,0xd2,0xc044dd442785c98bULL},
{0x3183050,0x50,0x273934731b68fcbcULL},
{0x3435340,0x60,0x9b9cc5e6326df01aULL},
{0x34353a0,0x60,0x8ab95f228825b10eULL},
{0x374a4d0,0x50,0x24dfdcf297621ed2ULL},
{0x3891a30,0x2a,0x9ce4ed32d8a61d36ULL},
};for(auto&p:pins){if(!readableNative(h+p.rva,p.size))return false;unsigned long long v=14695981039346656037ULL;for(size_t i=0;i<p.size;++i){v^=h[p.rva+i];v*=1099511628211ULL;}if(v!=p.hash)return false;}return true;}
