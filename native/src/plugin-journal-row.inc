#pragma once
// D150. Included inside p0_background_plugin_load. The only cross-tick
// state for a slot is an immutable journal row and scalar transport stamp.
// Below, addresses are comparison tokens only. They never become pointers.
static bool slotBeforeRow(char (&row)[2048],unsigned long long id,const Request& request,
                          unsigned long long receipt,const char* phase,const NativePluginUID& cid,
                          const Snapshot& state,HWND foreground,const unsigned char* prefs) {
    const auto& s=request.scope;
    char target[34]{},current[34]{},activation[200]{};
    instrumentLoadUidText(cid,target,sizeof target);
    instrumentLoadUidText(state.cid,current,sizeof current);
    if(state.activationKnown){
        const auto& a=state.activation;
        const int size=snprintf(activation,sizeof activation,
            ",\"activation\":{\"source_power\":%s,\"device_power\":%s,\"adapter_active\":%s,\"component_active\":%s}",
            jsonBool(a.sourceOn),jsonBool(a.deviceOn),jsonBool(a.adapterOn),jsonBool(a.componentActive));
        if(size<0 || size_t(size)>=sizeof activation)return false;
    }
    const int n=snprintf(row,sizeof row,
        "{\"request\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"pid\":%u,\"root\":\"%llx\","
        "\"track_id\":\"%llx-%u\",\"section\":\"%s\",\"slot\":%d,\"track_ref\":\"%llx\",\"cid\":\"%s\",\"state\":"
        "{\"empty\":%s,\"class_id\":\"%s\",\"raw\":%.9g,\"device\":\"%llx\",\"instance\":\"%llx\",\"editor_open\":%s,"
        "\"slot_power_on\":%s,\"processor_active\":%s%s},\"prepared\":true,"
        "\"project_identity\":\"%llx\",\"channel_identity\":\"%llx\",\"channel\":\"%llx\","
        "\"parameter\":\"%llx\",\"owner\":\"%llx\",\"category\":%d,\"foreground\":\"%llx\",\"preferences\":[%u,%u]}\n",
        id,receipt,phase,s.pid,s.root,s.epoch,s.serial,section(request.kind),s.index,request.trackRef,target,
        jsonBool(state.empty),current,double(state.raw),static_cast<unsigned long long>(state.device),
        static_cast<unsigned long long>(uintptr_t(state.instance.get())),state.editorKnown?jsonBool(state.editorOpen):"null",
        state.powerKnown?jsonBool(state.powerOn):"null",state.activationKnown?jsonBool(state.processorActive()):"null",activation,
        static_cast<unsigned long long>(uintptr_t(state.project.get())),static_cast<unsigned long long>(uintptr_t(state.channelIdentity.get())),
        static_cast<unsigned long long>(uintptr_t(state.channel)),static_cast<unsigned long long>(uintptr_t(state.parameter.get())),
        static_cast<unsigned long long>(state.slotOwner),int(state.category),static_cast<unsigned long long>(uintptr_t(foreground)),
        unsigned(prefs[0]),unsigned(prefs[1]));
    return n>0 && size_t(n)<sizeof row;
}
static bool takePrepared(unsigned long long id,const Request& request,unsigned long long receipt,
                         const char* phase,const NativePluginUID& cid,const Snapshot& state,HWND foreground,
                         const unsigned char* prefs) {
    native_phases::next("journal_handoff");
    char row[2048]{};
    volume_wal::Transport fresh{};
    return !bridgeStopping && mixerVolumeStamp(fresh) && !fresh.recording &&
           slotBeforeRow(row,id,request,receipt,phase,cid,state,foreground,prefs) &&
           volume_wal::writer.takePlugin(id,row,fresh);
}
