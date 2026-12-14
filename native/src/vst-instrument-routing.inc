#include <unordered_set>
#include <string>
#include "bridge-edit-ambient.hpp"
#include "vst-instrument-routing-core.hpp"
#include "vst-routing-pending-core.hpp"
namespace vst_instrument_routing {
static bool binary(uintptr_t image){
{static constexpr const auto& b = ::compat_pins::tokens.k1386;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x26106e0,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k93;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x31e5260,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1387;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x2618732,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1385;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x1f913f0,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1388;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x1d704de,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k741;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x1d4ee00,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1389;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x2c09653,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1390;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x2bc6b8b,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1391;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x2c12c7f,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1392;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x3342ff5,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
{static constexpr const auto& b = ::compat_pins::tokens.k1393;unsigned char v[sizeof(b)]{};if(!nativeWindowContextRead(image+0x334309f,v,sizeof(v))|| compat_pins::compare(b,v,sizeof(b)))return false;}
return midi_track_routing_read::binary(image)&&midi_output_routing::providerBinary(image);}

struct Saved{ReceiptOwnerReport pending;std::vector<PendingLoadIdentity>loads;unsigned pid=0;uintptr_t root=0,track=0,primary=0;void*history=nullptr,*undo=nullptr,*redo=nullptr;ULONGLONG at=0;Catalog catalog;project_track_tree::Frame tree;};
static std::map<uint64_t,Saved>snapshots;static uint64_t serial=0;
static bool sameProtected(const Saved&a,const Saved&b){return sameReceiptOwnerCapture(a.pending,b.pending)&&a.loads==b.loads&&a.pid==b.pid&&a.root==b.root&&a.track==b.track&&a.primary==b.primary&&a.history==b.history&&a.undo==b.undo&&a.redo==b.redo&&project_track_tree::same(a.tree,b.tree)&&sameIdentity(a.catalog,b.catalog);}
static bool captureSaved(unsigned pid,uintptr_t root,uintptr_t track,const std::vector<uintptr_t>&MMEhints,Saved&out,const char*&error){
 auto*p=currentProjectOwned();if(!p||(uintptr_t)p!=root){if(p)p->release();error="expected_active_root_mismatch";return false;}NativeProjectActivationRuntime pendingRuntime;project_activation_candidate::Snapshot pendingRegistry;
 collectBoundReceiptOwners(pendingRuntime,out.pending,pendingRegistry);
 if(!out.pending.captureStable||!pendingRegistry.available||pendingRegistry.activeRoot!=root){p->release();error="stable_pending_inventory_and_active_registry_required";return false;}
 for(auto&r:instrumentLoadReceipts)if(r.live){PendingLoadIdentity i;i.number=r.number;i.epoch=r.epoch;i.project=(uintptr_t)r.project;i.channel=(uintptr_t)r.channel;static_assert(sizeof(r.cid.bytes)==16,"UID bytes");i.cidVtable=(uintptr_t)r.cid.vtable;memcpy(i.cid,r.cid.bytes,16);i.emptyDisplayExact=r.emptyDisplayExact;memcpy(i.emptyDisplay,r.emptyDisplay,128);out.loads.push_back(i);}
 out.pid=pid;out.root=root;out.track=track;out.at=GetTickCount64();using Entry=void*(*)(void*);using Busy=bool(*)(void*);out.history=checkedProjectHistory(p,&error);if(!out.history||bridge_edit::historyBusy(slot<Busy>(out.history,14)(out.history))){p->release();error="history_unavailable_or_busy";return false;}out.undo=bridge_edit::top<Entry>(out.history);out.redo=bridge_edit::redo<Entry>(out.history);out.tree=project_track_tree::capture(p,true);for(auto&n:out.tree.nodes)if(n.id==track&&n.track&&n.type.verified&&!strcmp(n.type.type->kind,"native_midi_track_event"))out.primary=n.type.primary;if(!out.tree.complete||!out.primary){p->release();error="fresh_formal_ordinary_MIDI_source_track_required";return false;}
 auto read=[](uintptr_t a,void*d,size_t n){return nativeWindowContextRead(a,d,n);};auto image=(uintptr_t)GetModuleHandleW(nullptr);auto&c=out.catalog;c.graph.route=midi_track_routing_read::capture(read,image,out.primary);if(!c.graph.route.complete){p->release();error="complete_current_source_input_output_graphs_required";return false;}c.MMEowners=MMEhints;
 for(auto&n:out.tree.nodes)if(n.track&&n.type.verified&&!strcmp(n.type.type->kind,"native_instrument_track_event")){Instrument i;if(!instrument(read,image,n.id,n.type.primary,i,c.error)){p->release();error="loaded_InstrumentTrack_formal_device_directory_unassessed";return false;}for(auto&prior:c.instruments)if(i.device&&i.device==prior.device){p->release();error="duplicate_loaded_instrument_device_role";return false;}for(auto&input:i.inputs)c.graph.destinations.push_back(input);c.instruments.push_back(i);}
 for(auto&peer:c.graph.route.output.connections){if(peer.vt==image+0x5ecd988){if(std::find(c.MMEowners.begin(),c.MMEowners.end(),peer.owner)==c.MMEowners.end())c.MMEowners.push_back(peer.owner);}else if(peer.vt!=image+0x616dd30){p->release();error="current_output_role_not_assessed_MME_or_VstMidiInput";return false;}}
 std::sort(c.MMEowners.begin(),c.MMEowners.end());if(c.MMEowners.size()>65536){p->release();error="MME_restore_owner_bound_exceeded";return false;}for(auto owner:c.MMEowners){uintptr_t vt=0;std::vector<Port>ports;if(!pointer(read,owner,0,vt)||vt!=image+0x5ecd108||!directory(read,image,owner,0x5ecd988,ports,c.error)){p->release();error="original_MME_restore_directory_unassessed";return false;}for(auto&port:ports)c.graph.destinations.push_back(port);}
 c.effectInputsKnown=insertEventInputs(read,image,c.effectInputs);
 if(c.effectInputsKnown)for(const auto& e:c.effectInputs)c.graph.destinations.push_back(e.port);
 else c.effectInputs.clear();
 if(c.graph.destinations.size()>65536){p->release();error="complete_catalog_bound_exceeded";return false;}{std::unordered_set<uintptr_t> ids; ids.reserve(c.graph.destinations.size());for(auto&d:c.graph.destinations)if(!ids.insert(d.self.id).second){p->release();error="duplicate_catalog_port_identity";return false;}}  /* build 39 (P5): O(n) */
 for(auto&peer:c.graph.route.output.connections){bool found=false;for(auto&dest:c.graph.destinations)found|=peer==dest.self;if(!found){p->release();error="current_MIDI_output_not_in_observed_destination_catalog";return false;}}
 // owner=0 denotes a heterogeneous graph catalog, never a fabricated native owner.
 c.graph.owner=0;c.graph.complete=true;c.complete=true;auto*q=currentProjectOwned();bool rootSame=q==p;if(q)q->release();bool history=checkedProjectHistory(p,&error)==out.history&&bridge_edit::top<Entry>(out.history)==out.undo&&bridge_edit::redo<Entry>(out.history)==out.redo&&!bridge_edit::historyBusy(slot<Busy>(out.history,14)(out.history));p->release();if(!rootSame||!history){error="root_or_history_changed_during_catalog";return false;}return true;
}
static uint64_t save(const Saved&s){auto now=GetTickCount64();for(auto it=snapshots.begin();it!=snapshots.end();)if(now-it->second.at>300000)it=snapshots.erase(it);else++it;while(snapshots.size()>=32)snapshots.erase(snapshots.begin());auto token=(uint64_t(GetCurrentProcessId())<<32)|(++serial&0xffffffff);snapshots[token]=s;return token;}
static void emit(FILE* f,const Saved& s,uint64_t token) {
    fputs("\"pending_inventory\":",f);
    emitReceiptOwnerReport(f,s.pending);
    fprintf(f,",\"pending_composition_qualified\":%s,\"pending_inventory_exact_CAS_required\":true,",
            pendingLoadsQualified(s.pending,s.root)?"true":"false");
    const auto image=(uintptr_t)GetModuleHandleW(nullptr);
    fprintf(f,"\"snapshot_token\":\"%llx\",\"snapshot_expires_after_ms\":300000,\"track_ref\":\"%llx\",\"current_output_routing\":",
            (unsigned long long)token,(unsigned long long)s.track);
    midi_track_routing_read::portJSON(f,image,s.catalog.graph.route.output);
    fputs(",\"destinations\":[",f);
    int count=0;
    for(const auto& i:s.catalog.instruments)for(size_t k=0;k<i.inputs.size();++k) {
        if(count++) fputc(',',f);
        fputs("{\"port\":",f);
        midi_track_routing_read::peerJSON(f,image,i.inputs[k].self);
        fprintf(f,",\"port_ref\":\"%llx\",\"instrument_track_ref\":\"%llx\",\"instrument_channel_ref\":\"%llx\","
                "\"loaded_device_ref\":\"%llx\",\"native_input_bus_index\":%d,\"native_input_channel_count\":%d,\"instrument_track_name\":",
                (unsigned long long)i.inputs[k].self.id,(unsigned long long)i.track,(unsigned long long)i.channel,
                (unsigned long long)i.device,i.busIndices[k],i.channelCounts[k]);
        const wchar_t* name=nullptr;
        for(const auto& n:s.tree.nodes)if(n.id==i.track&&n.nameKnown) name=n.name.c_str();
        emitRenameWideJson(f,name);
        fputs(",\"destination_kind\":\"loaded_project_InstrumentTrack_VstMidiInput\",\"CID_or_program_not_used_as_route_identity\":true}",f);
    }
    for(const auto& effect:s.catalog.effectInputs) {
        if(count++) fputc(',',f);
        fputs("{\"port\":",f);
        midi_track_routing_read::peerJSON(f,image,effect.port.self);
        fprintf(f,",\"port_ref\":\"%llx\",\"plugin_instance_ref\":\"%llx\",\"channel_device_ref\":\"%llx\","
                "\"insert_slot_index\":%u,\"native_input_bus_index\":%d,\"native_input_channel_count\":%d,"
                "\"destination_kind\":\"insert_effect_midi_input\"}",(unsigned long long)effect.port.self.id,
                (unsigned long long)effect.instance,(unsigned long long)effect.channel,effect.slot,effect.bus,effect.channels);
    }
    fprintf(f,"],\"catalog_complete\":true,\"project_instrument_track_catalog_complete\":true,"
            "\"insert_effect_catalog_qualified\":%s,\"observed_project_instrument_track_count\":%zu,"
            "\"catalog_source\":\"formal_Project_InstrumentTrack_and_Mixer_Insert_PDevice_inputs\","
            "\"catalog_scope\":\"project_instrument_tracks_and_qualified_insert_effects\","
            "\"all_loaded_rack_instruments_enumerated\":false,"
            "\"unmapped_rack_scope\":\"no_Project_InstrumentTrack_backed_rack_directory_proof_yet_not_empty_claim\","
            "\"original_MME_restore_owners\":[",
            s.catalog.effectInputsKnown?"true":"false",s.catalog.instruments.size());
    for(size_t k=0;k<s.catalog.MMEowners.size();++k)
        fprintf(f,"%s\"%llx\"",k?",":"",(unsigned long long)s.catalog.MMEowners[k]);
    fputs("],\"native_Undo_available\":false,\"atomic\":false,\"MIDI_channel_or_program_changed\":false,"
          "\"audio_return_routing_changed\":false,\"selection_changed\":false,\"MIDI_payload_observed\":false,"
          "\"snapshot_is_write_authorization\":false",f);
}
static void refuse(FILE*f,const char*e){midi_output_routing::refuse(f,e);}
static void operation(FILE*f,const char*arg){unsigned pid=0;unsigned long long root=0,track=0,token=0,anchor=0;char dest[160]{};int used=0;bool write=false;
 if(arg&&sscanf(arg,"expected_pid=%u:expected_root=%llx:track_ref=%llx:snapshot=%llx:destinations=%159[^:]%n",&pid,&root,&track,&token,dest,&used)==5&&used&&!arg[used])write=true;else{used=0;bool anchored=arg&&sscanf(arg,"expected_pid=%u:expected_root=%llx:track_ref=%llx:anchor=%llx%n",&pid,&root,&track,&anchor,&used)==4&&used&&!arg[used];if(!anchored){used=0;if(!arg||sscanf(arg,"expected_pid=%u:expected_root=%llx:track_ref=%llx%n",&pid,&root,&track,&used)!=3||!used||arg[used]){refuse(f,"explicit_PID_root_ordinary_track_canonical_request_required");return;}}}
 if(pid!=GetCurrentProcessId()||!root||!track){refuse(f,"fresh_PID_root_track_required");return;}auto image=(uintptr_t)GetModuleHandleW(nullptr);if(!binary(image)){refuse(f,"VST_MIDI_routing_source_profile_changed");return;}Saved before,a,b;std::vector<uintptr_t>MMEhints;const char*error=nullptr;if(write||anchor){auto it=snapshots.find(write?token:anchor);if(it==snapshots.end()||GetTickCount64()-it->second.at>300000){refuse(f,"snapshot_not_found_or_expired_unknown_not_never_executed");return;}before=it->second;if(before.pid!=pid||before.root!=root||before.track!=track){refuse(f,"snapshot_scope_mismatch");return;}MMEhints=before.catalog.MMEowners;}
 if(!captureSaved(pid,root,track,MMEhints,a,error)||!captureSaved(pid,root,track,MMEhints,b,error)||!sameProtected(a,b)||!same(a.catalog,b.catalog)){refuse(f,error?error:"two_complete_formal_instrument_catalogs_differ");return;}if(!write){fprintf(f,"\"build_id\":\"%s\",\"ok\":true,\"read_only\":true,\"two_full_snapshots_equal\":true,",MIXER_SCENE_BUILD_ID);emit(f,b,save(b));fputc('}',f);return;}
 if(!sameProtected(before,b)||!same(before.catalog,b.catalog)||!pendingLoadsQualified(b.pending,root)){refuse(f,"CAS_snapshot_or_pending_changed_zero_workers");return;}std::vector<uintptr_t>targets;if(strcmp(dest,"none")){const char*p=dest;while(*p){char*end=nullptr;auto id=_strtoui64(p,&end,16);if(!id||end==p||(*end&&*end!=',')){refuse(f,"canonical_destinations_required");return;}targets.push_back((uintptr_t)id);if(*end==','&&!end[1]){refuse(f,"trailing_destination_separator");return;}p=*end?end+1:end;}}
 auto read=[](uintptr_t p,void*d,size_t n){return nativeWindowContextRead(p,d,n);};uintptr_t clear=0,connect=0;if(!pointer(read,b.catalog.graph.route.output.self.vt,0x158,clear)||clear!=image+0x3332eb0||!pointer(read,b.catalog.graph.route.output.self.vt,0x148,connect)||connect!=image+0x3332de0){refuse(f,"existing_formal_clear_connect_worker_profile_unverified");return;}
 struct Ops{Saved&before;Saved after;const char*error=nullptr;uintptr_t clearFn,connectFn;bool preflight(){Saved q;return captureSaved(before.pid,before.root,before.track,before.catalog.MMEowners,q,error)&&sameProtected(before,q)&&same(before.catalog,q.catalog);}bool clear(uintptr_t p){return((bool(*)(void*))clearFn)((void*)p);}bool connect(uintptr_t p,uintptr_t d){return((bool(*)(void*,void*))connectFn)((void*)p,(void*)d);}midi_output_routing::Catalog capture(){Saved q,z;if(!captureSaved(before.pid,before.root,before.track,before.catalog.MMEowners,q,error)||!captureSaved(before.pid,before.root,before.track,before.catalog.MMEowners,z,error)||!sameProtected(q,z)||!same(q.catalog,z.catalog))return{};after=z;return z.catalog.graph;}bool protectedAfter(){return sameProtected(before,after);}}ops{b,b,nullptr,clear,connect};auto result=midi_output_routing::replace(ops,b.catalog.graph,targets);snapshots.erase(token);uint64_t afterToken=result.knownAfter&&sameProtected(b,ops.after)?save(ops.after):0;
 fprintf(f,"\"build_id\":\"%s\",\"ok\":%s,\"attempted\":%s,\"noop\":%s,\"effect_verified\":%s,\"clear_called\":%s,\"clear_result\":%s,\"connect_calls\":%u,\"complete_known_after\":%s,\"protected_tree_history_unchanged\":%s,\"automatic_retry\":false,\"after_snapshot\":",MIXER_SCENE_BUILD_ID,result.verified?"true":"false",result.attempted?"true":"false",result.verified&&!result.attempted?"true":"false",result.verified?"true":"false",result.clearCalled?"true":"false",result.clearOK?"true":"false",result.connectCalls,afterToken?"true":"false",sameProtected(b,ops.after)?"true":"false");if(afterToken){fputc('{',f);emit(f,ops.after,afterToken);fputc('}',f);}else fputs("null",f);fputs(",\"error\":",f);jsonString(f,result.error.empty()?nullptr:result.error.c_str());fputc('}',f);
}
}
