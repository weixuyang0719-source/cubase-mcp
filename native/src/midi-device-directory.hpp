#pragma once

namespace midi_device_directory {
using namespace midi_track_routing_read;

template<class Read>
bool collection(Read& read, uintptr_t image, uintptr_t array, std::vector<uintptr_t>& rows) {
    uintptr_t vt=0, storage=0;
    int32_t count=0, capacity=0;
    if (!array || !pointer(read,array,0,vt) || vt!=image+0x6595b28 ||
        !field(read,array,0x10,&capacity,4) || !field(read,array,0x1c,&count,4) ||
        count<0 || capacity<count || count>65536 || !pointer(read,array,0x20,storage) ||
        (count && !storage)) return false;
    rows.clear();
    rows.reserve(count);
    for (int i=0;i<count;++i) {
        uintptr_t child=0;
        if (!pointer(read,storage,size_t(i)*8,child) || !child) return false;
        rows.push_back(child);
    }
    return true;
}

template<class Read>
bool children(Read& read, uintptr_t image, uintptr_t owner, std::vector<uintptr_t>& rows) {
    uintptr_t array=0;
    if (!pointer(read,owner,0x38,array)) return false;
    if (!array) { rows.clear(); return true; }
    if (!collection(read,image,array,rows)) return false;
    for (auto child:rows) {
        uintptr_t parent=0;
        if (!pointer(read,child,0x30,parent) || parent!=owner) return false;
    }
    return true;
}

template<class Read>
bool outputs(Read& read, uintptr_t image, uintptr_t owner, std::vector<Port>& ports) {
    std::vector<uintptr_t> refs;
    if (!collection(read,image,owner+0x298,refs)) return false;
    for(auto ref:refs) {
        auto out=port(read,image,ref);
        if (!out.complete || out.self.owner!=owner) return false;
        ports.push_back(std::move(out));
    }
    return true;
}
}
