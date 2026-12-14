#include "bridge-collection-ceiling.hpp"
#include <unordered_map>
#pragma once
#include "bridge-edit-ambient.hpp"
#include "targeted-instrument-mixer.inc"
#include "audio-track-mixer-profile.hpp"
#include "audio-track-mixer-join-core.hpp"
// Include after UnifiedTrackFresh: reuse retained Mixer service and fresh borrowed directory.
namespace audio_track_mixer_identity {
struct Row {uintptr_t primary=0,state=0,channel=0,canonical=0,mixer=0;unsigned matches=0;std::string kind;bool operator==(const Row&r)const{return primary==r.primary&&state==r.state&&channel==r.channel&&canonical==r.canonical&&mixer==r.mixer&&matches==r.matches&&kind==r.kind;}};
static bool audioOwner(const project_track_tree::Node& node, Row& out, const char*& error) {
 // QI retains the event primary. Its state and GetChannel return are borrowed,
 // anchored by the retained project/event; neither is adopted nor released.
 auto image=(uintptr_t)GetModuleHandleW(nullptr);
 unified_track_channel_config::Release primary{normalLeftPrimary((BridgeUnknown*)node.id,(const unsigned char*)image)};
 if(!primary.p||(uintptr_t)primary.p!=node.type.primary){error="formal_primary_and_named_track_identity_differ";return false;}out.primary=(uintptr_t)primary.p;
 uintptr_t vt=0,getter=0;
 if(!nativeWindowContextRead(out.primary+0x50,&out.state,8)||!out.state||!nativeWindowContextRead(out.state,&vt,8)||vt!=image+0x5fa2c80||!nativeWindowContextRead(vt+28*8,&getter,8)||getter!=image+0x31e5260){error="named_MAudioTrack_state_and_formal_channel_getter_required";return false;}
 out.channel=(uintptr_t)slot<BridgeUnknown*(*)(void*)>((void*)out.state,28)((void*)out.state);
 // Official IUnknown QI returns a retained canonical identity. Release exactly it.
 unified_track_channel_config::Release canonical{out.channel?pluginStandardIdentity((BridgeUnknown*)out.channel):nullptr};
 if(!canonical.p){error="owned_channel_unavailable";return false;}out.canonical=(uintptr_t)canonical.p;
 return true;
}
static bool captureRows(BridgeUnknown*project,UnifiedTrackFresh&mixer,uintptr_t ref,project_track_tree::Frame&tree,Row&out,const char*&error){
 tree=project_track_tree::captureTrackRows(project,false,true);const project_track_tree::Node*node=nullptr;
 for(auto&n:tree.nodes)if(n.id==ref){if(node){error="duplicate_project_track_identity";return false;}node=&n;}
 if(!tree.complete){error="fresh_verified_MAudioTrackEvent_required";return false;}if(!node){error="track_ref_not_in_project_track_tree";return false;}if(!node->track){error="track_ref_is_not_a_track";return false;}if(!node->type.verified||!node->type.type){error="track_type_unverified";return false;}if(strcmp(node->type.type->name,"MAudioTrackEvent")){error="track_is_not_an_Audio_track";return false;}
 if(!audioOwner(*node,out,error)||!mixer.mixerCurrent())return false;
 auto image=(uintptr_t)GetModuleHandleW(nullptr);
 const uintptr_t vt=image+0x5fa2c80;
 int count=slot<int(*)(void*)>(mixer.channelDirectory,10)(mixer.channelDirectory);if(count<0||count>bridge_ceiling::kMixerChannels){error="current_Mixer_directory_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT;return false;}
 std::vector<audio_track_mixer_join::Channel>rows;
 for(int i=0;i<count;++i){auto channel=slot<BridgeUnknown*(*)(void*,int)>(mixer.channelDirectory,11)(mixer.channelDirectory,i);if(!channel){error="current_Mixer_directory_child_unavailable";return false;}
  unified_track_channel_config::Release identity{pluginStandardIdentity(channel)};if(!identity.p){error="current_Mixer_canonical_identity_unavailable";return false;}
  std::string kind;auto text=slot<const char*(*)(void*)>(channel,3)(channel);bool terminated=false;
  for(size_t j=0;text&&j<64;++j){char c=0;if(!nativeWindowContextRead((uintptr_t)text+j,&c,1)){error="current_Mixer_kind_unreadable";return false;}if(!c){terminated=true;break;}kind.push_back(c);}
  if(!terminated){error="bounded_current_Mixer_kind_required";return false;}
  rows.push_back({(uintptr_t)identity.p,(uintptr_t)channel,kind});
 }
 auto joined=audio_track_mixer_join::join(out.canonical,rows);out.matches=joined.matches;out.mixer=joined.channel;out.kind=joined.kind;if(!joined.exact){error=joined.error;return false;}
 uintptr_t afterState=0,afterVT=0;if(!nativeWindowContextRead(out.primary+0x50,&afterState,8)||afterState!=out.state||!nativeWindowContextRead(out.state,&afterVT,8)||afterVT!=vt||!mixer.mixerCurrent()){error="track_state_or_Mixer_changed_during_join";return false;}
 return true;
}
// D84. One window per full tree+directory observation. No copied names,
// channel pointers or selection state are shared across observations or tracks.
static bool capture(BridgeUnknown*project,UnifiedTrackFresh&mixer,uintptr_t ref,project_track_tree::Frame&tree,Row&out,const char*&error){
 bool ok=false;
 auto read=[&]{NativeRegionCacheScope regions;ok=captureRows(project,mixer,ref,tree,out,error);};
 if(!nativeGuardedWindow(read,"audio_mixer_identity_read")){error="audio_identity_read_fault";return false;}
 return ok;
}
// Registry-only bridge: never derive an epoch/serial from an object address.
static bool registerVolumeHandle(UnifiedTrackFresh&mixer,const Row&row,unsigned&serial,const char*&error){
 serial=0;
 if(row.kind!="AudioChannel"||row.matches!=1||!row.mixer||!row.canonical||!mixer.mixerCurrent()){
  error="qualified_exact_Audio_Mixer_channel_required_for_handle";return false;
 }
 int h=handleFor((void*)row.mixer);
 if(h<0||!channelHandles[h].serial||(uintptr_t)channelHandles[h].identity!=row.canonical){
  error="audio_Mixer_channel_handle_registration_failed";return false;
 }
 serial=channelHandles[h].serial;
 // Re-resolve by serial, exactly as Volume's channel dispatcher does, including
 // unique current directory membership. A retained registry entry alone is insufficient.
 void*resolved=pluginResolveChannel(mixer.channelDirectory,serial);
 if((uintptr_t)resolved!=row.mixer||!mixer.mixerCurrent()){
  error="audio_Mixer_registered_handle_no_longer_current";serial=0;return false;
 }
 if(!controlEpoch)controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId();
 return controlEpoch!=0;
}
static void inspect(FILE*f,const char*arg){unsigned pid=0;unsigned long long root=0,ref=0;int used=0;char canonical[192]{};
 if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:track_ref=%llx%n",&pid,&root,&ref,&used)!=3||!used||arg[used]||!pid||!root||!ref||pid!=GetCurrentProcessId()){controlError(f,"fresh_audio_track_Mixer_identity_scope_required");return;}
 snprintf(canonical,sizeof(canonical),"expected_pid=%u:expected_root=%llx:track_ref=%llx",pid,root,ref);if(strcmp(arg,canonical)){controlError(f,"canonical_audio_track_Mixer_identity_scope_required");return;}
 // Dispatch only a fresh exact typed Instrument; preserve existing Audio path/Volume qualification.
 {unified_track_channel_config::Release probe{currentProjectOwned()};if(probe.p&&(uintptr_t)probe.p==root){project_track_tree::Frame typed;if(!targeted_instrument_mixer::captureIdentityTree(probe.p,typed)){controlError(f,"identity_tree_read_fault");return;}unsigned hits=0;for(auto&n:typed.nodes)if(n.id==ref&&n.track&&n.type.verified&&!strcmp(n.type.type->kind,"native_instrument_track_event"))++hits;if(typed.complete&&hits==1){targeted_instrument_mixer::inspect(f,pid,(uintptr_t)root,(uintptr_t)ref);return;}}}
 auto image=(uintptr_t)GetModuleHandleW(nullptr);if(!audio_track_mixer_profile::verified(image,nativeWindowContextRead)){controlError(f,"named_audio_track_to_channel_profile_changed");return;}
 NATIVE_ACTIVATION_RUNTIME runtime;auto start=runtime.snapshot();auto broker=runtime.brokerRoot();
 if(!start.available||start.activeRoot!=root||start.busy||start.blocked||!runtime.brokerAvailable()||broker!=root){controlError(f,"fresh_active_project_and_broker_required");return;}
 unified_track_channel_config::Release project{currentProjectOwned()};const char*error=nullptr;auto history=project.p?checkedProjectHistory(project.p,&error):nullptr;
 if(!project.p||(uintptr_t)project.p!=root||!history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))){controlError(f,"current_project_and_idle_history_required");return;}
 auto undo=bridge_edit::top<void*(*)(void*)>(history),redo=bridge_edit::redo<void*(*)(void*)>(history);UnifiedTrackFresh mixer;
 if(!mixer.acquireMixer()){controlError(f,"current_Mixer_directory_unavailable");return;}
 project_track_tree::Frame a,b;Row first,second;bool complete=capture(project.p,mixer,(uintptr_t)ref,a,first,error)&&capture(project.p,mixer,(uintptr_t)ref,b,second,error);
 auto end=runtime.snapshot();auto current=currentProjectOwned();bool sameProject=current==project.p;if(current)current->release();
 bool stable=complete&&sameProject&&runtime.brokerMatches(root)&&nativeActivationSameRegistry(start,end)&&checkedProjectHistory(project.p,&error)==history&&!bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))&&bridge_edit::top<void*(*)(void*)>(history)==undo&&bridge_edit::redo<void*(*)(void*)>(history)==redo&&project_track_tree::same(a,b)&&first==second&&mixer.mixerCurrent();
 if(!stable){controlError(f,error?error:"audio_track_Mixer_join_changed_no_role_claim");return;}
 unsigned serial=0;
 if(!registerVolumeHandle(mixer,second,serial,error)){controlError(f,error?error:"audio_Mixer_handle_unavailable");return;}
 // Registering a retained COM identity changes only bridge metadata. Recheck all
 // existing boundary guards before publishing a newly callable channel token.
 auto registeredEnd=runtime.snapshot();auto registeredProject=currentProjectOwned();bool sameRegisteredProject=registeredProject==project.p;if(registeredProject)registeredProject->release();
 if(!sameRegisteredProject||!runtime.brokerMatches(root)||!nativeActivationSameRegistry(start,registeredEnd)||checkedProjectHistory(project.p,&error)!=history||bridge_edit::historyBusy(slot<bool(*)(void*)>(history,14)(history))||bridge_edit::top<void*(*)(void*)>(history)!=undo||bridge_edit::redo<void*(*)(void*)>(history)!=redo||!mixer.mixerCurrent()){
  controlError(f,"audio_Mixer_handle_scope_changed_no_token");return;
 }
 fprintf(f,"\"channel_track_id\":\"%llx-%u\",\"channel_session_epoch\":\"%llx\",\"channel_serial\":%u,\"registered_channel_identity_ref\":\"%llx\",\"channel_handle_verified\":true,",controlEpoch,serial,controlEpoch,serial,(unsigned long long)second.canonical);
 fprintf(f,"\"ok\":true,\"read_only\":true,\"expected_pid\":%u,\"active_root\":\"%llx\",\"track_ref\":\"%llx\",\"track_primary_ref\":\"%llx\",\"track_state_ref\":\"%llx\",\"owned_channel_ref\":\"%llx\",\"channel_canonical_ref\":\"%llx\",\"Mixer_channel_ref\":\"%llx\",\"canonical_Mixer_match_count\":%u,\"two_track_channel_snapshots_stable\":true,\"formal_track_tree_unchanged\":true,\"same_project_and_history_verified\":true,\"channel_kind\":",pid,root,ref,(unsigned long long)second.primary,(unsigned long long)second.state,(unsigned long long)second.channel,(unsigned long long)second.canonical,(unsigned long long)second.mixer,second.matches);jsonString(f,second.kind.c_str());fprintf(f,",\"is_exact_Audio_track\":%s,\"join_is_native_identity\":true,\"name_join_used\":false,\"native_edit_calls\":0}",second.kind=="AudioChannel"?"true":"false");
}
}

// Report identities for this exact track frame. No project-tree rescan per channel.
static void writeOverviewMixerLinks(FILE* f, const project_track_tree::Frame& tree) try {
    using Lease = unified_track_channel_config::Release;
    const auto image = (uintptr_t)GetModuleHandleW(nullptr);
    UnifiedTrackFresh mixer;
    if (!tree.complete || !mixer.acquireMixer() || !mixer.mixerCurrent()) {
        fputs("null", f);
        return;
    }
    const int count = slot<int(*)(void*)>(mixer.channelDirectory, 10)(mixer.channelDirectory);
    if (count < 0 || count > bridge_ceiling::kMixerChannels) {
        fputs("null", f);
        return;
    }
    std::unordered_map<uintptr_t, BridgeUnknown*> byIdentity;
    for (int index = 0; index < count; ++index) {
        auto* channel = slot<BridgeUnknown*(*)(void*,int)>(mixer.channelDirectory, 11)(mixer.channelDirectory, index);
        Lease identity{channel ? pluginStandardIdentity(channel) : nullptr};
        if (!identity.p) {
            fputs("null", f);
            return;
        }
        auto [where, unique] = byIdentity.emplace((uintptr_t)identity.p, channel);
        if (!unique) where->second = nullptr;
    }
    const bool audioProfile = audio_track_mixer_profile::verified(image, nativeWindowContextRead);
    auto read = [](uintptr_t address, void* out, size_t bytes) {
        return nativeWindowContextRead(address, out, bytes);
    };
    std::vector<std::pair<uintptr_t, unsigned>> links;
    for (const auto& track : tree.nodes) {
        if (!track.track || !track.type.verified || !track.type.type) continue;
        uintptr_t owned = 0;
        const auto* concreteType = track.type.type->name;
        if (!strcmp(concreteType, "MAudioTrackEvent") && audioProfile) {
            audio_track_mixer_identity::Row row;
            const char* why = nullptr;
            if (audio_track_mixer_identity::audioOwner(track, row, why)) owned = row.canonical;
        } else if (!strcmp(concreteType, "MInstrumentTrackEvent")) {
            vst_instrument_routing::Instrument receiver;
            std::string why;
            if (vst_instrument_routing::receiver(read, image, track.id, track.type.primary, receiver, why)) {
                Lease identity{pluginStandardIdentity((BridgeUnknown*)receiver.channel)};
                owned = (uintptr_t)identity.p;
            }
        }
        const auto path = byIdentity.find(owned);
        if (path == byIdentity.end() || !path->second) continue;
        const int handle = handleFor(path->second);
        if (handle < 0 || (uintptr_t)channelHandles[handle].identity != owned || !channelHandles[handle].serial) continue;
        links.emplace_back(track.id, channelHandles[handle].serial);
    }
    if (!mixer.mixerCurrent()) {
        fputs("null", f);
        return;
    }
    if (!controlEpoch) controlEpoch = (GetTickCount64() << 16) ^ GetCurrentProcessId();
    fputc('{', f);
    bool comma = false;
    for (const auto& [track, serial] : links) {
        fprintf(f, "%s\"%llx\":\"%llx-%u\"", comma ? "," : "", (unsigned long long)track, controlEpoch, serial);
        comma = true;
    }
    fputc('}', f);
} catch (const std::bad_alloc&) {
    fputs("null", f);
}
