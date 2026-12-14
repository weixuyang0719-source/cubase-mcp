// The host's OWN object model, reachable from an operation -- through the in-host MIDI Remote driver.
// Include after control_operations.inc (controlError, jsonString) and crud_bridge.inc (bridgeDir).
// Host UI thread for bridge calls and the dedicated MIDI input message window.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   host_object_send:<compact json>     MUTATING: forwards one driver command (e.g. a write)
//   inspect_host_root:<rootKey>[...]    READ ONLY: builds and forwards a single-root browse request
//   host_object_drain                   READ ONLY: every frame received since the last drain
//   host_object_status                  READ ONLY: port ids, open state, counters
//
// THE PAYLOAD CONTRACT FOR host_object_send, and it is one line so it cannot be misread: the argument is
// a JSON object body WITHOUT its closing brace and WITHOUT an `id` field -- this operation appends
// `"id":"<request>"}` so the driver's JavaScript can echo exact 64-bit IDs. `{"command":"ping",` is a complete
// argument; `{"command":"ping"}` is not.
//
// WHAT THIS IS FOR. The MIDI Remote driver (`Documents\Steinberg\Cubase\MIDI Remote\Driver Scripts\
// Local\Codex\Probe\Codex_Probe.js`) runs inside the host and reaches the object graph through
// `mHostAccess.makeDirectAccess`, a documented API. Measured through it: `mTrackSelection` and
// `mMixConsole` expose the VST Mixer (hundreds of objects, thousands of parameters carrying BOTH a
// normalised value and a DISPLAY value), `mTransport` exposes 101 parameters including the position,
// every locator and every toggle, and the write path is an exact-addressed transaction with readback and
// restore. Until now that door was reachable only from a Python script on the outside. This file is what
// makes it reachable from an operation, i.e. from the MCP layer.
//
// WHY SEND AND DRAIN ARE SEPARATE CALLS, and this is the load-bearing design decision. This bridge runs on
// the host's UI thread (`crud_bridge.inc`: the mailbox is a `SetTimer` callback that only answers on
// `bridgeThread`). The driver's answer leaves through `driver.mOnIdle`, which the host calls from its own
// idle handling -- the very loop this thread would be blocking. So an operation that WAITED for a reply
// would deadlock exactly the way the modal commit did, and would look like a slow host rather than a
// self-inflicted one. Sending returns immediately; a second, read-only call collects whatever arrived.
//
// WinMM posts input messages to a bridge-owned window. This lets the GUI
// return MIDI buffers outside the driver callback stack.

// THE RING SIZE IS MEASURED, NOT CHOSEN, and 192 was too small by the arithmetic of one page.
//
// A page must be able to carry the OBJECT SET plus its parameter rows, because the object frames are
// what make the parameters addressable -- a page that loses object frames loses whole subtrees, not
// just rows. Measured (`CENSUS-TRANSPORT-LIMIT.md` §2): `mTrackSelection` and `mMixConsole` are the
// same base object and each reports 336 objects, so ONE page is 336 object frames plus its parameter
// rows plus a summary and a terminator. 192 cannot hold even the object set.
//
// 1024 = 336 objects x 2 (the longest single root walks 336; two roots in one `roots` exchange would
// be 674) + a 480-row parameter page + summary/terminator, with headroom. MEMORY COST, stated
// because it is the reason not to go further: 1024 frames x (1024 bytes of text + sizeof(int)) ~=
// 1.03 MB of the host's address space, allocated once and never grown. The fix for a lost frame is
// PAGING (`parameterFrom` + a drain between pages), not a bigger ring: the ring is slack, and slack
// that is mistaken for a fix is how the 2000/16000 run lost a quarter of its parameters.
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "host_object_request_wire.hpp"
#include "host_object_lease_record.hpp"

static const int hostObjectMaxFrames=1024;          // frames retained between drains
static const int hostObjectMaxFrameBytes=1024;     // one received frame's text
static const int hostObjectMaxSendBytes=2048;      // payload + envelope, because both share one buffer
static const int hostObjectMaxPayloadBytes=1900;   // what a caller may actually send
static const int hostObjectPartBytes=200;         // the driver's fixed slice width
static const int hostObjectMaxParts=48;            // 48 x 200 = 9600 assembled bytes
// The MIDI Remote driver sends at most eight frames per idle pass. Allow four
// such bursts while the GUI has another message to dispatch.
static constexpr int hostObjectInputBufferCount=32;

// THE DRIVER SPLITS LONG FRAMES, AND THIS SIDE MUST REASSEMBLE THEM. A SysEx payload is bounded, so the
// driver emits anything over 200 characters as raw parts marked with a 0x01 byte after the 4-byte header,
// followed by the part index, the part count, and the raw slice. The first version of this receiver
// ignored the marker and stored each part as if it were a whole frame -- so the drain returned fragments
// and the client reported invalid JSON, which reads like a broken host rather than a reader that never
// reassembled. Parts arrive in order and are sliced at a FIXED width, so each one lands at `part * 200`
// and the assembled text is ready the moment the last part arrives.
struct HostObjectReassembly {
    int parts;
    int seen;
    int highest;
    char text[hostObjectPartBytes*hostObjectMaxParts];
    int length;
};
static HostObjectReassembly hostObjectReassembly;

static void hostObjectResetReassembly(){
    hostObjectReassembly.parts=0;
    hostObjectReassembly.seen=0;
    hostObjectReassembly.highest=0;
    hostObjectReassembly.length=0;
    hostObjectReassembly.text[0]=0;
}

struct HostObjectFrame { char text[hostObjectMaxFrameBytes]; int length; };
struct HostObjectInputBuffer {
    MIDIHDR header{};
    char bytes[hostObjectMaxFrameBytes]{};
    bool prepared=false;
};
struct HostObjectChannel {
    HMIDIOUT out;
    HMIDIIN in;
    bool outOpen;
    bool inOpen;
    bool guardReady;
    bool receiving;
    bool closing;
    bool outPrepared;
    HWND inputWindow;
    ATOM inputClass;
    DWORD inputThread;
    HMODULE callbackModule;
    HostObjectInputBuffer incoming[hostObjectInputBufferCount];
    unsigned int outDevice;
    unsigned int inDevice;
    int sent;
    int received;
    int stored;
    int dropped;
    int malformed;
    int head;                       // next slot to write
    // ── WHO EMPTIED THE RING, AND HOW OFTEN ───────────────────────────────────────────────────────
    //
    // WHY THESE EXIST, in the words of the measurement that produced them. A definitive acceptance run
    // held the lease for its whole length -- 1210 calls, 1210 pre-send lease checks, 1210 heartbeats, 0
    // takeovers -- and its `sent` matched its own sends, and yet a second CONSUMER took 19 frames of one
    // answer (`received` +104, collected 85). The mechanism is structural: `received` is counted when a
    // frame ENTERS the ring and `hostObjectDrain` EMPTIES the ring, so a rival that only DRAINS is
    // invisible to `dropped`, to `malformed` and to `sent` -- every one-sender counter there was.
    // `dropped == 0` is therefore NOT evidence that nothing was lost, and that sentence is the whole
    // reason this block exists.
    //
    // What a drain cannot be made to prove from inside the host: WHICH process sent the request. The
    // mailbox has no peer identity. So the counters record the CLAIM (`lease_claimed`, the lease label
    // the caller named, or the empty string for the bare form that names none) next to the number of
    // frames that claim took, and the two readings together are what make a drain-only rival visible:
    // with two drainers present, `drain_calls` exceeds one lane's own call count and
    // `frames_taken_by_unverified_drains` moves.
    //
    // A CLAIMED LEASE THAT DOES NOT MATCH THE ONE ON DISK IS REFUSED, not merely recorded: that is the
    // one case where the host can tell the caller is not the owner, and refusing it turns "a rival
    // quietly stole 19 frames" into a named refusal the rival itself receives.
    int drainCalls;
    int drainVerifiedCalls;
    int drainUnverifiedCalls;
    int drainRefusedCalls;
    int framesTaken;
    int framesTakenVerified;
    int framesTakenUnverified;
    char lastDrainClaim[128];
    char lastUnverifiedDrainClaim[128];
    HostObjectFrame frames[hostObjectMaxFrames];
    CRITICAL_SECTION guard;
    MIDIHDR header;                 // one long-message header for sending, reused
    char sendBuffer[hostObjectMaxSendBytes];
};
static HostObjectChannel hostObjectChannel;

// The device is found BY NAME, not by index: a device index is a position in an enumeration that changes
// when the user adds or removes any MIDI device, and a wrong index would send this traffic into an
// instrument. The names are also what the driver's detection unit requires.
// ── THE LEASE CLAIM, READ FROM DISK BY THE HOST ───────────────────────────────────────────────────
//
// `host-token.lock` is a one-line JSON object written by `host_token.py`:
//
//     {"label": "...", "pid": 1234, "acquired": ..., "heartbeat": ..., "host": "..."}
//
// and it is the ONLY cross-process artefact that says who owns the mailbox. The host reads it here, at
// drain time, so a call that names a lease can be checked against the file the other lanes are reading
// too -- rather than against a second copy of the truth kept inside the bridge.
//
// WHAT THIS DELIBERATELY DOES NOT DO: it does not verify a PID. A pid would prove nothing (the mailbox
// carries no peer identity, so any process can send any pid) and an equality test against a filename
// would be a second lease protocol. The claim is COMPARED, not authenticated, and the reply says so in
// `lease_check_means` -- a field whose whole job is to stop the next reader from treating `verified` as
// proof of identity.
//
// The on-disk record has a literal first `label` member in both compact and spaced JSON. Check the
// complete flat record before trusting it, and preserve the label bytes for the exact claim comparison.
struct HostObjectLeaseClaim {
    bool recordReadable=false;
    bool labelWellFormed=false;
    char label[128]={0};
};

static void hostObjectReadLeaseClaim(HostObjectLeaseClaim* out){
    if(!out)return;
    wchar_t path[1024];
    swprintf_s(path,L"%lshost-token.lock",bridgeDir);
    FILE* file=nullptr;
    if(_wfopen_s(&file,path,L"rb")!=0||!file)return;
    char text[1024];
    const size_t read=fread(text,1,sizeof(text),file);
    const bool readable=!ferror(file);
    fclose(file);
    out->recordReadable=readable;
    if(!readable||read==sizeof(text))return;
    const auto label=host_object_lease_record::parseLabel(std::string_view(text,read),sizeof(out->label));
    if(label.empty())return;
    memcpy(out->label,label.data(),label.size());
    out->label[label.size()]=0;
    out->labelWellFormed=true;
}

static bool hostObjectFindDevice(const char* wanted,unsigned int* indexOut,bool output){
    const UINT count=output?midiOutGetNumDevs():midiInGetNumDevs();
    for(UINT i=0;i<count;++i){
        char name[64]={0};
        if(output){
            MIDIOUTCAPSA caps{};
            if(midiOutGetDevCapsA(i,&caps,sizeof(caps))!=MMSYSERR_NOERROR)continue;
            strncpy_s(name,caps.szPname,_TRUNCATE);
        }else{
            MIDIINCAPSA caps{};
            if(midiInGetDevCapsA(i,&caps,sizeof(caps))!=MMSYSERR_NOERROR)continue;
            strncpy_s(name,caps.szPname,_TRUNCATE);
        }
        // The API reports names that may carry a numeric suffix (rtmidi shows 'Codex Cubase 2'), so the
        // comparison is on the PREFIX and the first match wins.
        if(!_strnicmp(name,wanted,strlen(wanted))){*indexOut=i;return true;}
    }
    return false;
}

static void hostObjectStoreFrame(const char* text,int length){
    HostObjectChannel* channel=&hostObjectChannel;
    if(!channel->guardReady)return;
    EnterCriticalSection(&channel->guard);
    ++channel->received;
    if(length>0&&length<hostObjectMaxFrameBytes){
        // The window and drain share the GUI thread. Waiting here would delay
        // the only consumer. Ring overflow remains visible in the drop counter.
        const bool full=(channel->stored>=hostObjectMaxFrames);
        HostObjectFrame* slot=&channel->frames[channel->head];
        memcpy(slot->text,text,(size_t)length);
        slot->text[length]=0;
        slot->length=static_cast<int>(host_object_request_wire::restoreNumericRequest(slot->text, static_cast<size_t>(length)));
        channel->head=(channel->head+1)%hostObjectMaxFrames;
        if(full)++channel->dropped;      // the ring wrapped: the oldest frame is gone, and that is counted
        else ++channel->stored;
    }else{
        ++channel->malformed;
    }
    LeaveCriticalSection(&channel->guard);
}
static void hostObjectOnLongData(const MIDIHDR* header){
    HostObjectChannel* channel=&hostObjectChannel;
    const DWORD length=header->dwBytesRecorded;
    if(length>=7&&length<=(DWORD)hostObjectMaxFrameBytes){
        const unsigned char* bytes=reinterpret_cast<const unsigned char*>(header->lpData);
        // Frame: [instruction signature] <body> F7. SysEx data bytes are seven-bit by definition, so the body is
        // masked and the result is the driver's JSON, escaped for non-ASCII by the driver itself.
        if(bytes[0]==0xF0&&bytes[1]==0x7D&&bytes[2]==0x43&&bytes[3]==0x42&&bytes[length-1]==0xF7){
            if(bytes[4]==0x01&&length>=9){
                // A PART. Marker, part index, part count, then the raw slice.
                const int part=bytes[5];
                const int parts=bytes[6];
                if(parts>=1&&parts<=hostObjectMaxParts&&part>=0&&part<parts){
                    if(hostObjectReassembly.parts!=parts){
                        hostObjectResetReassembly();
                        hostObjectReassembly.parts=parts;
                    }
                    int n=0;
                    const int at=part*hostObjectPartBytes;
                    for(DWORD i=7;i+1<length;++i){
                        if(at+n>=hostObjectPartBytes*hostObjectMaxParts-1)break;
                        hostObjectReassembly.text[at+n]=(char)(bytes[i]&0x7F);
                        ++n;
                    }
                    hostObjectReassembly.length=max(hostObjectReassembly.length,at+n);
                    hostObjectReassembly.text[hostObjectReassembly.length]=0;
                    if(part>hostObjectReassembly.highest)hostObjectReassembly.highest=part;
                    ++hostObjectReassembly.seen;
                    if(hostObjectReassembly.seen>=parts){
                        hostObjectStoreFrame(hostObjectReassembly.text,hostObjectReassembly.length);
                        hostObjectResetReassembly();
                    }
                }else{
                    ++channel->malformed;
                }
            }else{
                char text[hostObjectMaxFrameBytes];
                int n=0;
                for(DWORD i=4;i+1<length&&n<hostObjectMaxFrameBytes-1;++i)text[n++]=(char)(bytes[i]&0x7F);
                text[n]=0;
                // A WHOLE frame arriving in the middle of a part group means the group was abandoned; the
                // half-assembled text is discarded rather than emitted as a frame nobody can parse.
                if(hostObjectReassembly.parts)hostObjectResetReassembly();
                hostObjectStoreFrame(text,n);
            }
        }else{
            ++channel->malformed;
        }
    }else{
        ++channel->malformed;
    }
}

static LRESULT CALLBACK hostObjectInputWindow(HWND window,UINT message,WPARAM input,LPARAM headerPointer){
    auto& channel=hostObjectChannel;
    if(message==WM_CLOSE)return 0;
    if(message!=MM_MIM_LONGDATA&&message!=MM_MIM_LONGERROR)
        return DefWindowProcW(window,message,input,headerPointer);
    if(window!=channel.inputWindow||GetCurrentThreadId()!=channel.inputThread||!channel.receiving||
       channel.closing||input!=reinterpret_cast<WPARAM>(channel.in))return 0;

    for(auto& buffer:channel.incoming){
        if(headerPointer!=reinterpret_cast<LPARAM>(&buffer.header)||!buffer.prepared)continue;
        auto& header=buffer.header;
        if(header.lpData!=buffer.bytes||(header.dwFlags&MHDR_INQUEUE)||!(header.dwFlags&MHDR_DONE))return 0;
        if(message==MM_MIM_LONGDATA)hostObjectOnLongData(&header);
        else ++channel.malformed;

        // The posted message runs outside the WinMM driver callback stack.
        header.dwBytesRecorded=0;
        const auto result=midiInAddBuffer(channel.in,&header,sizeof(header));
        if(result!=MMSYSERR_NOERROR){
            channel.receiving=false;
            logEvent("host_object.midi_in_requeue_failed",result);
        }
        return 0;
    }
    return 0;
}

static bool hostObjectCreateInputWindow(){
    auto& channel=hostObjectChannel;
    // Keep the code and buffers alive even if a stop arrives on the wrong
    // thread or WinMM refuses to return a prepared header.
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&hostObjectInputWindow),&channel.callbackModule))
        return false;
    channel.inputThread=GetCurrentThreadId();
    wchar_t className[96]{};
    swprintf_s(className,L"CodexMultiBridge.MidiInput.%p",static_cast<void*>(channel.callbackModule));
    WNDCLASSEXW description{};
    description.cbSize=sizeof(description);
    description.lpfnWndProc=hostObjectInputWindow;
    description.hInstance=channel.callbackModule;
    description.lpszClassName=className;
    channel.inputClass=RegisterClassExW(&description);
    if(!channel.inputClass){
        logEvent("host_object.midi_window_register_failed",GetLastError());
        return false;
    }
    channel.inputWindow=CreateWindowExW(0,MAKEINTRESOURCEW(channel.inputClass),L"",0,0,0,0,0,
                                        HWND_MESSAGE,nullptr,channel.callbackModule,nullptr);
    if(!channel.inputWindow)logEvent("host_object.midi_window_create_failed",GetLastError());
    return channel.inputWindow!=nullptr;
}

static bool hostObjectUnprepareOutput(){
    auto& channel=hostObjectChannel;
    if(!channel.outPrepared)return true;
    const auto result=midiOutUnprepareHeader(channel.out,&channel.header,sizeof(channel.header));
    if(result!=MMSYSERR_NOERROR){
        if(result!=MIDIERR_STILLPLAYING)logEvent("host_object.midi_out_unprepare_failed",result);
        return false;
    }
    channel.outPrepared=false;
    return true;
}

static bool hostObjectClose(){
    const DWORD thread=GetCurrentThreadId();
    if(bridgeThread&&thread!=bridgeThread){
        logEvent("host_object.midi_close_wrong_thread");
        return false;
    }
    auto& channel=hostObjectChannel;
    if(!channel.callbackModule)return true;
    if(thread!=channel.inputThread){
        logEvent("host_object.midi_close_wrong_thread");
        return false;
    }
    if(channel.closing)return false;
    channel.closing=true;
    channel.receiving=false;
    hostObjectResetReassembly();
    if(channel.inOpen){
        auto result=midiInStop(channel.in);
        if(result!=MMSYSERR_NOERROR)logEvent("host_object.midi_in_stop_failed",result);
        result=midiInReset(channel.in);
        if(result!=MMSYSERR_NOERROR)logEvent("host_object.midi_in_reset_failed",result);
        bool allReturned=true;
        for(auto& buffer:channel.incoming){
            if(!buffer.prepared)continue;
            result=midiInUnprepareHeader(channel.in,&buffer.header,sizeof(buffer.header));
            if(result==MMSYSERR_NOERROR)buffer.prepared=false;
            else {
                allReturned=false;
                logEvent("host_object.midi_in_unprepare_failed",result);
            }
        }
        if(allReturned){
            result=midiInClose(channel.in);
            if(result==MMSYSERR_NOERROR){
                channel.inOpen=false;
                channel.in=nullptr;
            }else logEvent("host_object.midi_in_close_failed",result);
        }
    }
    if(channel.outOpen){
        auto result=midiOutReset(channel.out);
        if(result!=MMSYSERR_NOERROR)logEvent("host_object.midi_out_reset_failed",result);
        if(hostObjectUnprepareOutput()){
            result=midiOutClose(channel.out);
            if(result==MMSYSERR_NOERROR){
                channel.outOpen=false;
                channel.out=nullptr;
            }else logEvent("host_object.midi_out_close_failed",result);
        }
    }
    if(!channel.inOpen&&channel.inputWindow){
        // Only discard input notifications posted to this exact private window,
        // after WinMM has closed its input handle and returned all headers.
        MSG pending{};
        while(PeekMessageW(&pending,channel.inputWindow,MM_MIM_OPEN,MM_MIM_LONGERROR,
                           PM_REMOVE|PM_QS_POSTMESSAGE)){}
        if(DestroyWindow(channel.inputWindow))channel.inputWindow=nullptr;
        else logEvent("host_object.midi_window_destroy_failed",GetLastError());
    }
    if(!channel.inputWindow&&channel.inputClass){
        if(UnregisterClassW(MAKEINTRESOURCEW(channel.inputClass),channel.callbackModule))channel.inputClass=0;
        else logEvent("host_object.midi_window_unregister_failed",GetLastError());
    }
    const bool closed=!channel.inOpen&&!channel.outOpen&&!channel.inputWindow&&!channel.inputClass;
    if(closed){
        // This explicit GUI-thread lifecycle runs while the host holds the DLL.
        // Any failed close above retains the independent reference for retry.
        const auto reference=channel.callbackModule;
        channel.callbackModule=nullptr;
        channel.inputThread=0;
        FreeLibrary(reference);
    }
    channel.closing=false;
    return closed;
}

static bool hostObjectInputStart(){
    auto& channel=hostObjectChannel;
    auto result=midiOutOpen(&channel.out,channel.outDevice,0,0,CALLBACK_NULL);
    if(result!=MMSYSERR_NOERROR){
        logEvent("host_object.midi_out_open_failed",result);
        return false;
    }
    channel.outOpen=true;
    result=midiInOpen(&channel.in,channel.inDevice,reinterpret_cast<DWORD_PTR>(channel.inputWindow),0,
                      CALLBACK_WINDOW);
    if(result!=MMSYSERR_NOERROR){
        logEvent("host_object.midi_in_open_failed",result);
        return false;
    }
    channel.inOpen=true;
    for(auto& buffer:channel.incoming){
        buffer.header={};
        buffer.header.lpData=buffer.bytes;
        buffer.header.dwBufferLength=sizeof(buffer.bytes);
        result=midiInPrepareHeader(channel.in,&buffer.header,sizeof(buffer.header));
        if(result!=MMSYSERR_NOERROR){
            logEvent("host_object.midi_in_prepare_failed",result);
            return false;
        }
        buffer.prepared=true;
        result=midiInAddBuffer(channel.in,&buffer.header,sizeof(buffer.header));
        if(result!=MMSYSERR_NOERROR){
            logEvent("host_object.midi_in_add_failed",result);
            return false;
        }
    }
    result=midiInStart(channel.in);
    if(result!=MMSYSERR_NOERROR){
        logEvent("host_object.midi_in_start_failed",result);
        return false;
    }
    channel.receiving=true;
    return true;
}

static bool hostObjectEnsure(){
    auto& channel=hostObjectChannel;
    if(!bridgeThread||GetCurrentThreadId()!=bridgeThread||bridgeStopping||channel.closing)return false;
    if(channel.receiving&&channel.inOpen&&channel.outOpen&&channel.inputWindow)return true;
    if(!hostObjectClose())return false;
    if(!hostObjectFindDevice("Codex Cubase",&channel.outDevice,true)||
       !hostObjectFindDevice("Codex Feedback",&channel.inDevice,false))return false;
    if(!channel.guardReady){
        InitializeCriticalSection(&channel.guard);
        channel.guardReady=true;
    }
    if(hostObjectCreateInputWindow()&&hostObjectInputStart())return true;
    hostObjectClose();
    return false;
}

static void clearHostObjectChannel(){
    if(!hostObjectClose())return;
    auto& channel=hostObjectChannel;
    if(channel.guardReady){
        EnterCriticalSection(&channel.guard);
        channel.head=0;
        channel.stored=0;
        LeaveCriticalSection(&channel.guard);
    }
}

// READ ONLY.
static void inspectHostObjectStatus(FILE* f){
    HostObjectChannel* channel=&hostObjectChannel;
    fprintf(f,"\"ok\":true,\"read_only\":true,\"out_open\":%s,\"in_open\":%s,"
              "\"out_device\":%u,\"in_device\":%u,\"sent\":%d,\"received\":%d,\"stored\":%d,"
              "\"dropped\":%d,\"malformed\":%d,"
              // THE DRAIN ACCOUNTING, in the status reply as well as in the drain's own: a lane that
              // suspects its answer was short reads THIS, and the point of putting it here is that it
              // can be read WITHOUT draining -- a diagnostic that itself empties the ring would be
              // another instance of the defect it is reporting.
              "\"drain_calls\":%d,\"drain_verified_calls\":%d,\"drain_unverified_calls\":%d,"
              "\"drain_refused_calls\":%d,\"frames_taken\":%d,"
              "\"frames_taken_by_verified_drains\":%d,\"frames_taken_by_unverified_drains\":%d,"
              "\"last_drain_claim\":\"%s\",\"last_unverified_drain_claim\":\"%s\","
              "\"how_to_tell_a_rival_drained_you\":\"`received` counts frames ARRIVING and a drain "
              "EMPTIES the ring, so `dropped`, `malformed` and `sent` are all blind to a drain-only "
              "rival. Reconcile your own `received` delta against the frames you collected, and read "
              "frames_taken_by_unverified_drains: a caller that names no lease, or one that names a "
              "lease it does not hold, shows up here by name. `dropped == 0` alone is NOT evidence that "
              "nothing was lost.\","
              "\"why_two_calls\":\"this bridge answers on the host's UI thread and the driver's reply "
              "leaves through the host's idle loop, so waiting for it here would block the loop that "
              "produces it\",",
            channel->outOpen?"true":"false",channel->inOpen?"true":"false",
            channel->outDevice,channel->inDevice,channel->sent,channel->received,channel->stored,
            channel->dropped,channel->malformed,
            channel->drainCalls,channel->drainVerifiedCalls,channel->drainUnverifiedCalls,
            channel->drainRefusedCalls,channel->framesTaken,
            channel->framesTakenVerified,channel->framesTakenUnverified,
            channel->lastDrainClaim,channel->lastUnverifiedDrainClaim);
    unsigned int index=0;
    if(hostObjectFindDevice("Codex Cubase",&index,true)){
        fprintf(f,"\"out_device_present\":true,\"out_device_index\":%u,",index);
    }else{
        fputs("\"out_device_present\":false,",f);
    }
    if(hostObjectFindDevice("Codex Feedback",&index,false)){
        fprintf(f,"\"in_device_present\":true,\"in_device_index\":%u,",index);
    }else{
        fputs("\"in_device_present\":false,",f);
    }
    fputs("\"how_to_fix\":\"loopMIDI must be running with ports named Codex Cubase and Codex Feedback, "
          "and the host's MIDI Remote driver must be enabled\","
          "\"note\":\"stored is how many frames are waiting; dropped counts frames lost to a full ring, "
          "so an empty drain after a successful send is either a slow host or a lost answer and the "
          "counters tell the two apart\"}",f);
}

// READ ONLY, and every drain says WHICH LEASE CLAIMED IT.
//
// `host_object_drain`              the historical form: accepted, reported as `unverified`, and its
//                                  frames are counted separately so a drain-only rival cannot hide
// `host_object_drain:lease=<pct>`  the lease holder's form: the claim is compared with
//                                  `host-token.lock` and a MISMATCH IS REFUSED BY NAME
//
// WHY THE BARE FORM IS NOT REFUSED, despite being the hole. Because refusing it would break every
// existing caller and every test that pins this contract, and because the failure it must prevent --
// a rival emptying the ring invisibly -- is prevented by the ACCOUNTING rather than by the refusal:
// `drain_calls`, `frames_taken_by_unverified_drains` and `last_unverified_drain_claim` are in this
// reply AND in `host_object_status`, so a lane that reads them can say "somebody else drained 19 of my
// frames" with a number and a name instead of inferring it from a short answer. The refusal is kept
// for the one case the host can actually decide: a caller that NAMES a lease it does not hold.
//
// `stored_after` IS THE PROOF FRAME. Without it a caller can see that a drain returned no frames and
// still not know whether the ring is empty or whether the frames are simply late -- and a pager that
// asks for the next page while the previous one is still on the wire is exactly how a bounded reader
// turns into an overflowing one. `stored_after == 0` together with an empty `frames` list is the only
// reading that says "nothing is left", and it is taken INSIDE the guard so no frame can slip between
// the clear and the count.
// read_only. Destructive in exactly one way, and the citation gate has to be able to see that from
// this line: it REMOVES every pending frame from a global ring.
static void hostObjectDrain(FILE* f,const char* operation){
    HostObjectChannel* channel=&hostObjectChannel;
    // The claim is parsed BEFORE anything is emitted, because `read_only` is computed from whether a
    // lease was checked and the field order of a reply is not a place to discover that.
    char claimed[128]={0};
    const bool claimPresent=operation!=nullptr;
    const size_t claimLength=claimPresent?
        host_object_lease_record::decodeNamedClaim(operation,claimed,sizeof(claimed)):0;
    if(!claimLength)claimed[0]=0;
    HostObjectLeaseClaim claim;
    hostObjectReadLeaseClaim(&claim);
    // Mismatch is decidable; absence of a claim is not. `claimPresent&&!matches` is therefore the ONLY
    // refusal, and it is named with the holder so the refusing side learns who does hold it.
    const bool matches=claimLength&&claim.labelWellFormed&&std::string_view(claimed,claimLength)==claim.label;
    const bool refuse=claimPresent&&!matches;
    if(refuse){
        if(channel->guardReady){
            EnterCriticalSection(&channel->guard);
            ++channel->drainCalls;
            ++channel->drainRefusedCalls;
            snprintf(channel->lastDrainClaim,sizeof(channel->lastDrainClaim),"%s",claimed);
            snprintf(channel->lastUnverifiedDrainClaim,sizeof(channel->lastUnverifiedDrainClaim),
                     "%s",claimed);
            LeaveCriticalSection(&channel->guard);
        }
        fprintf(f,"\"ok\":false,\"read_only\":true,\"scope\":\"host_object_drain\","
                  "\"error\":\"drain_lease_does_not_match_the_one_on_disk\","
                  "\"claimed_lease\":\"%s\",\"holder_on_disk\":\"%s\","
                  "\"record_readable\":%s,\"record_shape_recognised\":%s,\"frames_taken\":0,"
                  "\"ring_emptied\":false,"
                  "\"why_this_refuses\":\"every frame in this ring is a reply some lane is waiting for, "
                  "and this call REMOVES frames. A caller that names a lease it does not hold is the one "
                  "case the host can decide from disk, so it is refused rather than recorded. The "
                  "bare form is still accepted and is counted as unverified -- see "
                  "frames_taken_by_unverified_drains in host_object_status.\","
                  "\"how_to_fix\":\"send host_object_drain:lease=<the label in host-token.lock, "
                  "percent-encoded>. The label comes from host_token.lease()'s own record, not from "
                  "the request.\"}",
                claimed,claim.labelWellFormed?claim.label:"<unreadable>",
                claim.recordReadable?"true":"false",claim.labelWellFormed?"true":"false");
        return;
    }
    int count=0;
    int storedAfter=0;
    const int windowHigh=hostObjectMaxFrames;
    if(channel->guardReady){
        EnterCriticalSection(&channel->guard);
        count=channel->stored;
        ++channel->drainCalls;
        if(matches)++channel->drainVerifiedCalls;else ++channel->drainUnverifiedCalls;
        channel->framesTaken+=count;
        if(matches)channel->framesTakenVerified+=count;
        else channel->framesTakenUnverified+=count;
        snprintf(channel->lastDrainClaim,sizeof(channel->lastDrainClaim),"%s",claimed);
        if(!matches){
            snprintf(channel->lastUnverifiedDrainClaim,sizeof(channel->lastUnverifiedDrainClaim),
                     "%s",claimed);
        }
        fputs("\"ok\":true,\"read_only\":true,\"frames\":[",f);
        // OLDEST FIRST. The read head is derived from the write head and the count, so the frames come
        // back in arrival order -- which is what the reassembly on the other side depends on.
        const int first=(channel->head-count+hostObjectMaxFrames)%hostObjectMaxFrames;
        for(int i=0;i<count;++i){
            const HostObjectFrame* slot=&channel->frames[(first+i)%hostObjectMaxFrames];
            if(i)fputc(',',f);
            fputs(slot->text,f);
        }
        // Cleared INSIDE the guard, so a frame arriving during the drain belongs to the next one rather
        // than being printed twice or lost.
        channel->head=0;channel->stored=0;
        storedAfter=channel->stored;
        LeaveCriticalSection(&channel->guard);
    }else{
        fputs("\"ok\":true,\"read_only\":true,\"frames\":[",f);
    }
    fprintf(f,"],\"frame_count\":%d,\"stored_after\":%d,\"ring_capacity\":%d,"
              "\"dropped\":%d,\"malformed\":%d,"
              "\"lease_claimed\":%s,\"lease_claim\":\"%s\",\"lease_verified\":%s,"
              "\"lease_checked_against\":\"host-token.lock in the bridge directory, read at the moment "
              "of this call\","
              "\"lease_check_means\":\"the claim was COMPARED with the record on disk. It is NOT proof "
              "of identity: the mailbox carries no peer identity, so any process can name any label. "
              "What it does prove is that the caller knew the label a lease holder would have, and "
              "what the counters prove is how many frames each kind of caller took.\","
              "\"drain_calls\":%d,\"drain_verified_calls\":%d,\"drain_unverified_calls\":%d,"
              "\"drain_refused_calls\":%d,\"frames_taken\":%d,"
              "\"frames_taken_by_verified_drains\":%d,\"frames_taken_by_unverified_drains\":%d,"
              "\"last_unverified_drain_claim\":\"%s\","
              "\"why_this_matters\":\"`received` is counted when a frame ENTERS the ring and this call "
              "EMPTIES the ring, so a rival that only drains is invisible to `dropped`, `malformed` and "
              "`sent`. A run that needs `dropped == 0` as evidence must ALSO reconcile the `received` "
              "delta against the frames it collected, and read frames_taken_by_unverified_drains here "
              "or in host_object_status: a gap is a second reader.\","
              "\"note\":\"frames are cleared by this call, so a second drain without a send returns an "
              "empty list -- which is NOT the same as a driver that never answered; compare sent and "
              "received in host_object_status, and read stored_after to prove the ring is EMPTY rather "
              "than merely quiet\"}",
            count,storedAfter,windowHigh,channel->dropped,channel->malformed,
            claimPresent?"true":"false",claimed,matches?"true":"false",
            channel->drainCalls,channel->drainVerifiedCalls,channel->drainUnverifiedCalls,
            channel->drainRefusedCalls,channel->framesTaken,
            channel->framesTakenVerified,channel->framesTakenUnverified,
            channel->lastUnverifiedDrainClaim);
}

// MUTATING. Forwards one driver command, verbatim, and returns without waiting for the answer.
// MUTATING in form, and a mutating verb that the citation gate can see: this queues a driver payload,
// and what that payload does is the payload's business -- which is why its readback-contract row is
// UNVERIFIED_SILENT rather than read_only.
static void hostObjectSend(FILE* f,unsigned long long requestId,const char* payload){
    if(!payload||!*payload){controlError(f,"missing_driver_command");return;}
    const size_t length=strlen(payload);
    if(length>(size_t)hostObjectMaxPayloadBytes){
        fprintf(f,"\"ok\":false,\"error\":\"driver_command_too_long\",\"length\":%d,\"maximum\":%d}",
                (int)length,hostObjectMaxPayloadBytes);
        return;
    }
    if(!hostObjectEnsure()){
        fputs("\"ok\":false,\"error\":\"vendor_door_ports_unavailable\","
              "\"how_to_fix\":\"loopMIDI running with Codex Cubase and Codex Feedback, and the MIDI "
              "Remote driver enabled in the host\",\"sent\":false}",f);
        return;
    }
    HostObjectChannel* channel=&hostObjectChannel;
    if(!hostObjectUnprepareOutput()){
        controlError(f,"midi_out_previous_buffer_still_prepared");return;
    }
    const size_t frameLength=host_object_request_wire::buildCommand(
        channel->sendBuffer,sizeof(channel->sendBuffer),payload,length,requestId);
    if(!frameLength){controlError(f,"driver_command_not_buildable");return;}
    memset(bridgeTrivialBytes(&channel->header),0,sizeof(MIDIHDR));
    channel->header.lpData=channel->sendBuffer;
    channel->header.dwBufferLength=(DWORD)frameLength;
    if(midiOutPrepareHeader(channel->out,&channel->header,sizeof(MIDIHDR))!=MMSYSERR_NOERROR){
        controlError(f,"midi_out_prepare_failed");return;
    }
    channel->outPrepared=true;
    const MMRESULT result=midiOutLongMsg(channel->out,&channel->header,sizeof(MIDIHDR));
    // Unprepared by POLLING rather than immediately: the buffer is still in use until the driver has
    // consumed it, and unpreparing early is how a long message gets truncated mid-flight.
    for(int spins=0;spins<200;++spins){
        if(channel->header.dwFlags&MHDR_DONE)break;
        Sleep(1);
    }
    hostObjectUnprepareOutput();
    if(result!=MMSYSERR_NOERROR){
        fprintf(f,"\"ok\":false,\"error\":\"midi_out_long_msg_failed\",\"result\":%u,\"sent\":false}",
                (unsigned)result);
        return;
    }
    ++channel->sent;
    fprintf(f,"\"ok\":true,\"route\":\"vendor_door\",\"sent\":true,\"bytes\":%d,\"request\":%llu,"
              "\"what_this_does\":\"queued one command for the in-host MIDI Remote driver; it has NOT "
              "run yet\","
              "\"next\":\"call host_object_drain to collect the answer -- this operation must not wait, "
              "because the answer is produced by the host idle loop this thread is part of\"}",
            (int)frameLength,requestId);
}

// MUTATING in form, READ ONLY in effect for the shapes it accepts: it builds a browse request and sends
// it. The driver walks and reads; nothing it can be asked for here writes.
static void inspectHostRoot(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_root_key");return;}
    // THE FIRST TWO NAMES ARE THE INVARIANT ONES AND WERE WRONG UNTIL NOW. The driver used
    // `mHostControlRoom` / `mHostMouseCursor`, which appear **0 times** in the shipped
    // `midiremote_api_v1.d.ts`; the real members of `MR_HostAccess` are `mControlRoom` and `mMouseCursor`
    // (the *class* is `MR_HostControlRoom`, only the member drops `Host`). So the Control Room browse was
    // never refused by the host: the driver dereferenced `undefined` and threw a `TypeError` that the
    // reply relayed as a host error. Both spellings stay accepted here because the fix is in a driver
    // script that a running host does not reload -- an old host keeps answering to its own wire name, and
    // refusing the corrected name would make the two halves disagree on which revision is live.
    const char* allowed[]={"mControlRoom","mMouseCursor","mHostControlRoom","mHostMouseCursor",
                           "mTrackSelection","mMixConsole","mTransport","mFocusedQuickControls"};
    const int allowedCount=(int)(sizeof(allowed)/sizeof(allowed[0]));
    char root[64]={0};
    const char* colon=strchr(argument,':');
    const size_t rootLength=colon?(size_t)(colon-argument):strlen(argument);
    if(rootLength==0||rootLength>=sizeof(root)){controlError(f,"invalid_root_key");return;}
    memcpy(root,argument,rootLength);root[rootLength]=0;
    bool known=false;
    for(int i=0;i<allowedCount;++i)if(!strcmp(allowed[i],root))known=true;
    if(!known){
        fputs("\"ok\":false,\"error\":\"unknown_root_key\",\"allowed\":[",f);
        for(int i=0;i<allowedCount;++i){if(i)fputc(',',f);jsonString(f,allowed[i]);}
        fputs("]}",f);
        return;
    }
    int objectCap=40,parameterCap=300;
    // THE CURSOR. `objectFrom`/`parameterFrom` make the browse RESUMABLE, which is the capability the
    // caps never provided: a cap alone can only truncate, and a truncated walk reports its own
    // truncation as a count -- the defect this lane exists to remove. Defaults of 0 mean "from the
    // start", so every existing wire form keeps its old meaning exactly.
    //
    // BOUNDED, and the bound matters: `parameterFrom` is an offset into a walk whose length the caller
    // does not know, so an absurd value would make the driver walk the whole tree and emit nothing --
    // which reads as "this root is empty". 1000000 parameters per root is ~200x the largest measured
    // root and is refused rather than clamped, because a clamp would silently answer a different
    // question than the one asked.
    int objectFrom=0,parameterFrom=0;
    char filter[192]={0};
    if(colon){
        const char* rest=colon+1;
        const char* cap=strstr(rest,"objectCap=");
        if(cap)objectCap=atoi(cap+10);
        const char* pcap=strstr(rest,"parameterCap=");
        if(pcap)parameterCap=atoi(pcap+13);
        const char* ofrom=strstr(rest,"objectFrom=");
        if(ofrom)objectFrom=atoi(ofrom+11);
        const char* pfrom=strstr(rest,"parameterFrom=");
        if(pfrom)parameterFrom=atoi(pfrom+14);
        const char* filt=strstr(rest,"filter=");
        if(filt){
            const char* value=filt+7;
            size_t n=0;
            while(value[n]&&value[n]!=':'&&n+1<sizeof(filter)){filter[n]=value[n];++n;}
            filter[n]=0;
        }
    }
    if(objectCap<1||objectCap>400||parameterCap<1||parameterCap>4000){
        fprintf(f,"\"ok\":false,\"error\":\"caps_out_of_range\",\"objectCap\":%d,\"parameterCap\":%d,"
                  "\"why\":\"the driver queues its whole answer and the host drains a few frames per "
                  "idle, so a large answer outlives any wait this side can afford\"}",
                objectCap,parameterCap);
        return;
    }
    if(objectFrom<0||objectFrom>1000000||parameterFrom<0||parameterFrom>1000000){
        fprintf(f,"\"ok\":false,\"error\":\"cursor_out_of_range\",\"objectFrom\":%d,"
                  "\"parameterFrom\":%d,\"maximum\":1000000,"
                  "\"why\":\"a cursor is an offset into a walk whose length the caller does not know; "
                  "an absurd offset makes the driver walk the tree and emit nothing, which reads as "
                  "an empty root\"}",objectFrom,parameterFrom);
        return;
    }
    // ── `parameterCap` IS AN END OFFSET, NOT A PAGE SIZE, AND A PAGE THAT CANNOT EMIT IS REFUSED ────
    //
    // THE MEASUREMENT. `parameterCap == parameterFrom` was sent and answered "nothing emitted, cursor
    // unchanged" (337 frames = 1 root + 335 objects + 0 parameters + 1 done, `nextParameterOffset`
    // unmoved). The reason is in the driver, not in this handler: `Codex_Probe.js:606` breaks on
    // `if (emitted + skipped >= parameterCap)`, so the rows SKIPPED to reach `parameterFrom` spend the
    // budget before a single row can be emitted. The driver's comment states the intent -- the two
    // parameters describe ONE WINDOW of the walk rather than two independent limits -- so
    // `parameterCap` is the window's END and the page size is `parameterCap - parameterFrom`.
    //
    // WHAT IS DONE ABOUT IT HERE. Counting only `emitted` against the cap would mean editing the driver
    // script, which lives in the host's installed MIDI Remote tree and is loaded at startup -- a change
    // this bridge cannot make take effect, and one that would silently change the meaning of a
    // parameter for every caller that already compensates. So the composition rule is (a) ENFORCED
    // where it can be decided, and (b) ECHOED in the reply so the next caller cannot get it wrong from
    // the documentation alone. A request whose window is empty or inverted is refused BY NAME instead
    // of being sent and answered with an empty page -- "a request that can only produce nothing" is
    // exactly the shape this repository keeps paying for, and the cap arithmetic makes it decidable
    // here, before any traffic.
    if(parameterCap<=parameterFrom){
        fprintf(f,"\"ok\":false,\"error\":\"parameter_window_is_empty_parameterCap_must_exceed_"
                  "parameterFrom\",\"parameterFrom\":%d,\"parameterCap\":%d,"
                  "\"page_size_this_request_would_have\":0,"
                  "\"what_parameterCap_means\":\"an END OFFSET into the walk, not a page size: the "
                  "driver's own check is `if (emitted + skipped >= parameterCap) break`, so the rows "
                  "skipped to reach parameterFrom are charged against it. A window is opened with "
                  "`parameterCap = parameterFrom + page`.\","
                  "\"what_to_send\":\"parameterCap must be strictly greater than parameterFrom; the "
                  "page size is the difference. Measured: parameterCap == parameterFrom answers 0 "
                  "parameters with nextParameterOffset unmoved, which reads as an empty root rather "
                  "than as an empty page.\"}",parameterFrom,parameterCap);
        return;
    }
    if(objectCap<=objectFrom){
        fprintf(f,"\"ok\":false,\"error\":\"object_window_is_empty_objectCap_must_exceed_objectFrom\","
                  "\"objectFrom\":%d,\"objectCap\":%d,"
                  "\"what_objectCap_means\":\"the object cap is compared against objects EMITTED "
                  "(`objects.length >= objectCap`), so unlike the parameter cap it is a true page "
                  "size; the check is here for symmetry with the parameter half and because an "
                  "inverted window can only produce nothing\"}",objectFrom,objectCap);
        return;
    }
    // ── THE CAP SEMANTICS RIDE THE REQUEST ────────────────────────────────────────────────────────
    //
    // `parameterCap_means` is an EXTRA KEY the driver ignores (it reads `cmd.filter`, `cmd.objectCap`,
    // `cmd.parameterCap`, `cmd.objectFrom`, `cmd.parameterFrom` by name, so an unknown key is inert).
    // It is put on the wire so the reply can carry it back: the driver echoes its own answer fields,
    // and `Codex_Probe.js` never quotes this string, so the frames still parse -- which is checked, not
    // assumed, by sending `inspect_host_root:mTransport:...` and reading the frames in the live proof.
    //
    // WHY THIS RATHER THAN COUNTING ONLY `emitted` AGAINST THE CAP. The cap check is in the DRIVER
    // (`Codex_Probe.js:606`), a script in the host's installed MIDI Remote tree that this bridge cannot
    // reload and does not own. Changing it would also silently change the meaning of a parameter for
    // every caller that already compensates for it (`parameterCap = cursor + page`). So the rule is
    // enforced where it can be decided (the empty-window refusal above) and STATED where it is used
    // (here), and the reply is where a caller reads it.
    char payload[640];
    _snprintf_s(payload,sizeof(payload),_TRUNCATE,
                "{\"command\":\"root\",\"root\":\"%s\",\"filter\":\"%s\",\"objectCap\":%d,"
                "\"parameterCap\":%d,\"objectFrom\":%d,\"parameterFrom\":%d,"
                "\"parameterCap_means\":\"END OFFSET into the walk, not a page size: the driver breaks "
                "on `emitted + skipped >= parameterCap`, so rows skipped to reach parameterFrom are "
                "charged against it. window = [parameterFrom, parameterCap), page size = the "
                "difference\",",
                root,filter,objectCap,parameterCap,objectFrom,parameterFrom);
    hostObjectSend(f,requestId,payload);
}
