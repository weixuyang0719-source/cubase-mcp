#pragma once
#include "p0_insert_move_profile.hpp"
#include "p0_insert_move_wire.hpp"
#include <cmath>
#include <new>

namespace p0_insert_move {
using namespace p0_insert_move_wire;
using p0_insert_slots::Ref;
namespace profile = p0_insert_move_profile;

struct ParameterValue {
    uint32_t id;
    double value;
    bool operator==(const ParameterValue& b)const{return id==b.id && value==b.value;}
};
struct Row {
    void* mixerNode=nullptr;
    uintptr_t slot=0,device=0;
    Ref slotIdentity,instance,controller,controllerIdentity;
    NativePluginUID cid{};
    p0_insert_power_profile::DeviceBinding power;
    bool anchored=false,bypass=false,effectiveOn=false,slotOn=false;
    std::vector<ParameterValue> parameters;
};
struct Snapshot {
    void* channel=nullptr;
    uintptr_t folder=0,image=0;
    Ref project,channelIdentity;
    std::array<Row,16> rows;
    Frame devices{},instances{};
};
struct Receipt {
    Request request;
    unsigned long long id=0;
    Snapshot before;
    Frame expectedAfter{},lastVerified{};
    bool inFlight=false,forwardVerified=false,unknown=false;
    unsigned compensationPlanned=0,compensationSubmitted=0,compensationVerified=0;
};
static constexpr const char* kind="insert_slot_move";
static std::unique_ptr<Receipt>& owned() { static auto* p=new std::unique_ptr<Receipt>;return *p; }
static unsigned long long pendingSerial() { return owned()?owned()->id:0; }
static BridgeUnknown* ownerIdentity() { return owned()?owned()->before.project.get():nullptr; }
static void cleanup() { owned().reset(); }
static const char* tf(bool b) {return b?"true":"false";}
static auto readHost=[](uintptr_t a,void* p,size_t n){return nativeWindowContextRead(a,p,n);};

static p0_insert_slots::Request bindingRequest(const Request& r,int i) {
    p0_insert_slots::Request e;
    e.pid=r.pid;e.root=r.root;e.epoch=r.epoch;e.serial=r.serial;e.index=i;return e;
}
static bool active(void* channels,const Request& req,const Snapshot* expected=nullptr) {
    if (!channels || bridgeThread!=GetCurrentThreadId() || !p0_insert_slots::active(bindingRequest(req,req.from))) return false;
    NativeProjectActivationRuntime runtime;
    if(!runtime.profile()) return false;
    const auto reg=runtime.snapshot();
    if(!reg.available || reg.busy || reg.blocked || reg.activeRoot!=req.root ||
       runtime.brokerRoot()!=req.root || !runtime.brokerAvailable()) return false;
    if(!expected) return true;
    return expected->project && expected->channel && expected->channelIdentity &&
           pluginSameProject(expected->project.get()) &&
           pluginResolveChannel(channels,req.serial)==expected->channel &&
           pluginResolveChannel(channels,0,expected->channelIdentity.get())==expected->channel;
}
static bool eligible(unsigned long long recovering=0) {
    const auto p=collectNativeEditPending(NativeEditConflictDomain::MixerParameter);
    if(p.overflow || !p0_insert_slots::notRecording()) return false;
    for(unsigned i=0;i<p.count;++i)
        if(!recovering || p.receiptIds[i]!=recovering || strcmp(p.names[i],kind))return false;
    return true;
}
static bool captureParameters(void* mixerNode, Row& out) {
    auto child=slot<BridgeUnknown*(*)(void*,int32_t)>(mixerNode,11)(mixerNode,0);
    Result query=-1,actual=-1;
    const char* source=nullptr;
    out.controller.reset(child?acquiredPluginController(child,&query,&actual,&source):nullptr);
    if(!out.controller)return false;
    out.controllerIdentity.reset(pluginStandardIdentity(out.controller.get()));
    if(!out.controllerIdentity)return false;
    void* ctl=out.controller.get();
    const auto count=slot<int32_t(*)(void*)>(ctl,8)(ctl);
    if(count<0 || count>65536)return false;
    out.parameters.reserve(count);
    for(int i=0;i<count;++i) {
        ControllerParameterInfo p{};
        if(slot<Result(*)(void*,int,ControllerParameterInfo*)>(ctl,9)(ctl,i,&p)!=OK)return false;
        const auto value=slot<double(*)(void*,uint32_t)>(ctl,14)(ctl,p.id);
        if(!std::isfinite(value) || value<0.0 || value>1.0)return false;
        out.parameters.push_back({p.id,value});
    }
    std::sort(out.parameters.begin(),out.parameters.end(),[](const auto& a,const auto& b){return a.id<b.id;});
    return std::adjacent_find(out.parameters.begin(),out.parameters.end(),
        [](const auto& a,const auto& b){return a.id==b.id;})==out.parameters.end() &&
        slot<int32_t(*)(void*)>(ctl,8)(ctl)==count;
}
static bool capture(void* channels,const Request& req,Snapshot& s,const char*& error) {
    error="insert_move_requires_exact_active_mixer_owner";
    if(!active(channels,req))return false;
    s.project.reset(pluginCurrentProjectIdentity());
    s.channel=pluginResolveChannel(channels,req.serial);
    s.channelIdentity.reset(pluginStandardIdentity(static_cast<BridgeUnknown*>(s.channel)));
    if(!active(channels,req,&s))return false;
    s.image=uintptr_t(GetModuleHandleW(nullptr));
    error="insert_move_cubase_15_0_30_287_profile_mismatch";
    if(!profile::binary(s.image,readHost) || !p0_insert_slot_profile::binary(s.image,readHost))return false;
    Ref selectors(pluginSelectionService());
    if(!selectors)return false;
    for(int i=0;i<16;++i) {
        auto& row=s.rows[i];
        row.mixerNode=insertSlotNode(s.channel,i);
        error="insert_move_slot_owner_or_ordinal_unverified";
        if(!p0_insert_slot_profile::owner(s.image,uintptr_t(row.mixerNode),row.slot,readHost) ||
           !profile::slotMethods(readHost,s.image,row.slot))return false;
        uint32_t ordinal=UINT32_MAX;
        if(!profile::fetch(readHost,row.slot+profile::slot_ordinal_offset,ordinal) || ordinal!=uint32_t(i))return false;
        void* rawSlot=reinterpret_cast<void*>(row.slot);
        auto folder=uintptr_t(slot<void*(*)(void*)>(rawSlot,0xf0/8)(rawSlot));
        if(!folder || (s.folder && folder!=s.folder))return false;
        if(i==0) {
            if(!profile::folderMethods(readHost,s.image,folder) ||
               slot<int32_t(*)(void*)>(reinterpret_cast<void*>(folder),0xf8/8)(reinterpret_cast<void*>(folder))!=16)
                return false;
            s.folder=folder;
        }
        auto f=reinterpret_cast<void*>(s.folder);
        if(uintptr_t(slot<void*(*)(void*,int32_t)>(f,0x100/8)(f,i))!=row.slot ||
           slot<bool(*)(void*)>(rawSlot,0x3f8/8)(rawSlot))return false;

        row.slotIdentity.reset(pluginStandardIdentity(static_cast<BridgeUnknown*>(row.mixerNode)));
        if(!row.slotIdentity)return false;
        row.device=uintptr_t(slot<void*(*)(void*)>(rawSlot,0x3a8/8)(rawSlot));
        using Category=bool(*)(void*);
        row.anchored=reinterpret_cast<Category>(s.image+profile::slot_category)(rawSlot);
        s.devices[i]=row.device;
        const int count=insertSlotChildren(s.channel,i);
        char key[64]{};sprintf_s(key,"inserts:slot%d:effectType",i+1);
        Ref select(parameter(s.channel,key));
        NativePluginUID uid{};
        if(!effectTypeParameterSupported(select.get()))return false;
        const Result selection=readPluginSelection(selectors.get(),select.get(),&uid);
        if(!row.device) {
            error="insert_move_empty_slot_disagrees_with_mixer_selector";
            if(count!=0 || selection!=1 || !pluginUIDZero(uid) || instrumentLoadRaw(select.get())!=0.0f)return false;
            continue;
        }
        error="insert_move_requires_vst3_device_controls_and_unique_instance";
        if(count!=1 || selection!=OK || pluginUIDZero(uid))return false;
        p0_insert_power::State power;
        const char* powerWhy=nullptr;
        if(!p0_insert_power::capture(channels,bindingRequest(req,i),power,powerWhy) ||
           power.effect.owner!=row.slot || power.effect.mixerSlot!=row.mixerNode ||
           power.device.device!=row.device || power.effect.slotIdentity!=row.slotIdentity ||
           !pluginUIDEqual(uid,power.effect.cid))return false;
        row.instance=std::move(power.effect.plugin);
        row.cid=uid;row.bypass=power.effect.bypass;row.effectiveOn=power.effect.power;row.slotOn=power.slotOn;
        row.power=power.device;
        s.instances[i]=uintptr_t(row.instance.get());
        if(!s.instances[i])return false;
        for(int j=0;j<i;++j)if(s.instances[j]==s.instances[i] || s.devices[j]==row.device)return false;
        error="insert_move_plugin_parameter_census_unavailable";
        if(!captureParameters(row.mixerNode,row))return false;
    }
    error="insert_move_mixer_owner_changed_during_readback";
    if(!active(channels,req,&s))return false;
    // Observe both APIs again after the foreign controller queries; do not use a stale
    // slot, device, mixer child or canonical reference if a plug-in re-entered the host.
    for(int i=0;i<16;++i) {
        const auto& row=s.rows[i];
        auto f=reinterpret_cast<void*>(s.folder), rawSlot=reinterpret_cast<void*>(row.slot);
        if(insertSlotNode(s.channel,i)!=row.mixerNode ||
           uintptr_t(slot<void*(*)(void*,int32_t)>(f,0x100/8)(f,i))!=row.slot ||
           uintptr_t(slot<void*(*)(void*)>(rawSlot,0x3a8/8)(rawSlot))!=row.device ||
           slot<bool(*)(void*)>(rawSlot,0x3f8/8)(rawSlot))return false;
        Ref again(pluginInstanceOwned(s.channel,i));
        if(again!=row.instance || insertSlotChildren(s.channel,i)!=(row.device?1:0))return false;
    }
    error=nullptr;return true;
}
static bool sameRows(const Snapshot& baseline,const Snapshot& actual,const Frame& projected) {
    if (baseline.folder!=actual.folder || baseline.image!=actual.image || baseline.project!=actual.project ||
        baseline.channel!=actual.channel || baseline.channelIdentity!=actual.channelIdentity ||
        actual.devices!=projected) return false;
    for(int i=0;i<16;++i) {
        const auto& at=actual.rows[i];const auto& structural=baseline.rows[i];
        if(at.slot!=structural.slot || at.mixerNode!=structural.mixerNode || at.slotIdentity!=structural.slotIdentity)
            return false;
        if(!at.device) continue;
        const auto pos=std::find(baseline.devices.begin(),baseline.devices.end(),at.device);
        if(pos==baseline.devices.end())return false;
        const auto& from=baseline.rows[size_t(pos-baseline.devices.begin())];
        if(from.instance!=at.instance || from.controllerIdentity!=at.controllerIdentity ||
           !pluginUIDEqual(from.cid,at.cid) || from.bypass!=at.bypass || from.effectiveOn!=at.effectiveOn ||
           from.slotOn!=at.slotOn || !from.power.sameObjects(at.power) || !from.power.sameValues(at.power) ||
           from.parameters!=at.parameters)return false;
    }
    return true;
}
static bool ownershipOnly(const Snapshot& baseline,const Snapshot& actual) {
    if(baseline.folder!=actual.folder || baseline.image!=actual.image || baseline.project!=actual.project ||
       baseline.channel!=actual.channel || baseline.channelIdentity!=actual.channelIdentity)return false;
    for(int i=0;i<16;++i) if(baseline.rows[i].slot!=actual.rows[i].slot ||
       baseline.rows[i].slotIdentity!=actual.rows[i].slotIdentity ||
       baseline.rows[i].mixerNode!=actual.rows[i].mixerNode)return false;
    return true;
}
static void emitFrame(FILE* f,const Frame* s) {
    if(!s){fputs("null",f);return;}fputc('[',f);
    for(size_t i=0;i<s->size();++i)
        fprintf(f,"%s\"%llx\"", i?",":"",static_cast<unsigned long long>((*s)[i]));
    fputc(']',f);
}
static void prefix(FILE* f,const Request& r) {
    fprintf(f,"expected_pid=%u:expected_root=%llx:track_id=%llx-%u:from_slot=%d:to_slot=%d:expected_instances=",
            r.pid,(unsigned long long)r.root,(unsigned long long)r.epoch,r.serial,r.from,r.to);
    for(size_t i=0;i<r.expected.size();++i)fprintf(f,"%s%llx",i?",":"",(unsigned long long)r.expected[i]);
}
static bool journal(const Request& r, unsigned long long id,unsigned long long receipt,const char* phase,
                    const Frame* original,const Frame* desired,const Frame* observed,unsigned completed) {
    wchar_t file[1024]{};
    if(swprintf_s(file,L"%lsinsert-slot-move-2r.jsonl",bridgeDir)<0)return false;
    FILE* log=nullptr;
    if(_wfopen_s(&log,file,L"ab") || !log)return false;
    fprintf(log,"{\"operation\":%llu,\"receipt\":%llu,\"phase\":\"%s\",\"scope\":\"",id,receipt,phase);
    prefix(log,r);fprintf(log,"\",\"compensation_steps_verified\":%u,\"before_device_ptrs\":",completed);
    emitFrame(log,original);fputs(",\"target_device_ptrs\":",log);emitFrame(log,desired);
    fputs(",\"observed_device_ptrs\":",log);emitFrame(log,observed);fputs("}\n",log);
    const bool durable=pluginJournalCommit(log,ferror(log)?-1:0);
    return fclose(log)==0 && durable;
}
struct Reply {
    bool ok=false,submitted=false,verified=false,released=false,unknown=false,historyAppended=false;
    unsigned long long receipt=0;
    unsigned planned=0,submittedSteps=0,verifiedSteps=0;
    const char* disposition=nullptr;
    const char* error=nullptr;
    const Snapshot* after=nullptr;
};
static void emit(FILE* f,const Request& r,Action action,const Reply& out) {
    fprintf(f,"\"ok\":%s,\"read_only\":%s,\"from_slot\":%d,\"to_slot\":%d,\"submitted\":%s,"
              "\"effect_verified\":%s,\"receipt_released\":%s,\"result_unknown\":%s,\"receipt_id\":%llu,"
              "\"native_history_owned\":false,\"native_mixconsole_undo_called\":false,\"mixconsole_history_appended\":%s,"
              "\"planned_compensation_steps\":%u,\"submitted_compensation_steps\":%u,\"verified_compensation_steps\":%u,",
            tf(out.ok),tf(!out.submitted),r.from,r.to,tf(out.submitted),tf(out.verified),tf(out.released),
            tf(out.unknown),out.receipt,tf(out.historyAppended),out.planned,out.submittedSteps,out.verifiedSteps);
    fputs("\"recovery_kind\":",f);jsonString(f,action==Action::Undo?"compensating_inverse_moves":nullptr);
    fputs(",\"disposition\":",f);jsonString(f,out.disposition);
    fputs(",\"error\":",f);jsonString(f,out.error);
    fputs(",\"after_instances\":",f);emitFrame(f,out.after?&out.after->instances:nullptr);
    fputs(",\"after_device_ptrs\":",f);emitFrame(f,out.after?&out.after->devices:nullptr);
    if(out.receipt && !out.released) {
        const char* steps[]={"retain","undo","reconcile"};
        for(const auto* op:steps) {
            fprintf(f,",\"%s_operation\":\"%s_insert_slot_move:",op,op);
            prefix(f,r);fprintf(f,":receipt=%llu\"",out.receipt);
        }
    }
    fputc('}',f);
}
static void nativeMove(const Snapshot& in,int from,int to) {
    // Stock GUI ABI, without duplicate, replace, preset overrides or a synthetic event.
    // For the already-qualified empty destination this wrapper calls the stock
    // 0x1d5f9c0 transfer worker under the real host listener/processing brackets.
    // Its return byte does not prove that the lower transfer succeeded.
    using Native=bool(*)(void*,void*,void*,void*,bool,bool,const void*,const void*);
    const auto f=reinterpret_cast<void*>(in.folder);
    reinterpret_cast<Native>(in.image+profile::writer)(f,f,reinterpret_cast<void*>(in.rows[from].slot),
        reinterpret_cast<void*>(in.rows[to].slot),false,false,nullptr,nullptr);
}
static void run(FILE* f,void* channels,unsigned long long id,const char* body,Action action) {
    Request req;
    Reply out;
    auto refuse=[&](const char* why){out.error=why;emit(f,req,action,out);};
    if(!id || !parse(body,action,req) || !active(channels,req)) {
        refuse("invalid_or_stale_scoped_insert_move_request");return;
    }
    const auto hwnd=hostMenuOwner();
    if(!hwnd || GetWindowThreadProcessId(hwnd,nullptr)!=GetCurrentThreadId()) {
        refuse("qualified_insert_move_owner_thread_required");return;
    }
    const bool settle=resolution(action);
    if(settle && (!owned() || owned()->inFlight || owned()->id!=req.receipt || !sameScope(owned()->request,req))) {
        refuse("exact_pending_insert_move_scope_and_receipt_required");return;
    }
    if((!settle && owned()) || (!settle && !eligible()) || (action==Action::Undo && !eligible(req.receipt))) {
        refuse("finish_pending_mixer_edits_before_insert_move");return;
    }
    if(settle)out.receipt=req.receipt;
    Snapshot now;
    const char* why=nullptr;
    if(!capture(channels,req,now,why)) {refuse(why);return;}
    out.after=&now;

    if(req.from<0||req.from>=16||req.to<0||req.to>=16){refuse("insert_slot_out_of_range");return;}   // 52.1 gate: bound next to rows[req.to] (parser already refuses)
    if(!settle) {
        if(now.instances!=req.expected){refuse("stale_expected_16_slot_instance_snapshot");return;}
        Frame predicted;
        if(!project(now.devices,req.from,req.to,action==Action::Reorder,now.rows[req.to].anchored,predicted)) {
            refuse("wrong_insert_source_target_occupancy_or_no_empty_slot_for_reorder");return;
        }
        if(!journal(req,id,id,"forward_before",&now.devices,&predicted,&now.devices,0)) {
            refuse("insert_move_write_ahead_failed_no_native_call");return;
        }
        Snapshot confirmed;
        if(!capture(channels,req,confirmed,why) || !sameRows(now,confirmed,now.devices) ||
           confirmed.rows[req.to].anchored!=now.rows[req.to].anchored || !eligible()) {
            refuse("insert_move_context_changed_after_journal_no_native_call");return;
        }
        auto pending=std::unique_ptr<Receipt>(new(std::nothrow) Receipt);
        if(!pending){refuse("insert_move_receipt_allocation_failed_no_native_call");return;}
        pending->request=req;pending->id=id;pending->before=std::move(now);pending->expectedAfter=predicted;
        pending->lastVerified=pending->before.devices;pending->inFlight=true;pending->unknown=true;
        owned()=std::move(pending);
        out.submitted=true;out.after=nullptr;
        nativeMove(confirmed,req.from,req.to);
        if(pendingSerial()!=id) {out.unknown=true;refuse("insert_move_owner_lost_after_native_call");return;}
        auto& receipt=*owned();
        receipt.inFlight=false;out.receipt=id;
        Snapshot observed;
        const bool observable=capture(channels,req,observed,why) && ownershipOnly(receipt.before,observed);
        const bool verified=observable && sameRows(receipt.before,observed,predicted);
        const bool unchanged=observable && sameRows(receipt.before,observed,receipt.before.devices);
        out.after=observable?&observed:nullptr;
        if(verified) {receipt.forwardVerified=true;receipt.lastVerified=predicted;out.historyAppended=true;}
        const bool durable=journal(req,id,id,"forward_after",&receipt.before.devices,&predicted,
                                   observable?&observed.devices:nullptr,0);
        out.verified=verified;out.ok=verified&&durable;
        if(durable&&unchanged){out.released=true;out.disposition="unchanged";cleanup();}
        else {receipt.unknown=!out.ok;out.unknown=receipt.unknown;out.disposition=verified?"applied":"unresolved";}
        out.error=!durable?"insert_move_post_read_journal_failed":verified?nullptr:
                  unchanged?"cubase_insert_move_observed_no_change":"insert_move_post_read_not_exact";
        emit(f,req,action,out);return;
    }

    auto& receipt=*owned();
    if(!ownershipOnly(receipt.before,now)) {refuse("insert_move_receipt_owner_or_slot_structure_changed");return;}
    const bool isBefore=sameRows(receipt.before,now,receipt.before.devices);
    const bool isAfter=sameRows(receipt.before,now,receipt.expectedAfter);
    if(action==Action::Retain || action==Action::Reconcile) {
        out.planned=receipt.compensationPlanned;
        out.submittedSteps=receipt.compensationSubmitted;
        out.verifiedSteps=receipt.compensationVerified;
        const bool isLast=receipt.compensationVerified && sameRows(receipt.before,now,receipt.lastVerified);
        if(action==Action::Retain && (!isAfter || !receipt.forwardVerified || receipt.compensationSubmitted)) {
            refuse("insert_move_retain_requires_exact_verified_forward_snapshot");return;
        }
        if(action==Action::Reconcile && !isAfter && !isBefore && !isLast) {
            out.unknown=true;refuse("insert_move_reconcile_current_snapshot_unowned_receipt_retained");return;
        }
        if(!journal(req,id,receipt.id,action==Action::Retain?"retained": "reconciled",&receipt.before.devices,
                    &receipt.expectedAfter,&now.devices,receipt.compensationVerified)) {
            out.unknown=receipt.unknown;refuse("insert_move_settlement_journal_failed_receipt_retained");return;
        }
        out.disposition=isAfter?"applied":isBefore?
            (receipt.compensationSubmitted?"compensated":"unchanged"):"compensation_partially_applied";
        out.released=true;out.ok=true;out.verified=isAfter||isBefore;
        cleanup();emit(f,req,action,out);return;
    }
    if(!receipt.forwardVerified || receipt.compensationSubmitted || !isAfter) {
        refuse("insert_move_compensation_requires_exact_original_after_16_slot_snapshot");return;
    }
    std::vector<p0_insert_move_permutation::Step> steps;
    if(!p0_insert_move_permutation::plan(now.devices,receipt.before.devices,steps) || steps.empty()) {
        refuse("no_lossless_empty_slot_compensation_plan");return;
    }
    out.planned=receipt.compensationPlanned=static_cast<unsigned>(steps.size());
    out.after=nullptr;
    Frame current=now.devices;
    for(const auto& step:steps) {
        if(!journal(req,id,receipt.id,"compensate_before",&receipt.before.devices,&receipt.before.devices,
                    &current,out.verifiedSteps)) {out.unknown=out.submitted;refuse("insert_move_compensation_write_ahead_failed");return;}
        Snapshot in;
        if(!capture(channels,req,in,why) || !sameRows(receipt.before,in,current) || !eligible(req.receipt) ||
           !current[step.from] || current[step.to]) {
            out.unknown=out.submitted;refuse("insert_move_compensation_snapshot_drift_no_more_native_calls");return;
        }
        Frame next=current;
        next[step.to]=next[step.from];next[step.from]=0;
        receipt.inFlight=true;receipt.unknown=true;++receipt.compensationSubmitted;
        out.submitted=true;++out.submittedSteps;
        nativeMove(in,step.from,step.to);
        if(pendingSerial()!=req.receipt) {out.unknown=true;refuse("insert_move_compensation_owner_lost");return;}
        auto& afterReceipt=*owned();
        afterReceipt.inFlight=false;
        Snapshot observed;
        const bool observable=capture(channels,req,observed,why) && ownershipOnly(afterReceipt.before,observed);
        const bool exact=observable && sameRows(afterReceipt.before,observed,next);
        if(exact) {
            current=next;afterReceipt.lastVerified=next;++afterReceipt.compensationVerified;
            ++out.verifiedSteps;out.historyAppended=true;
        }
        if(!journal(req,id,afterReceipt.id,"compensate_after",&afterReceipt.before.devices,&next,
                    observable?&observed.devices:nullptr,out.verifiedSteps) || !exact) {
            out.after=observable?&observed:nullptr;
            out.unknown=true;refuse("insert_move_compensation_partial_or_unverified_no_automatic_retry");return;
        }
        const bool done=out.verifiedSteps==out.planned;
        if(done) {
            if(!sameRows(afterReceipt.before,observed,afterReceipt.before.devices)) {
                out.after=&observed;out.unknown=true;refuse("insert_move_final_16_slot_restoration_failed");return;
            }
            out.ok=out.verified=out.released=true;out.disposition="compensated";out.after=&observed;
            cleanup();emit(f,req,action,out);return;
        }
    }
}
} // namespace p0_insert_move

