#include "bridge-collection-ceiling.hpp"
// Generic channel-parameter write, with verification and rollback.
//
// Wire format (no spaces, because the mailbox reads one whitespace-delimited token):
//
//   set_channel_parameter:<epoch>-<serial>|s|<display text>:<key>   set from a string
//   set_channel_parameter:<epoch>-<serial>|r|<raw float>:<key>      restore a raw value
//   set_channel_parameter:<epoch>-<serial>|g|0:<key>                READ ONLY: display+raw
//
// The KEY may carry a scope path, because `parameter()` looks a name up on ONE node and
// every control that is not a direct child of the channel -- the whole send family, the
// channel strip, EQ and filter -- lives under a child node:
//
//     Sends:0:volume        the `Sends` child's child 0, its `volume`
//     Sends[0]:panner:panX  the same slot's own panner, its `panX`
//
// See channel_parameters.inc for the traversal and why the index form exists.
//
// Mode 'g' is what makes a verification non-vacuous: it reads the parameter the key
// ACTUALLY resolves to, through the same lookup the writer uses, without editing, without
// setting and without a journal entry. A caller that re-reads a control only through the
// sweep operation cannot tell "the write worked" from "the sweep reads a different node".
//
// The KEY IS LAST, and that placement is load-bearing rather than cosmetic. An
// earlier grammar put the key in the middle (<epoch>-<serial>:<key>:<mode>:<payload>)
// and could therefore carry neither a key containing ':' nor a payload containing
// one: the key ended at the first colon after the serial, so the real panner key
// `panner:panX` was read as key `panner` with mode `p`, and a display text such as
// `C: -3.0` was truncated at its own colon. The native charset below has always
// allowed ':' in a key, so charset and grammar disagreed, and the disagreement was
// unreachable-by-construction: no request could express the key the charset permits.
//
// Splitting from the LEFT now terminates every bounded field on its own delimiter
// and leaves the one unbounded field -- the key -- at the end, where it is the whole
// remainder. The '|' is a visual separator only: the parse anchor is the first ':'
// after that '|', so a key may contain any number of colons.
//
// The 's' form lets the HOST parse the value with its own parser, which is how the
// verified volume path works and why it round-trips exactly. The 'r' form restores a
// previously read raw value, which is what a compensating restore needs.
//
// This reaches the same parameter object as the volume path, so the ABI is already
// established: slot 15 beginEdit(bool), slot 18 setValueFromString(wide text, bool),
// slot 29 setValue(float, bool), slot 28 raw float getter, slot 17 display formatter.
//
// Guards, and why each exists:
//   * session epoch and serial, so a handle from a previous host cannot be reused
//   * the resolved parameter must exist AND produce a non-empty display; a missing
//     key is reported by name rather than silently doing nothing
//   * a durable journal entry BEFORE the change, so a crash leaves evidence
//   * after writing, the change is verified INDEPENDENTLY (display string for 's',
//     raw equality for 'r') and rolled back if it does not hold
//   * the key is restricted to a conservative character set and length, to bound what
//     a caller can address rather than passing arbitrary text to the host lookup
//
// Read-only operations are unaffected: the only write path added here is the one below.
// `parameterKeyLooksSafe` is NOT defined here: it lives in channel_parameters.inc
// alongside the scope traversal, because the charset and the traversal have to agree about
// what '[' and ']' mean. Two copies of the predicate is how the charset and the grammar
// drifted apart once already (see the note above), so there is one copy.

// Upper bound for a wire payload. Mirrors the mailbox request buffer (BRIDGE_OP_BUFFER
// in multi_bridge.inc) without naming it, because that macro is defined by the file
// that includes this one and is therefore not visible here.
#define CHANNEL_PARAMETER_PAYLOAD_LIMIT 4096

// Parse at the native storage width; never write a double through a float pointer.
static bool channelParameterRawFloat(const char* text,float* out){
    double value=0;
    if(!text||!out||!parseRawDouble(text,text+strlen(text),&value)||
       value>FLT_MAX||value<-FLT_MAX)return false;
    const float converted=static_cast<float>(value);
    if(!_finite(converted))return false;
    *out=converted;return true;
}

static void setChannelParameter(FILE* f,void* channels,unsigned long long requestId,const char* op){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    using Get=float(*)(void*);using Set=void(*)(void*,float,bool);using Edit=void(*)(void*,bool);
    using SetText=void(*)(void*,const wchar_t*,bool);

    // Parse: set_channel_parameter:<epoch>-<serial>|<mode>:<payload>:<key>
    static const char* const prefix="set_channel_parameter:";
    const char* cursor=op;
    if(strncmp(cursor,prefix,strlen(prefix))){controlError(f,"operation_prefix_mismatch");return;}
    cursor+=strlen(prefix);
    const char* dash=strchr(cursor,'-');
    if(!dash){controlError(f,"invalid_parameter_request");return;}
    unsigned long long epoch=0,serial=0;
    // pluginWireUInt is the existing strict hex/decimal reader used by the plugin path.
    if(!pluginWireUInt(cursor,dash,16,~0ull,&epoch)||!epoch){controlError(f,"invalid_session_epoch");return;}
    const char* bar=strchr(dash+1,'|');
    if(!bar||!pluginWireUInt(dash+1,bar,10,0xffffffffull,&serial)||!serial){
        controlError(f,"invalid_session_serial");return;}
    // The bounded fields are terminated by their own delimiters, read left to right.
    // The key is the last field, so it may contain colons -- see the grammar note at
    // the top of this file for why it has to be.
    if(bar[1]==0){controlError(f,"invalid_parameter_mode");return;}
    char mode=bar[1];
    if(mode!='s'&&mode!='r'&&mode!='g'){controlError(f,"invalid_parameter_mode");return;}
    if(bar[2]!=':'){controlError(f,"invalid_parameter_payload");return;}
    const char* payload=bar+3;

    // Find the key's start: the FIRST ':' whose suffix is a charset-valid key. The
    // payload is what may contain colons, so the earliest candidate is the right one --
    // with the payload "C:-3.0" and the key "panner:panX", the first candidate
    // ("-3.0:panner:panX") fails the charset and the second ("panner:panX") is the key.
    //
    // Taking the LAST candidate instead (the first version of this fix) split the
    // payload at the wrong colon: for payload "R20" and key "panner:panX" it chose the
    // colon before "panX", leaving the payload as "R20:panner" and the key as "panX",
    // then refused the request for a colon in the payload. Scope-qualified keys -- the
    // reason the key is last at all -- were still unexpressable, one layer down.
    const char* keyStart=nullptr;
    for(const char* scan=strchr(payload,':'); scan; scan=strchr(scan+1,':')){
        if(scan[1]!=0&&parameterKeyLooksSafe(scan+1)){keyStart=scan;break;}
    }
    if(!keyStart){controlError(f,"invalid_parameter_request");return;}

    // A ':' left inside the payload is a field the caller never supplied, so it is
    // refused rather than absorbed. The text form keeps its colons only while a valid
    // key still follows the first one that could have started it.
    if(memchr(payload,':',(size_t)(keyStart-payload))){controlError(f,"invalid_parameter_payload");return;}

    const char* key=keyStart+1;

    // TERMINATE THE PAYLOAD AT THE KEY. Finding the key is not enough: every consumer
    // below takes a NUL-terminated `payload`, and the request buffer already ends with
    // one, so leaving this out handed the setter the WHOLE remainder -- for the wire
    // `|s:关:mute` the setter received L"关:mute" instead of L"关", the post-write
    // comparison against the host's own rendering could then never be equal, and every
    // text write reported write_not_confirmed_by_independent_read and rolled back. Mode
    // 'r' failed the same way, with parseRawDouble reading "0.0:mute".
    //
    // This is a write into the request buffer. That is safe here because the caller
    // owns the buffer for the duration of the call (the dispatcher passed `op` in from
    // its own mutable char array) and nothing reads past this point before the response
    // is written; the truncation is also idempotent, so a retried request behaves the
    // same. A round-trip check on the FINDING of the key cannot catch a defect in the
    // USE of it -- only a live write could, which is how this was found.
    //
    // The bound is written out rather than taken from BRIDGE_OP_BUFFER: that macro is
    // defined by multi_bridge.inc, which INCLUDES this file, so it is not visible here
    // (naming it failed to compile). It mirrors the mailbox buffer size, and the real
    // enforcement is the Python wire builder's own limit, which refuses anything longer
    // before the request is ever written.
    size_t payloadLength=(size_t)(keyStart-payload);
    if(mode!='g'&&(payloadLength==0||payloadLength>=CHANNEL_PARAMETER_PAYLOAD_LIMIT)){
        controlError(f,"invalid_parameter_payload");return;
    }
    *const_cast<char*>(keyStart)=0;

    if(epoch!=(controlEpoch?controlEpoch:(controlEpoch=(GetTickCount64()<<16)^GetCurrentProcessId()))){
        controlError(f,"stale_session_epoch");return;}

    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    void* target=nullptr;
    for(int i=0;i<n;++i){
        void* node=slot<Child>(channels,11)(channels,i);
        if(!node)continue;
        int handle=handleFor(node);
        if(handle>=0&&channelHandles[handle].serial==serial)target=node;
    }
    if(!target){controlError(f,"track_no_longer_present");return;}

    // Resolve the key, following a `Scope` / `Scope[index]` prefix when one is present.
    // `resolved` reports the scopes actually walked, so a reply says WHICH send slot
    // answered instead of leaving the caller to infer it from an index it guessed.
    char resolvedScope[SCOPE_NAME_LIMIT*SCOPE_MAX_DEPTH]={};
    int scopeDepth=0;
    BridgeUnknown* p=parameterInScope(target,key,resolvedScope,sizeof(resolvedScope),&scopeDepth);
    if(!p){
        // A scope that does not resolve and a key that does not resolve are different
        // answers: the first is about routing, the second about the control. Reporting
        // both as `parameter_key_not_found` sends the caller looking for another key when
        // the path is what is wrong. The depth tells them apart: a path that resolved to
        // depth 2 and then failed is a KEY problem inside a real scope.
        if(scopeDepth==0&&strchr(key,':')){
            fputs("\"ok\":false,\"error\":\"parameter_scope_not_found\",\"key\":",f);jsonString(f,key);
            fputs(",\"scope_resolved\":",f);emitUtf8(f,resolvedScope);
            fputs(",\"scope_depth\":0,\"parameter_untouched\":true}",f);return;
        }
        fputs("\"ok\":false,\"error\":\"parameter_key_not_found\",\"key\":",f);jsonString(f,key);
        fputs(",\"scope_resolved\":",f);emitUtf8(f,resolvedScope);
        fprintf(f,",\"scope_depth\":%d,\"parameter_untouched\":true}",scopeDepth);return;}

    wchar_t beforeDisplay[256]={};
    int32_t capacity=256;
    slot<void(*)(void*,wchar_t*,int32_t*)>(p,17)(p,beforeDisplay,&capacity);beforeDisplay[255]=0;
    float before=slot<Get>(p,28)(p);
    if(!_finite(before)||beforeDisplay[0]==0){
        p->release();
        fputs("\"ok\":false,\"error\":\"parameter_has_no_readable_value\",\"key\":",f);jsonString(f,key);
        fputs(",\"scope_resolved\":",f);emitUtf8(f,resolvedScope);
        fputs(",\"parameter_untouched\":true}",f);return;}

    // READ-ONLY GET. No edit bracket, no setter, no journal entry, no rollback to worry
    // about: the caller asked what this key resolves to and gets exactly that. It exists
    // so a verification can use the SAME resolution the write uses; a sweep that reads a
    // different node makes a write test vacuous without ever looking wrong.
    if(mode=='g'){
        char displayUtf8[1024]={};
        WideCharToMultiByte(CP_UTF8,0,beforeDisplay,-1,displayUtf8,1024,nullptr,nullptr);
        p->release();
        fputs("\"ok\":true,\"read_only\":true,\"key\":",f);jsonString(f,key);
        fprintf(f,",\"serial\":%lu,\"scope_resolved\":",(unsigned long)serial);emitUtf8(f,resolvedScope);
        fputs(",\"display\":",f);emitUtf8(f,displayUtf8);
        fprintf(f,",\"raw\":%.9g}",(double)before);
        return;
    }

    wchar_t path[1024];swprintf_s(path,L"%lscontrol-journal.jsonl",bridgeDir);
    FILE* journal=nullptr;_wfopen_s(&journal,path,L"ab");
    if(!journal){p->release();controlError(f,"journal_unavailable");return;}
    fprintf(journal,"{\"request\":%llu,\"phase\":\"before\",\"kind\":\"set_channel_parameter\",\"key\":\"%s\",\"serial\":%lu,\"before_raw\":%.9g}\n",
            requestId,key,(unsigned long)serial,(double)before);
    fflush(journal);_commit(_fileno(journal));

    float requestedRaw=before;
    wchar_t requestedText[256]={};
    if(mode=='s'){
        MultiByteToWideChar(CP_UTF8,0,payload,-1,requestedText,256);
        requestedText[255]=0;
    }else{
        if(!channelParameterRawFloat(payload,&requestedRaw)){
            fclose(journal);p->release();
            // The raw payload must parse as a finite float; a restore that cannot be
            // expressed must not be attempted.
            fputs("\"ok\":false,\"error\":\"raw_payload_not_a_number\",\"key\":",f);jsonString(f,key);
            fputs(",\"parameter_untouched\":true}",f);return;}
        if(!_finite(requestedRaw)){
            fclose(journal);p->release();
            fputs("\"ok\":false,\"error\":\"raw_payload_not_finite\",\"key\":",f);jsonString(f,key);
            fputs(",\"parameter_untouched\":true}",f);return;}
    }

    slot<Edit>(p,15)(p,true);
    if(mode=='s')slot<SetText>(p,18)(p,requestedText,true);
    else slot<Set>(p,29)(p,requestedRaw,true);

    float after=slot<Get>(p,28)(p);
    wchar_t afterDisplay[256]={};int32_t afterCapacity=256;
    slot<void(*)(void*,wchar_t*,int32_t*)>(p,17)(p,afterDisplay,&afterCapacity);afterDisplay[255]=0;
    // Independent verification. For a string request the host's own rendering must
    // match what we asked for; for a raw restore the raw value must come back equal.
    bool accepted=false;
    if(mode=='s')accepted=(wcscmp(afterDisplay,requestedText)==0);
    else accepted=(_finite(after)&&after==requestedRaw);

    if(!accepted){slot<Set>(p,29)(p,before,true);}
    float finalValue=slot<Get>(p,28)(p);
    wchar_t finalDisplay[256]={};int32_t finalCapacity=256;
    slot<void(*)(void*,wchar_t*,int32_t*)>(p,17)(p,finalDisplay,&finalCapacity);finalDisplay[255]=0;
    slot<Edit>(p,15)(p,false);
    p->release();
    fprintf(journal,"{\"request\":%llu,\"phase\":\"complete\",\"key\":\"%s\",\"accepted\":%s,\"after_raw\":%.9g,\"final_raw\":%.9g}\n",
            requestId,key,accepted?"true":"false",(double)after,(double)finalValue);
    fclose(journal);

    if(!accepted){
        // Report what was actually observed, so the caller can see the mismatch
        // rather than only being told it failed.
        char observedUtf8[1024]={};
        WideCharToMultiByte(CP_UTF8,0,afterDisplay,-1,observedUtf8,1024,nullptr,nullptr);
        fputs("\"ok\":false,\"error\":\"write_not_confirmed_by_independent_read\",\"key\":",f);jsonString(f,key);
        fputs(",\"scope_resolved\":",f);emitUtf8(f,resolvedScope);
        fputs(",\"observed_display\":",f);emitUtf8(f,observedUtf8);
        fprintf(f,",\"rolled_back\":%s,\"final_raw\":%.9g}",
                (finalValue==before)?"true":"false",(double)finalValue);
        return;
    }
    char beforeUtf8[1024]={},afterUtf8[1024]={};
    WideCharToMultiByte(CP_UTF8,0,beforeDisplay,-1,beforeUtf8,1024,nullptr,nullptr);
    WideCharToMultiByte(CP_UTF8,0,afterDisplay,-1,afterUtf8,1024,nullptr,nullptr);
    fputs("\"ok\":true,\"key\":",f);jsonString(f,key);
    fprintf(f,",\"serial\":%lu,\"mode\":\"%c\",\"before_raw\":%.9g,\"after_raw\":%.9g,"
              "\"undo_kind\":\"caller_restores_with_mode_r\",\"native_undo_verified\":false,"
              "\"verification\":\"independent_display_readback\"",
            (unsigned long)serial,mode,(double)before,(double)after);
    fputs(",\"scope_resolved\":",f);emitUtf8(f,resolvedScope);
    fputs(",\"before_display\":",f);emitUtf8(f,beforeUtf8);
    fputs(",\"after_display\":",f);emitUtf8(f,afterUtf8);
    fputc('}',f);
}
