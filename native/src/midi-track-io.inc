#include "midi-device-directory.hpp"

namespace midi_track_io {
using namespace midi_track_routing_read;

struct Frame {
    Snapshot route;
    std::vector<Port> inputs;
    int32_t channel=-2;
    bool operator==(const Frame& other) const {
        return route==other.route && inputs==other.inputs && channel==other.channel;
    }
};

static bool validChannel(int32_t channel) { return channel>=-1 && channel<=15; }

static bool channelWorkerPinned(uintptr_t image) {
    static constexpr const auto& start = ::compat_pins::tokens.k395;
    static constexpr const auto& change = ::compat_pins::tokens.k396;
    unsigned char a[sizeof(start)]{}, b[sizeof(change)]{};
    return nativeWindowContextRead(image+0x1bd6350,a,sizeof(a)) && ! compat_pins::compare(a,start,sizeof(a)) &&
        nativeWindowContextRead(image+0x1bd638b,b,sizeof(b)) && ! compat_pins::compare(b,change,sizeof(b));
}

static bool capture(BridgeUnknown* project, uintptr_t track, Frame& out) {
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    const auto tree=project_track_tree::captureOwners(project);
    uintptr_t primary=0;
    for (const auto& node:tree.nodes) {
        if (node.id==track && node.track && node.type.verified &&
                !strcmp(node.type.type->kind,"native_midi_track_event")) primary=node.type.primary;
    }
    if (!tree.complete || !primary) return false;
    auto read=[](uintptr_t address,void* dest,size_t length) { return nativeWindowContextRead(address,dest,length); };
    out.route=midi_track_routing_read::capture(read,image,primary);
    if (!out.route.complete || !field(read,out.route.data,0x43c,&out.channel,4) || !validChannel(out.channel)) return false;
    uintptr_t mixer=0, root=0, vt=0;
    if (!pointer(read,image,0x7780270,mixer) || !pointer(read,mixer,0,vt) || vt!=image+0x628ec10 ||
        !pointer(read,mixer,0x30,root) || !pointer(read,root,0,vt) || vt!=image+0x5ec9928) return false;
    std::vector<uintptr_t> devices;
    if (!midi_device_directory::children(read,image,root,devices)) return false;
    for (auto device:devices) {
        if (!pointer(read,device,0,vt)) return false;
        // The host's combined inputs, Windows MIDI device and Chord Pads source.
        if (vt!=image+0x5f6c0d8 && vt!=image+0x5ecd108 && vt!=image+0x606d140) continue;
        if (!midi_device_directory::outputs(read,image,device,out.inputs)) return false;
    }
    // Keep an externally connected source identifiable even when it is not in these device directories.
    for (const auto& connected:out.route.input.connections) {
        const auto it=std::find_if(out.inputs.begin(),out.inputs.end(),[&](const auto& item) {
            return item.self.id==connected.id;
        });
        if (it==out.inputs.end()) {
            auto extra=port(read,image,connected.id);
            if (!extra.complete || !(extra.self==connected)) return false;
            out.inputs.push_back(std::move(extra));
        }
    }
    auto* current=currentProjectOwned();
    const bool same=current==project;
    if (current) current->release();
    return same;
}

static void emit(FILE* f,const Frame& state) {
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    fputs("\"output_channel\":",f);
    if (state.channel==-1) fputs("\"any\"",f); else fprintf(f,"%d",state.channel+1);
    fputs(",\"MIDI_input_routing\":",f);
    portJSON(f,image,state.route.input);
    fputs(",\"MIDI_output_routing\":",f);
    portJSON(f,image,state.route.output);
    fputs(",\"available_input_ports\":[",f);
    for (size_t i=0;i<state.inputs.size();++i) {
        if(i) fputc(',',f);
        peerJSON(f,image,state.inputs[i].self);
    }
    fputc(']',f);
}

static void operation(FILE* f,const char* arg,bool write) {
    unsigned pid=0;
    unsigned long long root=0,track=0;
    int used=0;
    if (!arg || sscanf_s(arg,"expected_pid=%u:expected_root=%llx:track_ref=%llx%n",
            &pid,&root,&track,&used)!=3 || pid!=GetCurrentProcessId() || !root || !track ||
        (!write && arg[used])) {
        controlError(f,"fresh_PID_root_MIDI_track_required");
        return;
    }
    uintptr_t requestedInput=0;
    int32_t requestedChannel=-2;
    bool setInput=false;
    if (write) {
        char portText[24]{}, channelText[8]{};
        int tail=0;
        if (sscanf_s(arg+used,":input=%23[^:]:channel=%7[^:]%n",portText,unsigned(sizeof(portText)),
                channelText,unsigned(sizeof(channelText)),&tail)!=2 || !tail || arg[used+tail]) {
            controlError(f,"explicit_input_and_output_channel_required");
            return;
        }
        setInput=strcmp(portText,"keep")!=0;
        if (setInput && strcmp(portText,"none")) {
            char* end=nullptr;
            requestedInput=(uintptr_t)_strtoui64(portText,&end,16);
            if (!requestedInput || *end) { controlError(f,"invalid_MIDI_input_port"); return; }
        }
        if (!strcmp(channelText,"any")) requestedChannel=-1;
        else if (strcmp(channelText,"keep")) {
            char* end=nullptr;
            const long channel=strtol(channelText,&end,10);
            if (*end || channel<1 || channel>16) { controlError(f,"output_channel_must_be_1_to_16_or_any"); return; }
            requestedChannel=int32_t(channel-1);
        }
    }
    auto* project=currentProjectOwned();
    if (!project || (uintptr_t)project!=root) {
        if(project) project->release();
        controlError(f,"expected_active_project_mismatch");
        return;
    }
    struct ProjectRelease { BridgeUnknown* project; ~ProjectRelease(){ project->release(); } } owned{project};
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    Frame before, confirm;
    if (!binary(image) || !channelWorkerPinned(image) || !capture(project,track,before) ||
            !capture(project,track,confirm) || !(before==confirm)) {
        controlError(f,"MIDI_input_or_output_channel_snapshot_unavailable");
        return;
    }
    if (!write) {
        fprintf(f,"\"ok\":true,\"read_only\":true,\"track_ref\":\"%llx\",",track);
        emit(f,before);
        fputc('}',f);
        return;
    }
    auto findInput=[&](uintptr_t id) {
        return std::find_if(before.inputs.begin(),before.inputs.end(),[&](const auto& item) { return item.self.id==id; });
    };
    if (setInput && requestedInput && findInput(requestedInput)==before.inputs.end()) {
        controlError(f,"requested_input_port_not_in_current_MIDI_sources");
        return;
    }
    const std::vector<uintptr_t> wanted=requestedInput?std::vector<uintptr_t>{requestedInput}:std::vector<uintptr_t>{};
    const bool inputChange=setInput && midi_output_routing::ids(before.route.input)!=wanted;
    const bool channelChange=requestedChannel!=-2 && requestedChannel!=before.channel;
    uintptr_t clear=0, connect=0;
    auto read=[](uintptr_t address,void* dest,size_t length) { return nativeWindowContextRead(address,dest,length); };
    if (inputChange && (!pointer(read,before.route.input.self.vt,0x158,clear) || clear!=image+0x3332eb0 ||
            !pointer(read,before.route.input.self.vt,0x148,connect) || connect!=image+0x3332de0)) {
        controlError(f,"native_MIDI_input_workers_unqualified");
        return;
    }
    bool accepted=true;
    if (inputChange) {
        const auto input=(void*)before.route.input.self.id;
        accepted=((bool(*)(void*))clear)(input);
        if (accepted && requestedInput) accepted=((bool(*)(void*,void*))connect)(input,(void*)requestedInput);
    }
    if (accepted && channelChange) {
        accepted=((bool(*)(void*,int32_t))(image+0x1bd6350))((void*)before.route.data,requestedChannel);
    }
    Frame after, again;
    const bool known=capture(project,track,after) && capture(project,track,again) && after==again;
    const bool verified=accepted && known && after.route.primary==before.route.primary &&
        midi_output_routing::samePort(before.route.output,after.route.output) &&
        (!setInput || midi_output_routing::ids(after.route.input)==wanted) &&
        (requestedChannel==-2 || after.channel==requestedChannel);
    fprintf(f,"\"ok\":%s,\"effect_verified\":%s,\"attempted\":%s,\"noop\":%s,\"track_ref\":\"%llx\",",
        verified?"true":"false",verified?"true":"false",inputChange||channelChange?"true":"false",
        !inputChange&&!channelChange?"true":"false",track);
    if (known) emit(f,after);
    else fputs("\"output_channel\":null,\"MIDI_input_routing\":null,\"MIDI_output_routing\":null",f);
    if (!verified) fputs(",\"error\":\"MIDI_routing_write_not_verified_read_current_state_before_retrying\"",f);
    fputc('}',f);
}
}
