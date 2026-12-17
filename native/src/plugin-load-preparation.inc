#pragma once
namespace p0_background_plugin_load {
// Standalone requests only. Transaction steps and bookkeeping retain the
// original synchronous protocol. No pointer is retained by the new pass.
static bool stageCandidate(const char* op) noexcept {
    const auto starts=[op](const char* p){return !strncmp(op,p,strlen(p));};
    return starts("insert_plugin_suppress_editor_window:") || starts("load_instrument_suppress_editor_window:") ||
           starts("insert_plugin:expected_pid=") || starts("load_instrument:expected_pid=") ||
           starts("clear_scoped_plugin_slot:");
}
static bool stageBefore(unsigned long long id,const char* op,const char*& failure){
    const auto entered=volume_wal::now();
    if(!id || !op || strnlen(op,513)>512 || bridgeStopping || !liveBroker ||
       bridge_edit::txr().on || bridge_edit::itemDepth() || bridge_edit::fault().any ||
       bridge_transaction::taintRefuses(op) || owned())return false;
    std::string stripped;
    if(!bridge_transaction::retainSuffix(op,stripped))stripped=op;
    int limit=0;
    Request request;
    if(!takeWithParameters(stripped,limit) || !parse(stripped,request) ||
       (request.action!=Action::Load && request.action!=Action::Clear) ||
       request.scope.pid!=GetCurrentProcessId() || request.scope.epoch!=controlEpoch ||
       plugin_file_drop::disabledVisibleRoots())return false;
    const bool load=request.action==Action::Load;
    const auto image=uintptr_t(GetModuleHandleW(nullptr));
    auto read=[](uintptr_t address,void* dst,size_t count){return nativeWindowContextRead(address,dst,count);};
    const HWND host=hostMenuOwner();
    if(!host || GetWindowThreadProcessId(host,nullptr)!=GetCurrentThreadId() ||
       !p0_background_plugin_load_profile::binary(image,read) || !sameActiveProject(request) ||
       !pendingOnly(0))return false;
    if(!load){
        const auto inv=collectNativeEditInventory(NativeEditConflictDomain::MixerParameter);
        if(!inv.ownerVerified || inv.blockers.any() || inv.recoveries.count || inv.recoveries.overflow)return false;
    }
    volume_wal::Transport prior{};
    if(!mixerVolumeStamp(prior) || prior.recording)return false;
    NativePluginUID wanted{};
    if(!parsePluginCID(request.scope.cid,&wanted) || pluginUIDZero(wanted))return false;
    const auto foreground=GetForegroundWindow();
    unsigned char prefs[2]{};
    if(!read(image+0x75ee7f0,prefs,sizeof prefs))return false;

    // Same VST Mixer directory as the existing dispatcher. The service
    // and all snapshots are released on this thread before yielding.
    char row[2048]{};
    {
        using Lookup=Result(*)(void*,const unsigned char*,void**);
        BridgeUnknown* service=nullptr;
        if(slot<Lookup>(liveBroker,3)(liveBroker,mixerID,reinterpret_cast<void**>(&service))!=OK || !service)return false;
        Ref mixer(service);
        using Find=void*(*)(void*,const char*,int32_t);
        void* root=slot<Find>(mixer.get(),6)(mixer.get(),"VST Mixer",0);
        if(!root)return false;
        using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
        int32_t count=slot<Count>(root,10)(root);void* channels=nullptr;
        if(count>=0 && count<=512)for(int i=0;i<count;++i){
            void* c=slot<Child>(root,11)(root,i); if(!c)continue;
            const char* name=slot<Name>(c,3)(c);
            if(name && !strcmp(name,"Channels")){channels=c;break;}
        }
        if(!channels)return false;
        const char* error=nullptr;
        project_track_tree::TrackRoute route;
        Snapshot before;
        if(!capture(channels,request,before,error,route)){
            failure=error?error:"plugin_snapshot_unavailable";return false;
        }
        // Keep empty-slot no-op, wrong class, and editor refusals on the
        // standard path. None of these states authorizes a destructive act.
        if(load){
            if((request.requireEmpty && !before.empty) || !categoryAccepts(before,wanted))return false;
        }else if(before.empty || !before.device || !before.instance || !pluginUIDEqual(before.cid,wanted) ||
                 !before.editorKnown || before.editorOpen ||
                 // D151: a named instance that is not the one in the slot is refused on the standard path too.
                 (request.expectedInstance && uintptr_t(before.instance.get())!=uintptr_t(request.expectedInstance)))return false;
        if(!slotBeforeRow(row,id,request,load?id:0,load?"before_load":"before_clear",
                          load?wanted:before.cid,before,foreground,prefs)){
            failure="plugin_journal_record_unavailable";return false;
        }
    }
    if(bridgeStopping || foreground!=GetForegroundWindow()){
        failure="plugin_context_changed_during_journal_preparation";return false;
    }
    if(!volume_wal::writer.submitPlugin(id,op,row,prior,entered)){
        failure="plugin_journal_queue_unavailable";return false;
    }
    return true;
}
}
