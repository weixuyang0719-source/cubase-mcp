// Independent replacement candidate: same production operation/emitter, retained primary snapshot before release.
#include "corrected-time-snapshot-readonly.hpp"
static bool timeSnapshotCandidateRead(void*,uintptr_t a,void*out,size_t n){if(!a||!readableNative(reinterpret_cast<void*>(a),n))return false;memcpy(out,reinterpret_cast<void*>(a),n);return true;}
static size_t timeSnapshotCandidateImageSize(const unsigned char*host){auto d=reinterpret_cast<const IMAGE_DOS_HEADER*>(host);if(!host||!readableNative(d,sizeof(*d))||d->e_magic!=IMAGE_DOS_SIGNATURE||d->e_lfanew<=0||d->e_lfanew>=0x100000)return 0;auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(host+d->e_lfanew);if(!readableNative(nt,sizeof(*nt))||nt->Signature!=IMAGE_NT_SIGNATURE||nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return 0;return nt->OptionalHeader.SizeOfImage;}
static void emitCorrectedDescriptor(FILE*f,const TimeRawDescriptor&d){fprintf(f,"{\"kind_raw\":%u,\"payload8_hex\":\"%016llx\",\"payload16_hex\":\"%016llx\",\"unit\":\"unassessed\"}",d.kind,(unsigned long long)d.payload8,(unsigned long long)d.payload16);}
static void emitCorrectedMapping(FILE*f,const TimeMappingObservation&o,const unsigned char*host){fprintf(f,"{\"observed\":%s,\"absent\":%s,\"object\":\"%llx\",\"vtable\":\"%llx\",\"methods_invoked\":0,\"error\":",o.observed?"true":"false",o.absent?"true":"false",(unsigned long long)o.object,(unsigned long long)o.vtable);if(o.error)jsonString(f,o.error);else fputs("null",f);fputs(",\"methods\":[",f);const int offsets[]={40,48,64,72};if(o.observed)for(int i=o.firstMethod;i<o.firstMethod+o.methodCount;++i){if(i!=o.firstMethod)fputc(',',f);fprintf(f,"{\"slot_byte_offset\":%d,\"address\":\"%llx\",\"rva\":",offsets[i],(unsigned long long)o.methods[i]);if(o.inImage[i])fprintf(f,"\"%llx\"",(unsigned long long)(o.methods[i]-(uintptr_t)host));else fputs("null",f);fputc('}',f);}fputs("]}",f);}
static void emitTimeSnapshotCandidate(FILE*f,const CorrectedTimeSnapshot&s,const unsigned char*host){fprintf(f,"{\"schema\":\"time_snapshot_v2\",\"available\":%s,\"methods_invoked\":0,\"legacy_snapshot_boundary\":\"v1 origin70 was raw time-object bytes, not descriptor\",\"error\":",s.legacy.available?"true":"false");if(s.legacy.error)jsonString(f,s.legacy.error);else fputs("null",f);
 if(s.legacy.available){fputs(",\"descriptor58\":",f);emitCorrectedDescriptor(f,s.legacy.descriptor58);fprintf(f,",\"aux_provider_d8_absent\":%s,\"origin70_time_object\":{\"observed\":%s,\"layout_pinned\":%s,\"error\":",s.legacy.providerAbsent?"true":"false",s.origin.observed?"true":"false",s.originLayoutPinned?"true":"false");if(s.origin.error)jsonString(f,s.origin.error);else fputs("null",f);if(s.origin.observed){fprintf(f,",\"vtable\":\"%llx\",\"refcount_raw\":%u,\"coordinate80\":%.17g,\"descriptor88\":",(unsigned long long)s.origin.vtable,s.origin.referenceCountRaw,s.origin.coordinate);emitCorrectedDescriptor(f,s.origin.descriptor88);}fputs("},\"descriptor58_mapping_payload8\":",f);emitCorrectedMapping(f,s.descriptor58Payload8,host);fputs(",\"descriptor58_payload16_identity\":",f);emitCorrectedMapping(f,s.descriptor58Payload16,host);fputs(",\"duration_effective_descriptor\":\"unresolved_owner_specific_mapping\",\"precision_acceptance\":\"unassessed\"",f);}fputc('}',f);}
// Read-only candidate. Include after midi_part_resolver.inc/project_history.inc.
// Takes retained resolver contexts; no setter, aggregate, owner method or submit is called.
struct MidiTimeContextProbe {
    CorrectedTimeSnapshot time_snapshot;const unsigned char* snapshot_host=nullptr;
    bool interface_layout=false,queried=false,is_meditcontext=false,owner_read=false;
    uintptr_t interface_id=0,primary_id=0,owner_id=0;
    size_t owner_getter_rva=0;
    const char* error="not_probed";
};
static bool midiTimeContextBinarySupported(const unsigned char* host){
 static constexpr const auto& bytes0 = ::compat_pins::tokens.k430;
 if(!readableNative(host+0x31960d0,sizeof(bytes0))|| compat_pins::compare(host+0x31960d0,bytes0,sizeof(bytes0)))return false;
 static constexpr const auto& bytes1 = ::compat_pins::tokens.k431;
 if(!readableNative(host+0x39c1910,sizeof(bytes1))|| compat_pins::compare(host+0x39c1910,bytes1,sizeof(bytes1)))return false;
 static constexpr const auto& bytes2 = ::compat_pins::tokens.k432;
 if(!readableNative(host+0x3196000,sizeof(bytes2))|| compat_pins::compare(host+0x3196000,bytes2,sizeof(bytes2)))return false;
 static constexpr const auto& bytes3 = ::compat_pins::tokens.k433;
 if(!readableNative(host+0x31956fc,sizeof(bytes3))|| compat_pins::compare(host+0x31956fc,bytes3,sizeof(bytes3)))return false;
 return true;
}

static MidiTimeContextProbe probeMidiTimeContext(BridgeUnknown* context,const unsigned char* host){
    MidiTimeContextProbe result;result.interface_id=(uintptr_t)context;
    if(!context||!host){result.error="missing_context";return result;}
    void* vt=nullptr;
    if(!nativePointerAt(context,0,&vt)||vt!=host+0x61d4e90){result.error="unsupported_context_interface";return result;}
    // Actual +e0 QI adjusts to primary. Base CmObject QI handles runtime IID76860d8.
    static constexpr const auto& thunk = ::compat_pins::tokens.k434;
    static constexpr const auto& getter = ::compat_pins::tokens.k23;
    if(!midiTimeContextBinarySupported(host)||!readableNative(host+0x3196130,sizeof(thunk))|| compat_pins::compare(host+0x3196130,thunk,sizeof(thunk))||
       !readableNative(host+0x1b72c50,sizeof(getter))|| compat_pins::compare(host+0x1b72c50,getter,sizeof(getter))){result.error="unsupported_context_binary";return result;}
    result.interface_layout=true;unsigned char iid[16]={};
    if(!readableNative(host+0x7794438,sizeof(iid))){result.error="unreadable_context_runtime_iid";return result;}
    memcpy(iid,host+0x7794438,sizeof(iid));bool nonzero=false;for(unsigned char b:iid)nonzero|=b!=0;
    if(!nonzero){result.error="uninitialized_context_runtime_iid";return result;}
    BridgeUnknown* primary=nullptr;
    Result query=context->query(iid,reinterpret_cast<void**>(&primary));
    if(query!=OK||!primary){if(primary)primary->release();result.error="context_runtime_qi_failed";return result;}
    result.queried=true;result.primary_id=(uintptr_t)primary;
    void* primaryVt=nullptr;void* ownerGetter=nullptr;
    if(!nativePointerAt(primary,0,&primaryVt)||primaryVt!=host+0x61d4d78){result.error="unexpected_context_primary";primary->release();return result;}
    // Exact primary class identity is constructor-proven; no unknown predicate method is called.
    result.is_meditcontext=true;
    if(!nativePointerAt(primaryVt,0xd0,&ownerGetter)||ownerGetter!=host+0x1b72c50){result.error="unexpected_context_owner_getter";primary->release();return result;}
    result.owner_getter_rva=0x1b74ab0;void* owner=nullptr;
    // This getter is precisely mov rax,[rcx+30];ret. Read its field, do not invoke it.
    result.owner_read=nativePointerAt(primary,0x30,&owner);result.owner_id=(uintptr_t)owner;
    result.snapshot_host=host;result.time_snapshot=readCorrectedTimeSnapshot(nullptr,timeSnapshotCandidateRead,(uintptr_t)primary,(uintptr_t)host,timeSnapshotCandidateImageSize(host));
    result.error=!result.owner_read?"unreadable_context_owner":!owner?"context_owner_missing":nullptr;
    primary->release();return result;
}
static void emitMidiTimeContextProbe(FILE* f,const char* label,const MidiTimeContextProbe& p){
    jsonString(f,label);fprintf(f,":{\"interface_id\":\"%llx\",\"primary_id\":\"%llx\",\"owner_id\":\"%llx\",\"queried\":%s,\"primary_meditcontext\":%s,\"owner_read\":%s,\"owner_getter_rva\":\"%llx\",\"setter_called\":false,\"error\":",(unsigned long long)p.interface_id,(unsigned long long)p.primary_id,(unsigned long long)p.owner_id,p.queried?"true":"false",p.is_meditcontext?"true":"false",p.owner_read?"true":"false",(unsigned long long)p.owner_getter_rva);jsonString(f,p.error);fputs(",\"time_snapshot\":",f);emitTimeSnapshotCandidate(f,p.time_snapshot,p.snapshot_host);fputc('}',f);
}
