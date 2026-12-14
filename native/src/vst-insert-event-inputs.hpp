#pragma once
#include "midi-device-directory.hpp"

namespace vst_instrument_routing {
using namespace midi_track_routing_read;
struct InsertEventInput {
    Port port;
    uintptr_t channel=0, instance=0;
    unsigned slot=0;
    int32_t bus=0, channels=0;
    bool operator==(const InsertEventInput& z) const {
        return port==z.port && channel==z.channel && instance==z.instance && slot==z.slot &&
            bus==z.bus && channels==z.channels;
    }
};

template<class Read>
bool insertEventInputs(Read& read,uintptr_t image,std::vector<InsertEventInput>& out) {
    uintptr_t mixer=0, vt=0;
    if (!pointer(read,image,0x7780270,mixer) || !pointer(read,mixer,0,vt) || vt!=image+0x628ec10) return false;
    std::vector<uintptr_t> groups,channels,sections,slots,plugins;
    if (!midi_device_directory::children(read,image,mixer,groups)) return false;
    for (auto group:groups) {
        if (!pointer(read,group,0,vt)) return false;
        if (vt!=image+0x628f8d0) continue;
        if (!midi_device_directory::children(read,image,group,channels)) return false;
        for (auto channel:channels) {
            if (!midi_device_directory::children(read,image,channel,sections)) return false;
            for (auto section:sections) {
                if (!pointer(read,section,0,vt)) return false;
                if (vt!=image+0x5f7ae68) continue;
                if (!midi_device_directory::children(read,image,section,slots)) return false;
                for (size_t index=0;index<slots.size();++index) {
                    if (!pointer(read,slots[index],0,vt)) return false;
                    if (vt!=image+0x5f77f80) continue;
                    if (!midi_device_directory::children(read,image,slots[index],plugins)) return false;
                    for (auto device:plugins) {
                        if (!pointer(read,device,0,vt)) return false;
                        if (vt!=image+0x6175660) continue;
                        std::vector<uintptr_t> ports;
                        if (!midi_device_directory::collection(read,image,device+0x270,ports)) return false;
                        for (auto ref:ports) {
                            if (!pointer(read,ref,0,vt)) return false;
                            if (vt!=image+0x616dd30) continue;
                            InsertEventInput input;
                            input.port=port(read,image,ref);
                            input.channel=channel;
                            input.instance=device;
                            input.slot=unsigned(index);
                            if (!input.port.complete || input.port.self.owner!=device ||
                                !field(read,ref,0x1c8,&input.bus,4) || !field(read,ref,0x1cc,&input.channels,4))
                                return false;
                            out.push_back(std::move(input));
                        }
                    }
                }
            }
        }
    }
    return true;
}
}
