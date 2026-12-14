// Deterministic fake Win32 mappings only. No real OpenFileMapping / MapView / shared objects.
#include <windows.h>
#include <cassert>
#include <cstdint>
#include <cwchar>
#include <cstdio>
#include <cstring>
#include <limits>
#include <type_traits>
#ifdef NDEBUG
#error This fixture requires assertions.
#endif
namespace sim {
static int opened, views, mode;
static int64_t counter;
static void (*duringPoll)() = nullptr;
static const void *control, *metadata;
static HANDLE open(DWORD access, BOOL inherit, LPCWSTR name) {
    assert(access==FILE_MAP_READ && !inherit);
    ++opened;
    if (opened==1) {
        assert(!std::wcscmp(name,L"Local\\CubaseListen-{01234567-89AB-CDEF-ABCD-0123456789EF}"));
    } else {
        assert(opened==2);
        assert(!std::wcscmp(name,L"Local\\CubaseListen-{01234567-89AB-CDEF-ABCD-0123456789EF}-39"));
    }
    return opened==mode ? nullptr : reinterpret_cast<HANDLE>(static_cast<uintptr_t>(opened));
}
static void* map(HANDLE h,DWORD access,DWORD high,DWORD low,SIZE_T size) {
    assert(access==FILE_MAP_READ && !high && !low);
    auto id=reinterpret_cast<uintptr_t>(h);
    if (id+2==static_cast<uintptr_t>(mode)) return nullptr;
    assert((id==1 && size==4096) || (id==2 && size==4096+104*65536));
    ++views;
    return const_cast<void*>(id==1?control:metadata);
}
static BOOL unmap(const void* ptr){assert(ptr==control || ptr==metadata);--views;assert(views>=0);return 1;}
static BOOL close(HANDLE){return 1;}
static BOOL freq(LARGE_INTEGER* l){l->QuadPart=1000000;return 1;}
static BOOL now(LARGE_INTEGER* l){
    l->QuadPart=counter;
    if (duringPoll) { auto fn=duringPoll; duringPoll=nullptr; fn(); }
    return 1;
}
static DWORD pid(){return 101;}
}
#define OpenFileMappingW sim::open
#define MapViewOfFile sim::map
#define UnmapViewOfFile sim::unmap
#define CloseHandle sim::close
#define QueryPerformanceFrequency sim::freq
#define QueryPerformanceCounter sim::now
#define GetCurrentProcessId sim::pid
#include "phrase_tap.hpp"
#undef OpenFileMappingW
#undef MapViewOfFile
#undef UnmapViewOfFile
#undef CloseHandle
#undef QueryPerformanceFrequency
#undef QueryPerformanceCounter
#undef GetCurrentProcessId

namespace d = phrase_tap::detail;
using phrase_tap::Reader;
using phrase_tap::Source;
using phrase_tap::Head;
struct Fixture {
    d::Header header;
    unsigned char pad[d::page-sizeof(d::Header)];
    d::Block blocks[d::slots];
};
static_assert(sizeof(Fixture)==d::metadata && offsetof(Fixture,blocks)==4096);
static Fixture data;
static d::Control ctl;
static d::Header& h=data.header;
static Source s;
static Head out;
static Reader r;
static uint32_t tests;
static uint64_t pos;
static constexpr uint32_t playing=2u | (1u<<17);
static void reset() {
    r.close();
    assert(sim::views==0 && !sim::duringPoll);
    sim::opened=0;sim::counter=2000000;sim::mode=0;
    sim::control=&ctl;sim::metadata=&data;
    ctl={};h={};pos=0;out={};
    s=Source{"{01234567-89AB-CDEF-ABCD-0123456789EF}",101,202,39,64,0,48000};
    ctl.host=s.host;ctl.owner=s.owner;ctl.generation=s.generation;ctl.rate=s.rate;ctl.label=s.label;
    ctl.request=ctl.ack=1;
    h.capacity=1536000;h.version=h.alive=1;
    ++tests;
}
static d::Block& add(int frames=256,uint32_t epoch=12) {
    auto& b=data.blocks[h.published%d::slots];
    b={};b.id=++h.published;b.offset=pos;b.project=static_cast<int64_t>(pos)-32;
    b.continuous=static_cast<int64_t>(pos)+512;b.stamp=1000000+static_cast<int64_t>(b.id);
    b.frames=frames;b.channels=2;b.flags=playing;b.epoch=epoch;
    pos+=static_cast<uint64_t>(frames);
    h.reserved=pos;h.status=1;h.label=s.label;
    return b;
}
static void arm(){assert(r.arm(s));assert(sim::views==2);}
static void refused() {assert(!r.arm(s));assert(sim::views==0);}
static void rejected(){
    assert(!r.poll(out));assert(out.serial==0 && out.frames==0);
    assert(sim::views==0);assert(!r.poll(out));
}
int main(){
    static_assert(!std::is_copy_constructible_v<Reader>);
    reset();arm();assert(r.poll(out)&&!out.serial&&!out.frames);
    h.status=2;assert(r.poll(out));h.status=1;assert(r.poll(out));
    add();add(127);assert(r.poll(out));assert(out.serial==2&&out.end==351&&r.first()==-32);
    assert(out.frames==127&&out.epoch==12&&std::abs(out.age-.999998)<1e-8);
    sim::counter+=500000;assert(r.poll(out)&&out.age>1.49);
    r.close();r.close();assert(sim::views==0);
    for(int i=1;i<=4;++i){reset();sim::mode=i;refused();}
    reset();s.uid[10]='/';refused();assert(!sim::opened);
    reset();s.uid[38]='x';refused();
    reset();s.host=500;refused();assert(!sim::opened);
    reset();s.rate=std::numeric_limits<double>::quiet_NaN();refused();
    reset();s.label=ctl.label=7;refused();
    reset();s.owner=0;refused();
    reset();s.generation=0;refused();
    reset();ctl.generation++;refused();
    reset();ctl.host++;refused();
    reset();ctl.owner++;refused();assert(sim::opened==1);
    reset();h.version=0;refused();
    reset();h.capacity++;refused();
    reset();h.alive=0;refused();
    reset();add();refused();
    reset();add();s.armed=1;h.status=2;arm();assert(r.poll(out)&&out.serial==1&&out.frames==0);
    add(128,14).project=5000;assert(r.poll(out)&&out.end==5128&&r.first()==5000);
    for(uint64_t st=3;st<=6;++st){reset();h.status=st;refused();}
    reset();arm();h.stops++;rejected();
    reset();arm();ctl.ack++;rejected();
    reset();arm();add();h.starts=2;rejected();
    reset();arm();add();assert(r.poll(out));h.starts++;rejected();
    reset();arm();add();h.label++;rejected();
    reset();arm();add();h.discontinuity++;rejected();
    reset();arm();add();ctl.rate++;rejected();
    reset();arm();add();ctl.label+=2;rejected();
    reset();arm();add();ctl.generation++;rejected();
    reset();arm();add();ctl.owner=0;rejected();
    reset();arm();add();ctl.host=0;rejected();
    reset();arm();add();h.alive=0;rejected();
    reset();arm();add();assert(r.poll(out));h.status=2;rejected();
    reset();arm();add();assert(r.poll(out));h.published=0;rejected();
    reset();arm();add();add().epoch++;add();rejected();
    reset();arm();add();add().project++;add();rejected();
    reset();arm();add();add().continuous++;add();rejected();
    reset();arm();add();add().offset++;add();rejected();
    reset();arm();add();add().channels=1;add();rejected();
    reset();arm();add();add().stamp=0;add();rejected();
    reset();arm();add();add().flags|=8;add();rejected();
    reset();arm();add();add().flags|=4;add();rejected();
    reset();arm();add();add().flags=0;add();rejected();
    reset();arm();add();add().id++;add();rejected();
    reset();arm();add();add().frames=0;add();rejected();
    reset();arm();add().channels=6;rejected();
    reset();arm();add().frames=1600000;rejected();
    reset();arm();add().project=INT64_MAX;rejected();
    reset();arm();add().continuous=INT64_MAX;rejected();
    reset();arm();add().stamp=sim::counter+1;rejected();
    reset();arm();add().flags=2;add().continuous+=32;assert(r.poll(out));
    reset();arm();add().channels=1;add().channels=1;assert(r.poll(out));
    reset();arm();add().flags|=0x80000000u;assert(r.poll(out));
    reset();h.status=2;arm();assert(r.poll(out)&&!r.firstPrefetch());
    add().flags|=0x80000000u;add();assert(r.poll(out)&&r.firstPrefetch()&&r.first()==-32);
    add();assert(r.poll(out)&&r.firstPrefetch());r.close();assert(!r.firstPrefetch());
    reset();arm();add();add().flags|=0x80000000u;
    assert(r.poll(out)&&!r.firstPrefetch()&&r.first()==-32);
    reset();add().flags|=0x80000000u;s.armed=1;h.status=2;arm();
    add(512,20);assert(r.poll(out)&&!r.firstPrefetch()&&r.first()==224);
    reset();arm();add().flags|=0x80000000u;add().project++;
    rejected();assert(!r.firstPrefetch());
    // Reconstruct D96 D/bars with 512-frame prefetch from the archived host run.
    // No sample content is needed. The first block is 1255 samples BEFORE locate.
    reset();s.rate=ctl.rate=44100;h.capacity=1411200;h.status=2;arm();
    for(int i=0;i<551;++i){
        auto& b=add(512,17);b.flags|=0x80000000u;b.project=3408410+512*i;
        if(!(i%3))assert(r.poll(out));
    }
    assert(r.poll(out)&&out.serial==551&&out.end==3690522&&r.firstPrefetch());
    assert(r.first()==3409665-1255&&out.end-3689700==822&&h.reserved==282112);
    reset();h.status=2;arm();
    for(int i=0;i<8;++i)assert(r.poll(out)&&out.serial==0&&!out.frames);
    h.starts=1;
    for(int i=0;i<4;++i)assert(r.poll(out)&&out.serial==0);
    for(int i=0;i<128;++i) {
        auto& b=add((i%3)?256:64);
        b.flags=playing|1536|10240|((i%2)?0x80000000u:0u);
        if (!(i%7))assert(r.poll(out));
    }
    assert(r.poll(out)&&out.serial==128&&out.end==static_cast<int64_t>(pos)-32);
    reset();h.status=2;arm();h.starts=1;h.stops=1;add();rejected();
    reset();h.status=2;arm();h.starts=1;add();assert(r.poll(out)&&out.serial==1);
    reset();h.reserved=256;refused();
    reset();arm();add();sim::duringPoll=[](){add();add();};
    assert(r.poll(out)&&out.serial==3&&out.end==736&&r.first()==-32);
    reset();arm();add();sim::duringPoll=[](){h.status=2;};rejected();
    reset();arm();add();sim::duringPoll=[](){ctl.owner=999;};rejected();
    reset();arm();add();sim::duringPoll=[](){h.alive=0;};rejected();
    reset();arm();add();sim::duringPoll=[](){add().epoch++;};rejected();
    reset();arm();add();sim::duringPoll=[](){add().project++;};rejected();
    reset();arm();add();sim::duringPoll=[](){h.published+=d::slots;};rejected();
    reset();arm();h.published=d::slots;rejected();
    reset();arm();for(int i=0;i<140000;i++){add(32);if((i%17)==0)assert(r.poll(out));}
    assert(r.poll(out)&&out.serial==140000&&out.end==4479968&&r.first()==-32);
    r.close();assert(sim::views==0);
    std::printf("%u fixture cases passed. 140000 callbacks across metadata rings. Fake Win32 calls only.\n",tests);
}
