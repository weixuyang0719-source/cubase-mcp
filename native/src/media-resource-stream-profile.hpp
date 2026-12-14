#pragma once
namespace media_resource_stream_profile {
struct Pin{uintptr_t rva;size_t n;uint64_t hash;};
static const Pin pins[]={
{0x18df800,173,0x210e23940d73d6fcULL},
{0x45c5780,104,0x834d40a6c96a4888ULL},
{0x45c10b0,1170,0xecdf1521b0e566f3ULL},
{0x4600d30,177,0x7b9f88de1bce3deaULL},
{0x4602b90,527,0x6771df3e4774851aULL},
{0x45ca7d0,135,0x9459bef46503053eULL},
{0x45ca0b0,16,0xdad0756cbc2a9aa1ULL},
{0x45ca8e0,16,0xdad0756cbc2a9aa1ULL},
};
template<class Read>bool verify(uintptr_t b,Read read){for(auto&p:pins){std::vector<unsigned char>v(p.n);if(!read(b+p.rva,v.data(),v.size()))return false;uint64_t h=14695981039346656037ULL;for(auto c:v){h^=c;h*=1099511628211ULL;}if(h!=p.hash)return false;}return true;}
}
