// Control Room as a first-class capability: the host's own path table, the write policy, and the
// request builder for the driver's VALUE-BINDING route.
//
// Include after host_objects.inc (hostObjectSend), command_dispatch.inc (percentDecodeInPlace),
// control_operations.inc (controlError, jsonString) and crud_bridge.inc (jsonString).
//
// WIRE (no spaces: the mailbox reads one whitespace-delimited token)
//
//   control_room_paths                        READ ONLY. Prints the table below; touches no driver,
//                                             no host object and no MIDI port.
//   control_room_read:<pct path>              READ ONLY. Validates the path against the table, then
//                                             queues ONE `bind` command for the in-host driver.
//   control_room_write:<pct path>:<value>     MUTATING. Same, with `write` and the driver's own
//     [:keep=1]                               read -> write -> read back -> restore -> read back.
//
// WHY CONTROL ROOM NEEDS ITS OWN OPERATION AND NOT A `host_object_send` PAYLOAD.
//
// 1. IT IS NOT A DIRECT-ACCESS ROOT, and that is measured rather than assumed: `mControlRoom` reports
//    base object id 97 and the root title "VST Mixer" -- the SAME object as `mTrackSelection` and
//    `mMixConsole` -- so browsing it returns mixer channel parameters. An earlier note read 49 of
//    those as Control Room success. What actually reaches Control Room is the other half of the
//    MIDI Remote API: `page.makeValueBinding(surfaceValue, cr.mMainChannel.mLevelValue)`, read with
//    `getProcessValue` and written with `setProcessValue`. A caller who does not know that will
//    write a browse request and believe the empty answer.
//
// 2. THE MEMBER SET IS PER CLASS, NOT SHARED, so a path table is the only honest way to address it.
//    The by-index monitor, talkback and external-input classes declare ONLY level/mute/bypass, while
//    Main/Phones also declare the listen/dim/source selects and Cue declares the talkback pair. A
//    union table advertises seven paths no monitor channel has, and the resulting host-side refusal
//    ("channel monitor[0] has no listenEnabled") is TRUE and reads as a missing feature instead of a
//    wrong path. That is exactly how this route came to be recorded as "Control Room has no listen".
//    Enforcing the table HERE means the refusal names the member list this build actually declared.
//
// 3. A WRITE NEEDS A POLICY, AND A POLICY THE CLIENT OWNS IS NOT A POLICY. Control Room values are
//    not saved with the project (they are host settings -- measured separately and recorded in the
//    evidence), so the write is a live monitoring change with no project-side undo. The deny list
//    below therefore lives here, next to the route, and refuses by NAME with a reason. Only
//    level-like continuous values are writable: a level whose change is undone by the same
//    transaction's restore. Switches that re-route the monitoring chain, presets, and the talkback
//    bus are refused. The client deliberately carries NO second copy of this list -- a client
//    stricter than the host reports a host refusal for a request the host would have honoured.
//
// 4. THE TRANSACTION IS THE DRIVER'S, AND THE RESTORE IS NOT OPTIONAL BY DEFAULT. A read that
//    returns 0 cannot be told from an empty binding: the two readings are identical. Writing a value,
//    reading it back, restoring, and reading that back is the only discriminator, which is why
//    `control_room_write` runs the whole cycle inside one driver command and defaults `keep` to off.
//    `keep=1` exists for a caller that intends to leave a value changed, and its reply can never be
//    read as "restored" -- the driver emits no restore-readback frame in that case.

// THE PATH TABLE. One row per (group, member), and the row carries the WRITE VERDICT and the reason,
// so a refusal can say why rather than only no. The python side parses these rows mechanically
// (test_control_room_io.py), because two hand-written tables for one question is this repository's
// most-repeated defect and a parser is what keeps them from drifting apart.
//
// `writable=true` means: a continuous level whose change the transaction's own restore undoes.
// `writable=false` means the member exists and is READABLE but this bridge will not write it; `why`
// is the property of the member, not a backlog item.
struct ControlRoomMember { const char* group; const char* member; bool writable; const char* why; };
static const ControlRoomMember controlRoomMembers[]={
    // --- MR_HostControlRoom, the six loose top-level values
    {"top","talkbackActive",false,"a talkback switch opens the live talkback bus; the change is audible and routable, not a level"},
    {"top","talkbackDimLevel",true,""},
    {"top","listenDimLevel",true,""},
    {"top","referenceLevel",true,""},
    {"top","alertDimActive",false,"a switch on the monitor path; dim/alert state is not a level"},
    {"top","selectNextDownmixPreset",false,"steps the downmix preset: a persistent routing choice, not a value, and the transaction cannot put a named preset back"},
    // --- MR_HostControlRoomChannelMain
    {"main","level",true,""},
    {"main","mute",true,""},
    {"main","bypass",false,"bypasses the whole Control Room chain: a routing-level change whose restore is a second routing change"},
    {"main","listenEnabled",false,"routes the listen bus; a switch, not a level"},
    {"main","listenLevel",true,""},
    {"main","dimActive",false,"a switch on the monitor path; not a level"},
    {"main","selectSourceMonitorMix",false,"selects a monitoring source: a routing choice, and the transaction restores the value it read, not the source it replaced"},
    {"main","selectSourceExternalInput",false,"selects an external input: same routing reason as selectSourceMonitorMix"},
    {"main","metronomeClickActive",false,"starts an audible click; a switch, and leaving one running is not undone by a restore"},
    {"main","metronomeClickLevel",true,""},
    {"main","metronomeClickPan",true,""},
    {"main","referenceLevelEnabled",false,"a switch that arms the reference level; not a level"},
    // --- MR_HostControlRoomChannelMonitorByIndex / TalkbackByIndex / ExternalInputByIndex:
    //     level, mute and bypass ONLY. Seven of the union table's names are phantom here.
    {"monitor","level",true,""},
    {"monitor","mute",true,""},
    {"monitor","bypass",false,"bypasses this monitor channel: a routing-level change, not a level"},
    {"talkback","level",true,""},
    {"talkback","mute",true,""},
    {"talkback","bypass",false,"bypasses this talkback channel: a routing-level change, not a level"},
    {"externalInput","level",true,""},
    {"externalInput","mute",true,""},
    {"externalInput","bypass",false,"bypasses this external input: a routing-level change, not a level"},
    // --- MR_HostControlRoomChannelCueByIndex
    {"cue","level",true,""},
    {"cue","mute",true,""},
    {"cue","bypass",false,"bypasses this cue channel: a routing-level change, not a level"},
    {"cue","selectSourceMonitorMix",false,"selects a monitoring source: a routing choice, not a level"},
    {"cue","selectSourceExternalInput",false,"selects an external input: a routing choice, not a level"},
    {"cue","selectSourceAux",false,"selects an aux source: a routing choice, not a level"},
    {"cue","talkbackEnabled",false,"opens talkback on this cue: audible and routable, not a level"},
    {"cue","talkbackLevel",true,""},
    {"cue","metronomeClickActive",false,"starts an audible click; a switch, not a level"},
    {"cue","metronomeClickLevel",true,""},
    {"cue","metronomeClickPan",true,""},
    // --- MR_HostControlRoomChannelPhonesByIndex: Main's members MINUS referenceLevelEnabled,
    //     and the by-index classes do not carry referenceLevelEnabled at all.
    {"phones","level",true,""},
    {"phones","mute",true,""},
    {"phones","bypass",false,"bypasses this phones channel: a routing-level change, not a level"},
    {"phones","selectSourceMonitorMix",false,"selects a monitoring source: a routing choice, not a level"},
    {"phones","selectSourceExternalInput",false,"selects an external input: a routing choice, not a level"},
    {"phones","listenEnabled",false,"routes the listen bus to this phones channel; a switch, not a level"},
    {"phones","listenLevel",true,""},
    {"phones","dimActive",false,"a switch on this phones path; not a level"},
    {"phones","metronomeClickActive",false,"starts an audible click; a switch, not a level"},
    {"phones","metronomeClickLevel",true,""},
    {"phones","metronomeClickPan",true,""}
};

// The channel groups a by-index path may name, and how many channels each declares. Keep in step with
// the driver's own `groups` map in `Codex_Probe.js` and with the maxima the host reports
// (`getMaxControlRoomMonitorChannels` and friends); a path outside this range is refused here rather
// than occupying the driver with a request whose answer nobody can interpret.
struct ControlRoomGroup { const char* name; int count; };
static const ControlRoomGroup controlRoomGroups[]={
    {"monitor",4},{"cue",4},{"phones",4},{"talkback",1},{"externalInput",1}
};
static const int controlRoomMemberCount=(int)(sizeof(controlRoomMembers)/sizeof(controlRoomMembers[0]));
static const int controlRoomGroupCount=(int)(sizeof(controlRoomGroups)/sizeof(controlRoomGroups[0]));

// The value bound: a normalised process value. Pans are signed in some value types, so the range is
// symmetric and the host bounds it ONCE, here. A client that bounded it differently would be the
// stricter side and would report a host refusal for a request the host would have honoured.
static const double controlRoomValueLimit=1.0;

struct ControlRoomPath {
    char group[24];
    char member[64];
    int index;              // -1 for `top` and `main`
    bool writable;
    const char* why;
};

static const ControlRoomMember* controlRoomFindMember(const char* group,const char* member){
    for(int i=0;i<controlRoomMemberCount;++i){
        if(!strcmp(controlRoomMembers[i].group,group)&&!strcmp(controlRoomMembers[i].member,member)){
            return &controlRoomMembers[i];
        }
    }
    return nullptr;
}

// The member list for one group, as a single space-separated string, so a refusal can say what the
// class DOES declare. A caller who asked for `monitor.0.listenEnabled` needs exactly this sentence:
// the member is real, it belongs to a different class, and here is the class it belongs to.
static void controlRoomGroupMemberList(const char* group,char* out,size_t size){
    out[0]=0;
    for(int i=0;i<controlRoomMemberCount;++i){
        if(strcmp(controlRoomMembers[i].group,group))continue;
        if(out[0])strncat_s(out,size," ",_TRUNCATE);
        strncat_s(out,size,controlRoomMembers[i].member,_TRUNCATE);
    }
}

static bool controlRoomKnownGroup(const char* group,int* countOut){
    for(int i=0;i<controlRoomGroupCount;++i){
        if(!strcmp(controlRoomGroups[i].name,group)){if(countOut)*countOut=controlRoomGroups[i].count;return true;}
    }
    return false;
}

// Split `controlRoom.<spec>` into (group, member, index). Returns false with a message in `why`.
//
// FOUR SHAPES ARE ACCEPTED AND EVERYTHING ELSE IS REFUSED BY NAME: the driver resolves exactly these,
// so accepting a fifth here would spend a driver round trip to learn what this table already knows.
static bool controlRoomParsePath(const char* path,ControlRoomPath* out,char* why,size_t whySize){
    out->group[0]=0;out->member[0]=0;out->index=-1;out->writable=false;out->why="";
    if(!path||!*path){_snprintf_s(why,whySize,_TRUNCATE,"empty path");return false;}
    if(strncmp(path,"controlRoom.",12)){_snprintf_s(why,whySize,_TRUNCATE,
        "not a Control Room path: it must start with 'controlRoom.'");return false;}
    const char* parts[5]={nullptr,nullptr,nullptr,nullptr,nullptr};
    int count=0;
    const char* at=path+12;
    parts[count++]=at;
    for(const char* scan=at;*scan;++scan){
        if(*scan!='.')continue;
        if(count>=4){_snprintf_s(why,whySize,_TRUNCATE,"too many dotted sections in '%s'",path);return false;}
        parts[count++]=scan+1;
    }
    if(count==2){
        // controlRoom.<top|main>.<member>
        size_t groupLength=(size_t)(parts[1]-parts[0]-1);
        if(groupLength==0||groupLength>=sizeof(out->group)){_snprintf_s(why,whySize,_TRUNCATE,"empty group");return false;}
        memcpy(out->group,parts[0],groupLength);out->group[groupLength]=0;
        if(strcmp(out->group,"top")&&strcmp(out->group,"main")){
            _snprintf_s(why,whySize,_TRUNCATE,
                "'controlRoom.%s' is not a group: the two non-indexed groups are 'top' and 'main'",
                out->group);
            return false;
        }
        strncpy_s(out->member,sizeof(out->member),parts[1],_TRUNCATE);
        out->index=-1;
    }else if(count==3){
        // controlRoom.<group>.<index>.<member>
        size_t groupLength=(size_t)(parts[1]-parts[0]-1);
        size_t indexLength=(size_t)(parts[2]-parts[1]-1);
        if(groupLength==0||groupLength>=sizeof(out->group)){_snprintf_s(why,whySize,_TRUNCATE,"empty group");return false;}
        if(indexLength==0||indexLength>6){_snprintf_s(why,whySize,_TRUNCATE,"missing or over-long channel index");return false;}
        memcpy(out->group,parts[0],groupLength);out->group[groupLength]=0;
        char indexText[8]={0};
        memcpy(indexText,parts[1],indexLength);indexText[indexLength]=0;
        int groupCount=0;
        if(!controlRoomKnownGroup(out->group,&groupCount)){
            _snprintf_s(why,whySize,_TRUNCATE,
                "'%s' is not a Control Room channel group; the groups are monitor, cue, phones, "
                "talkback and externalInput",out->group);
            return false;
        }
        int index=-1;
        if(sscanf_s(indexText,"%d",&index)!=1||index<0){
            _snprintf_s(why,whySize,_TRUNCATE,"channel index '%s' is not a non-negative integer",indexText);
            return false;
        }
        if(index>=groupCount){
            _snprintf_s(why,whySize,_TRUNCATE,
                "channel index %d is outside 'controlRoom.%s', which declares %d channel(s)",
                index,out->group,groupCount);
            return false;
        }
        out->index=index;
        strncpy_s(out->member,sizeof(out->member),parts[2],_TRUNCATE);
    }else{
        _snprintf_s(why,whySize,_TRUNCATE,
            "'%s' is not a Control Room path; the forms are controlRoom.<top|main>.<member> and "
            "controlRoom.<group>.<index>.<member>",path);
        return false;
    }
    if(!out->member[0]){_snprintf_s(why,whySize,_TRUNCATE,"missing member name");return false;}
    const ControlRoomMember* row=controlRoomFindMember(out->group,out->member);
    if(!row){
        // THE REFUSAL THAT MATTERS MOST. The member may be perfectly real and belong to another
        // class -- `listenEnabled` on a monitor channel is the recorded case -- so the answer names
        // the members THIS class declares instead of saying "unknown member".
        char list[512];
        controlRoomGroupMemberList(out->group,list,sizeof(list));
        _snprintf_s(why,whySize,_TRUNCATE,
            "controlRoom.%s has no '%s'; its members are: %s",out->group,out->member,list);
        return false;
    }
    out->writable=row->writable;
    out->why=row->why;
    return true;
}

// READ ONLY. The table this build carries, plus the wire grammar, so a caller can build a request
// without reading this file or trusting a python copy of it. It touches NOTHING: no driver command,
// no MIDI port, no host object. It is also the only route here that works when the driver is not
// loaded -- which is what makes it usable as a preflight.
static void controlRoomEmitPaths(FILE* f){
    int writable=0;
    fputs("\"ok\":true,\"read_only\":true,\"surface\":\"control_room\","
          "\"route\":\"value_binding\","
          "\"why_not_direct_access\":\"mControlRoom is NOT a Control Room root: it reports base "
          "object id 97 and the root title 'VST Mixer', the same object as mTrackSelection and "
          "mMixConsole, so browsing it returns MIXER channel parameters. Control Room values are "
          "reached with page.makeValueBinding(element.mSurfaceValue, cr.m<Member>) and read/written "
          "with getProcessValue/setProcessValue\","
          "\"transaction\":\"read -> write -> read back -> restore -> read back, inside one driver "
          "command; the restore frame is omitted only when keep=1\","
          "\"value_range\":[-1,1],"
          "\"write_policy\":\"only continuous level-like members are writable; switches, routing "
          "selects, presets and the talkback bus are refused by name with a reason, because a Control "
          "Room value is a host setting that the project's undo history does not carry\","
          "\"members\":[",f);
    for(int i=0;i<controlRoomMemberCount;++i){
        const ControlRoomMember* row=&controlRoomMembers[i];
        if(i)fputc(',',f);
        fputs("{\"group\":",f);jsonString(f,row->group);
        fputs(",\"member\":",f);jsonString(f,row->member);
        fprintf(f,",\"writable\":%s",row->writable?"true":"false");
        fputs(",\"why\":",f);jsonString(f,row->why);
        fputc('}',f);
        if(row->writable)++writable;
    }
    fputs("],\"groups\":[",f);
    for(int i=0;i<controlRoomGroupCount;++i){
        if(i)fputc(',',f);
        fputs("{\"group\":",f);jsonString(f,controlRoomGroups[i].name);
        fprintf(f,",\"count\":%d}",controlRoomGroups[i].count);
    }
    fprintf(f,"],\"member_count\":%d,\"writable_count\":%d,"
              "\"wire\":{\"read\":\"control_room_read:<percent-encoded path>\","
              "\"write\":\"control_room_write:<percent-encoded path>:<value>[:keep=1]\","
              "\"paths\":\"control_room_paths\"},"
              "\"percent_encoding\":\"the mailbox reads ONE whitespace-delimited token, so the path "
              "is percent-encoded; %%3A keeps a colon out of it\","
              "\"next\":\"control_room_read:<path> queues one driver command; the frames arrive on a "
              "LATER host_object_drain, because this bridge answers on the host's UI thread while the "
              "driver's reply leaves through the idle loop -- waiting here would deadlock the host\"}",
            controlRoomMemberCount,writable);
}

// MUTATING in form; READ ONLY for the `read` mode. Validates the path against the table, enforces the
// write policy, then hands ONE driver command to the vendor door.
//
// SEND AND DRAIN ARE SEPARATE CALLS, and this handler deliberately does not wait: the bridge answers
// on the host's UI thread (`crud_bridge.inc`'s SetTimer), and the driver's answer leaves through
// `driver.mOnIdle`, which the host calls from the very loop this thread is blocking. A handler that
// waited would not time out -- it would hang the host and look like a slow one.
static void controlRoomQueue(FILE* f,unsigned long long requestId,const char* argument,bool write){
    if(!argument||!*argument){controlError(f,write?"missing_control_room_write_argument"
                                                  :"missing_control_room_path");return;}
    char buffer[512];
    if(strlen(argument)>=sizeof(buffer)){controlError(f,"control_room_argument_too_long_refused_not_truncated");return;}   // build 46: was a silent truncation to a shorter, still-parsable request
    strncpy_s(buffer,sizeof(buffer),argument,_TRUNCATE);
    // The path is colon-free by construction (the client percent-encodes it), so the FIRST colon
    // separates the path from the value and from the optional `keep=1`. The client is told the same
    // thing, and test_control_room_io.py pins the encoding rather than the assumption.
    char* rest=nullptr;
    double value=0.0;
    bool keep=false;
    if(write){
        char* colon=strchr(buffer,':');
        if(!colon||!colon[1]){controlError(f,"missing_control_room_write_value");return;}
        *colon=0;
        rest=colon+1;
        char* keepAt=strstr(rest,":keep=1");
        if(keepAt){
            keep=true;
            if(keepAt[7]!=0){controlError(f,"invalid_control_room_write_suffix");return;}
            *keepAt=0;
        }
        if(!*rest){controlError(f,"missing_control_room_write_value");return;}
        char* end=nullptr;
        // strtod, not sscanf_s("%lf"): a trailing character has to be a REFUSAL, and sscanf_s would
        // silently accept "0.35junk" as 0.35 on some runtimes.
        value=strtod(rest,&end);
        if(end==rest||!end||*end!=0||!_finite(value)){
            fprintf(f,"\"ok\":false,\"error\":\"invalid_control_room_value\",\"value\":");
            jsonString(f,rest);
            fputs("}",f);
            return;
        }
    }else{
        rest=buffer;
    }
    percentDecodeInPlace(buffer);
    ControlRoomPath path;
    char why[512];
    if(!controlRoomParsePath(buffer,&path,why,sizeof(why))){
        fputs("\"ok\":false,\"error\":\"control_room_path_not_resolvable\",\"path\":",f);
        jsonString(f,buffer);
        fputs(",\"why\":",f);jsonString(f,why);
        fputs("}",f);
        return;
    }
    if(write&&!path.writable){
        fputs("\"ok\":false,\"error\":\"control_room_member_is_not_writable\",\"path\":",f);
        jsonString(f,buffer);
        fputs(",\"member\":",f);jsonString(f,path.member);
        fputs(",\"why\":",f);jsonString(f,path.why[0]?path.why:"this member is not in the writable set");
        fputs(",\"writable_members\":[",f);
        bool first=true;
        for(int i=0;i<controlRoomMemberCount;++i){
            if(!controlRoomMembers[i].writable)continue;
            if(!first)fputc(',',f);
            first=false;
            jsonString(f,controlRoomMembers[i].member);
        }
        fputs("]}",f);
        return;
    }
    if(write&&(value< -controlRoomValueLimit||value>controlRoomValueLimit)){
        fprintf(f,"\"ok\":false,\"error\":\"control_room_value_out_of_range\",\"value\":%f,"
                  "\"minimum\":%f,\"maximum\":%f}",value,-controlRoomValueLimit,controlRoomValueLimit);
        return;
    }
    char payload[640];
    if(write){
        _snprintf_s(payload,sizeof(payload),_TRUNCATE,
                    "{\"command\":\"bind\",\"path\":\"%s\",\"write\":%.6f%s,",buffer,value,
                    keep?",\"keep\":1":"");
    }else{
        _snprintf_s(payload,sizeof(payload),_TRUNCATE,
                    "{\"command\":\"bind\",\"path\":\"%s\",",buffer);
    }
    (void)rest;
    hostObjectSend(f,requestId,payload);
}
