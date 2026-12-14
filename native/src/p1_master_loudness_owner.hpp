#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace p1_master_loudness_owner {

struct Owner { uintptr_t output=0, meterOwner=0, bigMeter=0; };
constexpr uintptr_t bigMeterSlotFromPrimary=0x17d0;
struct Diagnostics {
    const char* failedCheck=nullptr;
    int32_t mixSourceCount=-1;
};

template<class Read,class T> static bool get(Read& rd, uintptr_t address, T& value) {
    return address && rd(address,&value,sizeof value);
}

template<class Read> static bool method(Read& rd,uintptr_t table,size_t offset,uintptr_t expected) {
    uintptr_t fn=0;
    return get(rd,table+offset,fn) && fn==expected;
}

struct Pin { uintptr_t rva; const unsigned char (&data)[19]; size_t size; };
constexpr Pin ownerPins[]={
        {0x35b6155,::compat_pins::tokens.k817,10},
        {0x35b64f8,::compat_pins::tokens.k818,7},
        {0x35b650d,::compat_pins::tokens.k819,7},
        {0x35bb390,::compat_pins::tokens.k820,7},
        {0x35c7254,::compat_pins::tokens.k821,9},
        {0x35c805b,::compat_pins::tokens.k822,7},
        {0x1f91780,::compat_pins::tokens.k823,8},
        {0x19b73c0,::compat_pins::tokens.k824,4},
        {0x19af0a0,::compat_pins::tokens.k825,13},
        {0x1d59383,::compat_pins::tokens.k826,7},
        {0x455e690,::compat_pins::tokens.k827,19},
        {0x455e6b0,::compat_pins::tokens.k828,19},
        {0x36006ed,::compat_pins::tokens.k829,7},
        {0x36007ab,::compat_pins::tokens.k830,7},
        {0x3600199,::compat_pins::tokens.k831,7},
        {0x360025e,::compat_pins::tokens.k832,7},
};

// The stock positive-source branch wires the selected source's terminal "on"
// value to a registered Binding::AliasValue on the existing VSTVUChannel.
constexpr Pin sourcePins[]={
    {0x35c6e79,::compat_pins::tokens.k833,14},
    {0x35ff7a0,::compat_pins::tokens.k834,5},
    {0x35ff80b,::compat_pins::tokens.k835,12},
    {0x6299150,::compat_pins::tokens.k816,13},
    {0x3600597,::compat_pins::tokens.k836,16},
    {0x36005e6,::compat_pins::tokens.k837,7},
    {0x36006b3,::compat_pins::tokens.k838,17},
    {0x46cf9de,::compat_pins::tokens.k839,17},
    {0x45b6521,::compat_pins::tokens.k840,4},
    {0x4584d00,::compat_pins::tokens.k841,5},
    {0x356b543,::compat_pins::tokens.k842,11},
    {0x1d5bac6,::compat_pins::tokens.k843,6},
    {0x1d5b3d7,::compat_pins::tokens.k844,18},
    // Bit 5 selects a volume binding. Both paths reach the same "on" lookup.
    {0x1d50ea1,::compat_pins::tokens.k845,7},
    {0x1d50eae,::compat_pins::tokens.k846,8},
    {0x1d50ed7,::compat_pins::tokens.k847,7},
    {0x1d50f25,::compat_pins::tokens.k848,2},
    {0x1d50efb,::compat_pins::tokens.k849,7},
    {0x5f5fe4c,::compat_pins::tokens.k815,3},
    {0x1d57da0,::compat_pins::tokens.k850,12},
    {0x4559080,::compat_pins::tokens.k851,10}
};

template<class Read,size_t N> static bool profile(Read& rd,uintptr_t base,const Pin (&pins)[N]) {
    for(const auto& p:pins) {
        unsigned char got[19]{};
        if(!rd(base+p.rva,got,p.size) ||  compat_pins::compare(got,p.data,p.size))return false;
    }
    return true;
}

struct Collection { int32_t count=0; uintptr_t items=0; };

template<class Read> static bool collection(Read& rd, uintptr_t base, uintptr_t address,
                                            int32_t limit, Collection& out) {
    uintptr_t vt=0;
    return get(rd,address,vt) && vt==base+0x6595b28 &&
           method(rd,vt,0xd0,base+0x19b73c0) &&
           method(rd,vt,0x108,base+0x19af0a0) &&
           get(rd,address+0x1c,out.count) && out.count>=0 && out.count<=limit &&
           get(rd,address+0x20,out.items) && (!out.count||out.items);
}

struct Witness {
    Owner owner;
    uintptr_t mixer=0, mainBus=0, nativeMeterBus=0, folder=0,
              sends=0, outputItems=0, sendItems=0, terminal=0,
              sourceItems=0, proxyRecords=0, proxyRecordsEnd=0, proxyRecordsCapacity=0,
              proxyRecord=0, proxy=0, proxyTarget=0;
    int32_t outputCount=0,sendCount=0,mixSourceCount=0;
};

template<class Read> static const char* observeSingleSource(Read& rd,uintptr_t base,Witness& out) {
    if(!profile(rd,base,sourcePins))return "native_single_source_profile_mismatch";
    uintptr_t source=0;
    if(!get(rd,out.sourceItems,source) || source!=out.owner.output)
        return "mix_source_zero_is_not_exact_main";
    uintptr_t vt=0;
    uint32_t on=0;
    const uintptr_t terminalOn=out.terminal+0x2c0;
    if(!get(rd,out.folder+0x40,vt) || vt!=base+0x5f7b218 ||
       !method(rd,vt,0x20,base+0x1d5b320) || !method(rd,vt,0x30,base+0x1d5ba60) ||
       !get(rd,out.terminal+0x40,vt) || vt!=base+0x5f79498 ||
       !method(rd,vt,0x20,base+0x1d50e10) ||
       !get(rd,terminalOn,vt) || vt!=base+0x6596630 ||
       !method(rd,vt,0xe0,base+0x4559080) || !get(rd,terminalOn+0x20,on))
        return "main_terminal_on_binding_unqualified";
    if(!(on&0x100))return "main_terminal_on_binding_disabled";
    // Parameter record vector used by the native 0x46cf930 lookup. Enumerate
    // existing records only, bound the span and require exact key and ID.
    constexpr size_t recordSize=40, recordLimit=1024;
    constexpr int32_t proxyId=0x1020;
    constexpr char proxyName[]="inputProxy1";
    const auto controller=out.owner.meterOwner+0x1710;
    if(!get(rd,controller+0x28,out.proxyRecords) ||
       !get(rd,controller+0x30,out.proxyRecordsEnd) ||
       !get(rd,controller+0x38,out.proxyRecordsCapacity) ||
       !out.proxyRecords || out.proxyRecordsEnd<out.proxyRecords ||
       out.proxyRecordsCapacity<out.proxyRecordsEnd ||
       (out.proxyRecordsEnd-out.proxyRecords)%recordSize ||
       (out.proxyRecordsCapacity-out.proxyRecords)%recordSize ||
       (out.proxyRecordsEnd-out.proxyRecords)/recordSize>recordLimit)
        return "vu_proxy_record_catalog_unqualified";
    for(uintptr_t record=out.proxyRecords;record<out.proxyRecordsEnd;record+=recordSize) {
        uintptr_t parameter=0;
        int32_t id=0;
        if(!get(rd,record,parameter) || !parameter || !get(rd,parameter+0x24,id))
            return "vu_proxy_record_unreadable";
        if(id!=proxyId)continue;
        if(out.proxy)return "vu_input_proxy_one_not_unique";
        char name[sizeof proxyName]{};
        uintptr_t len=0,capacity=0;
        if(!get(rd,record+0x18,len) || len!=sizeof proxyName-1 ||
           !get(rd,record+0x20,capacity) || capacity<len)
            return "vu_input_proxy_one_type_or_key_unqualified";
        uintptr_t nameStorage=record+8;
        if(capacity>15 && (!get(rd,nameStorage,nameStorage) || !nameStorage))
            return "vu_input_proxy_one_type_or_key_unqualified";
        if(!rd(nameStorage,name,sizeof name) ||  compat_pins::compare(name,proxyName,sizeof name) ||
           !get(rd,parameter,vt) || vt!=base+0x659f9e0 ||
           !method(rd,vt,0x230,base+0x45b64f0) || !method(rd,vt,0x240,base+0x4584d00))
            return "vu_input_proxy_one_type_or_key_unqualified";
        out.proxyRecord=record;
        out.proxy=parameter;
    }
    if(!out.proxy)return "vu_input_proxy_one_unavailable";
    if(!get(rd,out.proxy+0x48,out.proxyTarget) || out.proxyTarget!=terminalOn)
        return "vu_input_proxy_one_not_bound_to_main_terminal";
    return nullptr;
}

template<class Read> static bool observe(Read& rd, uintptr_t base, Witness& out,Diagnostics& diagnostics) {
    diagnostics={};
    auto fail=[&](const char* check){diagnostics.failedCheck=check;return false;};
    uintptr_t vt=0;
    if(!get(rd,base+0x7780270,out.mixer) || !out.mixer ||
       !get(rd,out.mixer,vt) || vt!=base+0x628ec10)return fail("native_mixer_unqualified");
    if(!get(rd,out.mixer+0xa08,out.mainBus) || !out.mainBus)return fail("main_bus_absent");
    if(!get(rd,out.mixer+0xe58,out.owner.meterOwner) || !out.owner.meterOwner)
        return fail("vu_owner_absent");
    Collection outputs{}, mixSources{};
    if(!collection(rd,base,out.mixer+0xb08,512,outputs) || !outputs.count)
        return fail("mixer_outputs_unqualified");
    if(!collection(rd,base,out.mixer+0xb30,64,mixSources))
        return fail("mix_source_collection_unqualified");
    diagnostics.mixSourceCount=out.mixSourceCount=mixSources.count;
    if(mixSources.count)out.sourceItems=mixSources.items;
    if(mixSources.count>1)return fail("multiple_mix_sources");
    out.outputCount=outputs.count; out.outputItems=outputs.items;
    unsigned matches=0;
    for(int32_t i=0;i<outputs.count;++i) {
        uintptr_t item=0, primary=0, bus=0;
        if(!get(rd,outputs.items+size_t(i)*sizeof(uintptr_t),item)||!item||
           !get(rd,item,primary) ||
           !method(rd,primary,0x458,base+0x1f91780) ||
           !get(rd,item+0x1598,bus))return fail("output_bus_accessor_unqualified");
        // Any other family is ignored only when its exact, corroborated stock
        // bus accessor proves it cannot be the currently selected Main identity.
        if(bus!=out.mainBus)continue;
        // Do not accept VSTVUChannel here, despite the subclass also passing
        // the VSTOutputChannel name query in stock.
        uintptr_t access=0;
        if(primary!=base+0x62917a0 ||
           !get(rd,item+0x48,access) || access!=base+0x6291ce8 ||
           !method(rd,access,0x40,base+0x3319700) ||
           !method(rd,primary,0x458,base+0x1f91780))return fail("main_output_type_unqualified");
        out.owner.output=item;
        if(++matches!=1)return fail("main_output_not_unique");
    }
    if(matches!=1)return fail("main_output_not_found");
    if(out.owner.output==out.owner.meterOwner)
        return fail("main_output_not_distinct_from_vu_owner");
    uintptr_t nativeView=0, access=0;
    const auto meter=out.owner.meterOwner;
    if(!get(rd,meter,vt) || vt!=base+0x6298330 ||
       !method(rd,vt,0x458,base+0x1f91780) ||
       !get(rd,meter+0x40,nativeView) || nativeView!=base+0x6298820 ||
       !method(rd,nativeView,0x30,base+0x3600130) ||
       !get(rd,meter+0x48,access) || access!=base+0x6298878 ||
       !method(rd,access,0x40,base+0x3319700) ||
       !get(rd,meter+0x1598,out.nativeMeterBus) || !out.nativeMeterBus ||
       out.nativeMeterBus==out.mainBus)return fail("vu_owner_or_bus_unqualified");

    Collection slots{};
    if(!get(rd,out.owner.output+0x1628,out.folder)||!out.folder ||
       !get(rd,out.folder,vt)||vt!=base+0x5f7ae68 ||
       !method(rd,vt,0xf8,base+0x455e690)||!method(rd,vt,0x100,base+0x455e6b0)||
       !get(rd,out.folder+0x38,out.sends)||!out.sends ||
       !collection(rd,base,out.sends,512,slots)||!slots.count)return fail("main_outputs_folder_unqualified");
    out.sendCount=slots.count; out.sendItems=slots.items;
    // Both qualified stock routes write Main's terminal Outputs slot to the
    // dedicated VSTVUChannel's engine bus.
    uintptr_t destination=0;
    if(!get(rd,slots.items+size_t(slots.count-1)*sizeof(uintptr_t),out.terminal)||
       !out.terminal||!get(rd,out.terminal,vt)||vt!=base+0x5f79048)
        return fail("main_terminal_send_unqualified");
    if(!get(rd,out.terminal+0x2a8,destination)||destination!=out.nativeMeterBus)
        return fail("main_terminal_destination_is_not_vu_bus");
    if(out.mixSourceCount==1) {
        const char* check=observeSingleSource(rd,base,out);
        if(check)return fail(check);
    }
    // Existing raw primary pointer only; never invoke the name getter's lazy branch.
    // Fifth round: the pinned getter (0x3600130) runs with `this` = VSTVUChannel+0x40
    // (secondary interface), so its +0x1790 slot is primary+0x17d0. Live deploy-4 read of
    // primary+0x1790 returned 0x3f800000 (a float), never a meter pointer.
    if(!get(rd,meter+bigMeterSlotFromPrimary,out.owner.bigMeter))return fail("vu_big_meter_slot_unreadable");
    return true;
}

static bool same(const Witness& a, const Witness& b) {
    return a.owner.output==b.owner.output && a.owner.meterOwner==b.owner.meterOwner &&
           a.owner.bigMeter==b.owner.bigMeter && a.mixer==b.mixer && a.mainBus==b.mainBus &&
           a.nativeMeterBus==b.nativeMeterBus && a.folder==b.folder && a.sends==b.sends &&
           a.outputItems==b.outputItems && a.sendItems==b.sendItems && a.terminal==b.terminal &&
           a.outputCount==b.outputCount && a.sendCount==b.sendCount &&
           a.mixSourceCount==b.mixSourceCount && a.sourceItems==b.sourceItems &&
           a.proxyRecords==b.proxyRecords && a.proxyRecordsEnd==b.proxyRecordsEnd &&
           a.proxyRecordsCapacity==b.proxyRecordsCapacity && a.proxyRecord==b.proxyRecord &&
           a.proxy==b.proxy && a.proxyTarget==b.proxyTarget;
}

template<class Read> static bool read(Read& rd, uintptr_t image, uintptr_t expected_root, Owner& out,
                                      Diagnostics& diagnostics) {
    out={};
    diagnostics={};
    if(!image||!expected_root||!profile(rd,image,ownerPins)) {
        diagnostics.failedCheck="native_main_owner_profile_mismatch";
        return false;
    }
    // Caller holds the exact p1_meter_scope project, and validates it before and
    // after this double observation. This routine does not locate/open projects.
    Witness before{}, after{};
    if(!observe(rd,image,before,diagnostics)||!observe(rd,image,after,diagnostics))return false;
    if(!same(before,after)) {
        diagnostics.failedCheck="native_main_owner_witness_changed";
        return false;
    }
    out=after.owner;
    return true;
}

} // namespace p1_master_loudness_owner
