// The host's own MENU, read and invoked from inside the host -- where UIPI does not apply.
// Include after control_operations.inc (controlError, jsonString).
// Host UI thread.
//
// Wire format (no spaces: the mailbox reads one whitespace-delimited token).
//
//   inspect_host_menu[:depth=N][:limit=M][:contains=<pct>]   READ ONLY: the menu tree with slot ids
//                        M is 1..1200 (the tree has 1099 slots, so a smaller cap cannot express a full
//                        walk); `contains` MUST be percent-encoded because the mailbox writes the
//                        request as ASCII, and the host decodes it before matching labels.
//   inspect_menu_slots[:from=<id>][:to=<id>][:max=N]         READ ONLY: the per-slot host record
//   invoke_menu_slot:<slotId>                               MUTATING: queue WM_COMMAND for one slot
//
// THE SLOT RECORD IS THE MISSING LINK, and it is why this file grew a second read. The menu survey measured
// that `GetMenuItemInfoW` answers for 1099/1099 slots, that `dwItemData` is NON-NULL on every one of them,
// and that the record strides are all multiples of 128 -- so each slot hangs a 0x80-byte host record. The
// pointer is readable from outside the host; the RECORD is not, because `OpenProcess(PROCESS_VM_READ)` is
// denied (err 5) when the host runs at High integrity and this project's clients at Medium. Inside the host
// there is no such wall. Naming the 375 menu items the survey could not resolve is a bigger prize than
// being able to invoke a slot, because invoking needs to know which slot is which in the first place.
//
// WHAT IT DOES NOT ASSUME: nothing here knows the record's layout. It dumps the bytes and the printable
// strings inside them so the layout can be determined from evidence -- a slot whose command is already
// known (`文件/新工程...`) compared against one that is not -- rather than by guessing offsets and
// reporting the guess as a name.
//
// WHAT THIS IS FOR, and it is the strongest lead the menu survey produced. The host's main window carries a
// REAL Win32 menu: `GetMenu` returns a non-null HMENU, and the tree was read cross-process as 1099 nodes
// (14 top-level + 99 containers + 124 separators + 875 command items + 1 dynamic). Two consequences:
//
//   * 875 menu items have a SLOT ID that is unique and dense in 168..1205. If `WM_COMMAND` with that id
//     invokes the item, then every one of those 875 features is individually triggerable WITHOUT knowing
//     the catalogue's command name -- which is where the survey stalled at 501/875 named.
//   * the host runs at HIGH integrity and this project's clients run at MEDIUM, so `WM_COMMAND` sent from
//     outside is DISCARDED BY UIPI. A failure measured there would say nothing about whether the id is
//     right, which is why the survey explicitly refused to draw a conclusion from it. Here, inside the
//     host process, a send is an ordinary call -- the same property `tempo_value_box.inc` relies on.
//
// WHAT IT DOES NOT CLAIM. A slot id is NOT a command id: the survey measured that `id == minimum+ordinal`
// holds on only 1 of 1000 slots, so the ids are the menu's own numbering and nothing in this repository
// knows what they mean beyond the label beside them. So the reply always carries the ITEM'S OWN TEXT, read
// before the send, exactly as `press_host_control` reports the label it is about to press. Invoking an
// unlabelled id would be pressing an unnamed control.
//
// AND IT DOES NOT CLAIM THE INVOCATION WORKED. `WM_COMMAND` is delivered; whether the item ran, and what it
// did, is for the caller to observe -- the reply names what to observe.

static const int hostMenuMaxDepth=4;
static const int hostMenuMaxItems=64;
static const int hostMenuTextCap=192;
static const unsigned int hostMenuCommandMessage=0x0111;   // WM_COMMAND
static const unsigned int hostMenuByIdPosition=0x00000400; // MF_BYPOSITION

// Production lifecycle include binds this hook. Standalone menu fixtures remain
// compilable without owning project receipts.
#ifndef PROJECT_EDIT_RECEIPTS_MENU_CLEANUP
#define PROJECT_EDIT_RECEIPTS_MENU_CLEANUP(reason) ((void)0)
#endif
static bool hostMenuLifecycleLabel(const wchar_t* label){
    return label&&(!_wcsicmp(label,L"Quit")||!_wcsicmp(label,L"Exit")||
        !_wcsicmp(label,L"Close")||!wcscmp(label,L"退出")||!wcscmp(label,L"关闭"));
}
static bool hostMenuPrepareLifecyclePost(FILE* f,HWND owner,const wchar_t* cleanLabel,const char* intent){
    bool lifecycle=hostMenuLifecycleLabel(cleanLabel)||(intent&&
        (!strcmp(intent,"quit_host")||!strcmp(intent,"close_document")));
    if(!lifecycle)return true;
    // Releases happen before queued Quit/Close enters the owner's native loop.
    if(GetWindowThreadProcessId(owner,nullptr)!=GetCurrentThreadId()){
        controlError(f,"project_receipt_cleanup_requires_owner_ui_thread");return false;
    }
    PROJECT_EDIT_RECEIPTS_MENU_CLEANUP("before_native_menu_quit_or_close");
    return true;
}

struct HostMenuCensus {
    FILE* f;
    int emitted;
    int skipped;
    int itemsSeen;
    // The caller's `limit`, carried here because the walk emits through this struct. It was
    // previously parsed and range-checked but never used, so `limit=400` silently cut off at
    // the default 64 -- a parameter that is accepted and ignored is worse than one that is
    // rejected, because the caller reads a truncated tree as the whole tree.
    int itemLimit;
    bool truncated;
    int depthLimit;
};
static HostMenuCensus hostMenuCensus;

// The menu owner is found STRUCTURALLY -- the top-level window of this process whose `GetMenu` is non-null
// -- rather than by title, because the title is the localised project name and a title match would work in
// exactly one language and one project.
static HWND hostMenuOwnerFound=nullptr;
static BOOL CALLBACK hostMenuOwnerEach(HWND window,LPARAM){
    DWORD owner=0;GetWindowThreadProcessId(window,&owner);
    if(owner!=GetCurrentProcessId())return TRUE;
    if(!GetMenu(window))return TRUE;
    hostMenuOwnerFound=window;
    return FALSE;
}
static HWND hostMenuOwner(){
    hostMenuOwnerFound=nullptr;
    EnumWindows(hostMenuOwnerEach,0);
    return hostMenuOwnerFound;
}

static void hostMenuEmitText(FILE* f,const wchar_t* text){
    // Escape UTF-16 code units directly: escaping UTF-8 bytes as U+00XX corrupts JSON text.
    fputc('"',f);
    for(int i=0;text&&text[i];++i){
        const unsigned int c=(unsigned short)text[i];
        if(c=='"'||c=='\\'){fputc('\\',f);fputc((int)c,f);}
        else if(c<0x20||c>=0x7f)fprintf(f,"\\u%04x",c);
        else fputc((int)c,f);
    }
    fputc('"',f);
}

// Explicit owner selection is shared menu infrastructure, not an EditorContext.
// Both target fields are required together. Legacy calls still use structural discovery.
static bool hostMenuArgumentValue(const char* argument,const char* key,char* value,size_t capacity){
    if(!argument)return false;
    size_t length=strlen(key);
    for(const char* p=argument;*p;++p){
        if((p==argument||p[-1]==':')&&!strncmp(p,key,length)&&p[length]=='='){
            p+=length+1;size_t n=0;
            while(p[n]&&p[n]!=':'){if(n+1>=capacity){value[0]=0;return true;}value[n]=p[n];++n;}
            value[n]=0;return true;
        }
    }
    return false;
}
static bool hostMenuResolveOwner(FILE* f,const char* argument,HWND* owner,HMENU* menu){
    char pidText[32]={0},hwndText[32]={0};
    bool hasPid=hostMenuArgumentValue(argument,"expectedPID",pidText,sizeof(pidText));
    bool hasWindow=hostMenuArgumentValue(argument,"ownerHWND",hwndText,sizeof(hwndText));
    if(hasPid||hasWindow){
        if(!hasPid||!hasWindow){controlError(f,"menu_owner_target_requires_pid_and_hwnd");return false;}
        char* end=nullptr;
        unsigned long long pid=strtoull(pidText,&end,10);
        if(!pidText[0]||pidText[0]=='-'||pidText[0]=='+'||*end||!pid||pid>0xffffffffULL){controlError(f,"invalid_expected_pid");return false;}
        unsigned long long handle=strtoull(hwndText,&end,16);
        if(!hwndText[0]||hwndText[0]=='-'||hwndText[0]=='+'||*end||!handle||handle>(unsigned long long)(UINT_PTR)-1){controlError(f,"invalid_owner_hwnd");return false;}
        if(pid!=GetCurrentProcessId()){controlError(f,"menu_owner_expected_pid_mismatch");return false;}
        *owner=(HWND)(UINT_PTR)handle;
        if(!IsWindow(*owner)){controlError(f,"menu_owner_window_not_found");return false;}
        DWORD actual=0;GetWindowThreadProcessId(*owner,&actual);
        if(actual!=pid){controlError(f,"menu_owner_foreign_pid");return false;}
    }else *owner=hostMenuOwner();
    if(!*owner){controlError(f,"no_window_of_this_process_has_a_menu");return false;}
    *menu=GetMenu(*owner);
    if(!*menu){controlError(f,"menu_owner_has_no_menu");return false;}
    return true;
}
struct HostMenuOwnersOutput {FILE* f;int count;};
static BOOL CALLBACK hostMenuOwnersEach(HWND window,LPARAM parameter){
    DWORD pid=0;GetWindowThreadProcessId(window,&pid);
    if(pid!=GetCurrentProcessId())return TRUE;
    HMENU menu=GetMenu(window);if(!menu)return TRUE;
    HostMenuOwnersOutput* out=(HostMenuOwnersOutput*)parameter;
    if(out->count++)fputc(',',out->f);
    wchar_t title[512]={0},klass[256]={0};
    GetWindowTextW(window,title,512);GetClassNameW(window,klass,256);
    fprintf(out->f,"{\"ownerHWND\":\"%p\",\"pid\":%lu,\"title\":",(void*)window,(unsigned long)pid);
    hostMenuEmitText(out->f,title);fputs(",\"class\":",out->f);hostMenuEmitText(out->f,klass);
    fprintf(out->f,",\"visible\":%s,\"enabled\":%s,\"menu_handle\":\"%p\"}",
        IsWindowVisible(window)?"true":"false",IsWindowEnabled(window)?"true":"false",(void*)menu);
    return TRUE;
}
static void inspectHostMenuOwners(FILE* f){
    fputs("\"ok\":true,\"read_only\":true,\"owners\":[",f);
    HostMenuOwnersOutput output={f,0};EnumWindows(hostMenuOwnersEach,(LPARAM)&output);
    fprintf(f,"],\"count\":%d}",output.count);
}

// The menu's ampersand marks the keyboard accelerator (`&File`); it is stripped here because a caller
// matching labels by eye should not have to know that, and the accelerator is invisible on screen.
static void hostMenuCleanLabel(const wchar_t* raw,wchar_t* clean){
    int n=0;
    for(int i=0;raw&&raw[i]&&n<hostMenuTextCap-1;++i){
        if(raw[i]==L'&'){
            if(raw[i+1]==L'&'){clean[n++]=L'&';++i;}
            continue;
        }
        if(raw[i]==L'\t')break;          // the shortcut hint is not part of the label
        clean[n++]=raw[i];
    }
    clean[n]=0;
}
static void hostMenuEmitLabel(FILE* f,const wchar_t* raw){
    wchar_t clean[hostMenuTextCap]={0};
    hostMenuCleanLabel(raw,clean);
    hostMenuEmitText(f,clean);
}

// Read native item presentation separately from GetMenuState's popup count bits.
// checked/radio presentation does not prove active host state or enabled semantics.
static void hostMenuEmitItemPresentation(FILE* f,HMENU menu,UINT index){
    MENUITEMINFOW info={};info.cbSize=sizeof(info);info.fMask=MIIM_STATE|MIIM_FTYPE;
    bool available=GetMenuItemInfoW(menu,index,TRUE,&info)!=FALSE;
    fprintf(f,",\"menu_item_info_available\":%s",available?"true":"false");
    if(!available){
        fputs(",\"fState\":null,\"fType\":null,\"checked_presentation\":null,\"radio_presentation\":null,\"owner_draw\":null",f);
        return;
    }
    fprintf(f,",\"fState\":%u,\"fType\":%u,\"checked_presentation\":%s,\"radio_presentation\":%s,\"owner_draw\":%s",
        info.fState,info.fType,(info.fState&MFS_CHECKED)?"true":"false",
        (info.fType&MFT_RADIOCHECK)?"true":"false",(info.fType&MFT_OWNERDRAW)?"true":"false");
}

static void hostMenuWalk(HMENU menu,int depth,int* path,int pathLength,const char* contains){
    if(!menu||depth>hostMenuCensus.depthLimit)return;
    const int count=GetMenuItemCount(menu);
    if(count<=0||count>4096)return;
    for(int index=0;index<count;++index){
        ++hostMenuCensus.itemsSeen;
        wchar_t label[hostMenuTextCap]={0};
        GetMenuStringW(menu,(UINT)index,label,hostMenuTextCap,hostMenuByIdPosition);
        const UINT id=GetMenuItemID(menu,(UINT)index);
        HMENU sub=GetSubMenu(menu,(UINT)index);
        const UINT state=GetMenuState(menu,(UINT)index,hostMenuByIdPosition);
        if(contains&&*contains){
            // Filtering on the label only; a filter that also matched the path would report containers for
            // reasons the caller cannot see.
            wchar_t clean[hostMenuTextCap]={0};
            hostMenuCleanLabel(label,clean);
            char utf8[hostMenuTextCap*4]={0};
            WideCharToMultiByte(CP_UTF8,0,clean,-1,utf8,sizeof(utf8),nullptr,nullptr);
            if(!strstr(utf8,contains)&&!sub){continue;}
        }
        if(hostMenuCensus.emitted>=hostMenuCensus.itemLimit){
            ++hostMenuCensus.skipped;
            hostMenuCensus.truncated=true;
            return;
        }
        ++hostMenuCensus.emitted;
        if(hostMenuCensus.emitted>1)fputc(',',hostMenuCensus.f);
        fputs("{\"depth\":",hostMenuCensus.f);
        fprintf(hostMenuCensus.f,"%d,\"index\":%d,\"id\":%u,\"is_popup\":%s,\"label\":",
                depth,index,id,sub?"true":"false");
        hostMenuEmitLabel(hostMenuCensus.f,label);
        hostMenuEmitItemPresentation(hostMenuCensus.f,menu,(UINT)index);
        // The low bits of `GetMenuState` are NOT an enabled flag on this host: the survey compared them
        // with the host's own `query_command_state` and found 5 of 9 disagreeing (the menu says disabled
        // where the host says enabled). They are reported raw, with the disagreement documented, because a
        // caller that trusted them would skip commands that work.
        fprintf(hostMenuCensus.f,",\"raw_state\":%u,\"submenu_items\":%d,\"path\":[",
                (unsigned)state,sub?GetMenuItemCount(sub):0);
        for(int p=0;p<pathLength;++p)fprintf(hostMenuCensus.f,"%s%d",p?",":"",path[p]);
        fputc(']',hostMenuCensus.f);
        fputc('}',hostMenuCensus.f);
        if(sub&&depth+1<=hostMenuCensus.depthLimit){
            path[pathLength]=index;
            hostMenuWalk(sub,depth+1,path,pathLength+1,contains);
        }
    }
}

// `contains` is documented as percent-encoded and the mailbox writes the request as ASCII, so a
// raw non-ASCII needle cannot be sent at all -- and comparing the literal ASCII text '%E8%8A%82...'
// against a UTF-8 label matches nothing while still returning the always-kept popups. That looked
// like a filter that ran and disagreed, and it made every localised label unfilterable.
static void hostMenuPercentDecode(const char* in,char* out,size_t capacity){
    size_t o=0;
    for(size_t i=0;in[i]&&o+1<capacity;++i){
        const char a=in[i+1],b=a?in[i+2]:0;
        const bool digits=a&&b&&a>='0'&&a<='9'&&b>='0'&&b<='9';
        const bool upper=a&&b&&a>='A'&&a<='F'&&b>='A'&&b<='F';
        const bool lower=a&&b&&a>='a'&&a<='f'&&b>='a'&&b<='f';
        const bool mixed=a&&b&&((a>='0'&&a<='9')||(a>='A'&&a<='F')||(a>='a'&&a<='f'))
                            &&((b>='0'&&b<='9')||(b>='A'&&b<='F')||(b>='a'&&b<='f'));
        if(in[i]=='%'&&(digits||upper||lower||mixed)){
            const int hi=a>='0'&&a<='9'?a-'0':(a|32)-'a'+10;
            const int lo=b>='0'&&b<='9'?b-'0':(b|32)-'a'+10;
            out[o++]=(char)(hi*16+lo);i+=2;
        }else out[o++]=in[i];
    }
    out[o]=0;
}
// READ ONLY.
static void inspectHostMenu(FILE* f,const char* argument){
    int depth=2,limit=hostMenuMaxItems;
    char encoded[128]={0};
    char contains[128]={0};
    if(argument&&*argument){
        const char* d=strstr(argument,"depth=");
        if(d)depth=atoi(d+6);
        const char* l=strstr(argument,"limit=");
        if(l)limit=atoi(l+6);
        const char* c=strstr(argument,"contains=");
        if(c){
            const char* value=c+9;
            size_t n=0;
            while(value[n]&&value[n]!=':'&&n+1<sizeof(encoded)){encoded[n]=value[n];++n;}
            encoded[n]=0;
            hostMenuPercentDecode(encoded,contains,sizeof(contains));
        }
    }
    // 1200, not 400: the tree holds 1099 slots, so a cap of 400 made a full walk impossible and
    // every caller had to filter -- which the filter could not do for any localised label.
    if(depth<0||depth>hostMenuMaxDepth||limit<1||limit>1200){
        fprintf(f,"\"ok\":false,\"error\":\"menu_walk_bounds_out_of_range\",\"depth\":%d,\"limit\":%d,"
                  "\"maximum_depth\":%d,\"maximum_limit\":1200}",depth,limit,hostMenuMaxDepth);
        return;
    }
    HWND owner=nullptr;HMENU menu=nullptr;
    if(!hostMenuResolveOwner(f,argument,&owner,&menu))return;
    wchar_t title[192]={0};
    GetWindowTextW(owner,title,192);
    hostMenuCensus.f=f;hostMenuCensus.emitted=0;hostMenuCensus.skipped=0;
    hostMenuCensus.itemsSeen=0;hostMenuCensus.truncated=false;
    hostMenuCensus.itemLimit=limit;hostMenuCensus.depthLimit=depth;
    int path[hostMenuMaxDepth+1]={0};
    fputs("\"ok\":true,\"read_only\":true,\"menu_owner\":",f);
    fprintf(f,"\"%p\",\"top_level_items\":%d,\"items\":[",(void*)owner,GetMenuItemCount(menu));
    hostMenuWalk(menu,0,path,0,contains);
    fprintf(f,"],\"emitted\":%d,\"items_seen\":%d,\"truncated\":%s,"
              "\"raw_state_is_not_enabled\":\"measured: the low bits of GetMenuState disagree with the "
              "host's own query_command_state on 5 of 9 compared items, so they are reported raw and must "
              "not be used to skip a command\","
              "\"ids_are_the_menus_own\":\"measured: id == minimum+ordinal holds on 1 of 1000 slots, so a "
              "slot id is not a catalogue command id\"}",
            hostMenuCensus.emitted,hostMenuCensus.itemsSeen,
            hostMenuCensus.truncated?"true":"false");
}

// READ ONLY. The 0x80-byte host record hanging off every menu slot, plus the printable strings inside it.
//
// THE RECORD IS READ BUT NOT INTERPRETED. Its layout is unknown, so the reply carries the raw bytes AND the
// strings, and the caller compares a slot whose command is known against one whose is not. Guessing an
// offset here would produce plausible-looking names that nothing verified -- the failure mode this
// repository has paid for most often.
static const int hostMenuRecordBytes=128;          // measured stride: every observed step is a multiple of it
static const int hostMenuRecordStringsCap=6;
static const int hostMenuRecordStringChars=72;

static void hostMenuDumpRecord(FILE* f,HMENU menu,int index,ULONG_PTR data){
    fputs("{\"index\":",f);
    fprintf(f,"%d,\"item_data\":\"%p\",",index,(void*)data);
    if(!data){
        fputs("\"readable\":false,\"why\":\"no item data on this slot\"}",f);
        return;
    }
    // Addresses on a live menu belong to the host's own heap, but a stale one would take the host down with
    // it, so readability is CHECKED rather than assumed -- this is the same discipline that produced the
    // `_purecall` guard elsewhere in this bridge.
    MEMORY_BASIC_INFORMATION region={};
    const bool readable=VirtualQuery((LPCVOID)data,&region,sizeof(region))!=0&&
                        region.State==MEM_COMMIT&&
                        !(region.Protect&PAGE_NOACCESS)&&!(region.Protect&PAGE_GUARD);
    if(!readable){
        fputs("\"readable\":false,\"why\":\"VirtualQuery says the address is not committed readable "
              "memory\"}",f);
        return;
    }
    unsigned char bytes[hostMenuRecordBytes]={0};
    memcpy(bytes,(const void*)data,hostMenuRecordBytes);
    fputs("\"readable\":true,\"hex\":\"",f);
    for(int i=0;i<hostMenuRecordBytes;++i)fprintf(f,"%02x",bytes[i]);
    fputs("\",\"strings\":[",f);
    // Every run of >=4 printable ASCII characters. A command name in this host is ASCII even when its menu
    // label is not, which is exactly why this extraction is worth doing.
    int emitted=0;
    for(int i=0;i<hostMenuRecordBytes&&emitted<hostMenuRecordStringsCap;){
        if(bytes[i]>=0x20&&bytes[i]<0x7F){
            int start=i;
            while(i<hostMenuRecordBytes&&bytes[i]>=0x20&&bytes[i]<0x7F)++i;
            const int length=i-start;
            if(length>=4){
                if(emitted)fputc(',',f);
                char text[hostMenuRecordStringChars+1]={0};
                const int take=length>hostMenuRecordStringChars?hostMenuRecordStringChars:length;
                memcpy(text,bytes+start,(size_t)take);
                fprintf(f,"{\"offset\":%d,\"length\":%d,\"text\":",start,length);
                jsonString(f,text);
                fputc('}',f);
                ++emitted;
            }
        }else{
            ++i;
        }
    }
    fprintf(f,"],\"strings_found\":%d,\"truncated\":%s}",emitted,
            emitted>=hostMenuRecordStringsCap?"true":"false");
}

static void hostMenuSlotEach(HMENU menu,const int from,const int to,int* emitted,FILE* f){
    const int count=GetMenuItemCount(menu);
    if(count<=0||count>4096)return;
    for(int index=0;index<count;++index){
        MENUITEMINFOW info={};
        info.cbSize=sizeof(info);
        // The mask is the one the survey proved works. `MIIM_TYPE` and `MIIM_BITMAP` are MUTUALLY EXCLUSIVE
        // and asking for both fails with ERROR_INVALID_PARAMETER on every item -- which the survey first
        // read as "this is not a real menu" until a control experiment on a menu it built itself showed the
        // failure was its own mask. That retraction is why the mask is spelled out here.
        info.fMask=MIIM_ID|MIIM_FTYPE|MIIM_STATE|MIIM_SUBMENU|MIIM_DATA;
        if(!GetMenuItemInfoW(menu,(UINT)index,TRUE,&info))continue;
        const int slot=(int)info.wID;
        const bool inRange=(from<0||slot>=from)&&(to<0||slot<=to);
        if(inRange){
            if(*emitted)fputc(',',f);
            ++*emitted;
            fputs("{\"slot\":",f);
            fprintf(f,"%d,\"fType\":%u,\"fState\":%u,\"has_submenu\":%s,\"label\":",
                    slot,(unsigned)info.fType,(unsigned)info.fState,info.hSubMenu?"true":"false");
            wchar_t label[hostMenuTextCap]={0};
            GetMenuStringW(menu,(UINT)index,label,hostMenuTextCap,MF_BYPOSITION);
            hostMenuEmitLabel(f,label);
            fputs(",\"record\":",f);
            hostMenuDumpRecord(f,menu,index,info.dwItemData);
            fputc('}',f);
        }
        if(info.hSubMenu)hostMenuSlotEach(info.hSubMenu,from,to,emitted,f);
    }
}

static void inspectMenuSlots(FILE* f,const char* argument){
    int from=-1,to=-1,max=40;
    if(argument&&*argument){
        const char* a=strstr(argument,"from=");
        if(a)from=atoi(a+5);
        const char* b=strstr(argument,"to=");
        if(b)to=atoi(b+3);
        const char* m=strstr(argument,"max=");
        if(m)max=atoi(m+4);
    }
    if(max<1||max>400){
        fprintf(f,"\"ok\":false,\"error\":\"max_out_of_range\",\"max\":%d,\"maximum\":400}",max);
        return;
    }
    const HWND owner=hostMenuOwner();
    if(!owner){
        // The host is reported, not blamed: this reads menus, and a host that has not finished starting has
        // no menu yet. Saying which state it is in is what keeps the next caller from reading it as a bug.
        fputs("\"ok\":false,\"error\":\"no_window_of_this_process_has_a_menu\","
              "\"when_this_happens\":\"the host is between process start and the main window being built "
              "-- measured after a restart, before the project was loaded\","
              "\"how_to_fix\":\"wait for the host to finish starting or load a project, then retry\"}",f);
        return;
    }
    hostMenuCensus.f=f;
    int emitted=0;
    fputs("\"ok\":true,\"read_only\":true,\"record_bytes\":",f);
    fprintf(f,"%d,\"menu_owner\":\"%p\",\"slots\":[",hostMenuRecordBytes,(void*)owner);
    hostMenuSlotEach(GetMenu(owner),from,to,&emitted,f);
    fprintf(f,"],\"emitted\":%d,\"max\":%d,\"layout_is_not_interpreted\":\"the record's fields are not "
              "known here; compare a slot whose command is already known against one whose is not, and "
              "read the strings rather than trusting an offset\"}",emitted,max);
}

// MUTATING. Queues WM_COMMAND for one slot without entering the owner's modal handler.
static void invokeMenuSlot(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_menu_slot_id");return;}
    int slot=-1,consumed=0;
    if(sscanf_s(argument,"%d%n",&slot,&consumed)!=1||consumed<=0||slot<0||slot>65535||argument[consumed]){
        controlError(f,"invalid_menu_slot_id");return;
    }
    const HWND owner=hostMenuOwner();
    if(!owner){controlError(f,"no_window_of_this_process_has_a_menu");return;}
    // THE LABEL IS READ BEFORE THE SEND. A slot id means nothing on its own -- this repository measured
    // that it is not a catalogue command id -- so a caller that cannot see the label cannot notice it
    // invoked the wrong item. Every item in the tree is searched for the id, and the FIRST match's label is
    // reported with its path, so the reply says what was invoked rather than only what was sent.
    wchar_t foundLabel[hostMenuTextCap]={0};
    int foundDepth=-1,foundIndex=-1,foundCount=0;
    struct Search {UINT wanted;wchar_t* label;int* depth;int* index;int* count;};
    // A recursive search written out rather than with a lambda, because the state has to travel and this
    // file is concatenated into a translation unit that keeps to plain functions.
    struct Frame {HMENU menu;int depth;int index;};
    Frame stack[64];
    int top=0;
    stack[top].menu=GetMenu(owner);stack[top].depth=0;stack[top].index=0;++top;
    while(top>0){
        Frame* frame=&stack[top-1];
        if(frame->index>=GetMenuItemCount(frame->menu)){--top;continue;}
        const int index=frame->index++;
        const UINT id=GetMenuItemID(frame->menu,(UINT)index);
        HMENU sub=GetSubMenu(frame->menu,(UINT)index);
        if((int)id==slot){
            ++foundCount;
            if(foundDepth<0){
                GetMenuStringW(frame->menu,(UINT)index,foundLabel,hostMenuTextCap,
                               hostMenuByIdPosition);
                foundDepth=frame->depth;foundIndex=index;
            }
        }
        if(sub&&frame->depth+1<=hostMenuMaxDepth&&top<64){
            stack[top].menu=sub;stack[top].depth=frame->depth+1;stack[top].index=0;++top;
        }
    }
    if(foundDepth<0){
        fprintf(f,"\"ok\":false,\"error\":\"menu_slot_id_not_found_in_the_menu_tree\",\"slot\":%d,"
                  "\"how_to_fix\":\"call inspect_host_menu and use an id it reported\"}",slot);
        return;
    }
    if(foundCount>1){
        fprintf(f,"\"ok\":false,\"error\":\"menu_slot_id_is_not_unique\",\"slot\":%d,\"matches\":%d,"
                  "\"why\":\"invoking an ambiguous slot could run either item\"}",slot,foundCount);
        return;
    }
    wchar_t lifecycleLabel[hostMenuTextCap]={};hostMenuCleanLabel(foundLabel,lifecycleLabel);
    if(!hostMenuPrepareLifecyclePost(f,owner,lifecycleLabel,nullptr))return;
    SetLastError(0);
    const bool posted=PostMessageW(owner,hostMenuCommandMessage,MAKEWPARAM((WORD)slot,0),0)!=FALSE;
    const DWORD error=posted?0:GetLastError();
    fprintf(f,"\"ok\":%s,\"accepted\":%s,\"queued\":%s,\"completed\":false,"
              "\"route\":\"in_process_menu_command\",\"slot\":%d,\"depth\":%d,\"index\":%d,\"label\":",
            posted?"true":"false",posted?"true":"false",posted?"true":"false",slot,foundDepth,foundIndex);
    hostMenuEmitLabel(f,foundLabel);
    fprintf(f,",\"owner\":\"%p\",\"request\":%llu,\"sent\":false,\"post_error\":%lu,"
              "\"observe\":\"inspect_host_dialogs independently; queued does not prove a command ran\"}",
            (void*)owner,requestId,(unsigned long)error);
}

// Narrow, explicit opening operation. The global save deny list remains unchanged.
static void openProjectSaveAs(FILE* f,unsigned long long requestId){
    int state=0;
    const int armed=armPendingDispatch("File","Save As",requestId,&state);
    if(armed!=armDispatchOk){
        fprintf(f,"\"ok\":false,\"accepted\":false,\"queued\":false,\"completed\":false,"
                  "\"error\":\"save_as_not_queued\",\"arm_result\":%d,\"raw_state_before\":%d}",armed,state);
        return;
    }
    fprintf(f,"\"ok\":true,\"accepted\":true,\"queued\":true,\"completed\":false,"
              "\"category\":\"File\",\"command\":\"Save As\",\"queued_request\":%llu,"
              "\"saved\":false,\"observe\":\"inspect_host_dialogs; choose a copy path and confirm separately\"}",requestId);
}

// Explicit-intent menu route: resolve the exact cleaned Unicode path in this UI call,
// then queue one native command. No catalogue name or remembered slot is guessed.
static int hostMenuHex(char c){
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static bool hostMenuDecodeSegment(const char* text,size_t length,wchar_t* out){
    char bytes[hostMenuTextCap*4]={0};size_t used=0;
    for(size_t i=0;i<length;++i){
        unsigned char c=(unsigned char)text[i];
        if(c=='%'){
            if(i+2>=length)return false;
            int a=hostMenuHex(text[i+1]),b=hostMenuHex(text[i+2]);
            if(a<0||b<0)return false;
            c=(unsigned char)(a*16+b);i+=2;
        }
        if(!c||c=='\n'||c=='\r'||used+1>=sizeof(bytes))return false;
        bytes[used++]=(char)c;
    }
    return used>0&&MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes,-1,out,hostMenuTextCap)>0;
}
struct HostMenuPathMatch {
    wchar_t labels[hostMenuMaxDepth+1][hostMenuTextCap];
    int count,found;UINT id,type,state;bool popup;
};
static void hostMenuPathSearch(HMENU menu,int depth,HostMenuPathMatch* match){
    if(!menu||depth>=match->count)return;
    int count=GetMenuItemCount(menu);if(count<0||count>4096)return;
    for(int i=0;i<count;++i){
        wchar_t raw[hostMenuTextCap]={0},clean[hostMenuTextCap]={0};
        GetMenuStringW(menu,(UINT)i,raw,hostMenuTextCap,MF_BYPOSITION);
        hostMenuCleanLabel(raw,clean);
        if(wcscmp(clean,match->labels[depth]))continue;
        HMENU sub=GetSubMenu(menu,(UINT)i);
        if(depth+1<match->count){if(sub)hostMenuPathSearch(sub,depth+1,match);continue;}
        MENUITEMINFOW info={};info.cbSize=sizeof(info);info.fMask=MIIM_ID|MIIM_FTYPE|MIIM_STATE;
        if(!GetMenuItemInfoW(menu,(UINT)i,TRUE,&info))continue;
        ++match->found;
        if(match->found==1){match->id=info.wID;match->type=info.fType;match->state=info.fState;match->popup=sub!=nullptr;}
    }
}
static bool hostMenuIntentValid(const char* intent){
    return !strcmp(intent,"execute")||!strcmp(intent,"open_dialog")||!strcmp(intent,"write_file")||
           !strcmp(intent,"export_file")||!strcmp(intent,"quit_host")||!strcmp(intent,"close_document")||
           !strcmp(intent,"destructive_edit");
}
static void invokeHostMenuPath(FILE* f,unsigned long long requestId,const char* argument){
    if(!argument||!*argument){controlError(f,"missing_menu_path");return;}
    const char* intent=strstr(argument,":intent=");
    char intentValue[32]={0};
    if(!intent||!hostMenuArgumentValue(argument,"intent",intentValue,sizeof(intentValue))||!hostMenuIntentValid(intentValue)){
        controlError(f,"explicit_menu_intent_required");return;
    }
    HostMenuPathMatch match={};const char* cursor=argument;
    while(cursor<intent){
        const char* end=cursor;while(end<intent&&*end!='|')++end;
        if(match.count>=hostMenuMaxDepth+1||!hostMenuDecodeSegment(cursor,(size_t)(end-cursor),match.labels[match.count])){
            controlError(f,"invalid_exact_unicode_menu_path");return;
        }
        ++match.count;
        if(end<intent&&end+1==intent){controlError(f,"empty_menu_path_segment");return;}
        cursor=end<intent?end+1:end;
    }
    if(match.count<1){controlError(f,"missing_menu_path");return;}
    HWND owner=nullptr;HMENU menu=nullptr;
    if(!hostMenuResolveOwner(f,argument,&owner,&menu))return;
    hostMenuPathSearch(menu,0,&match);
    if(match.found!=1){
        fprintf(f,"\"ok\":false,\"accepted\":false,\"queued\":false,\"effect_verified\":false,"
                  "\"error\":\"exact_menu_path_missing_or_ambiguous\",\"matches\":%d}",match.found);return;
    }
    if(match.popup||(match.type&MFT_SEPARATOR)||match.id==0||match.id>65535){
        controlError(f,"menu_path_is_not_an_invokable_leaf");return;
    }
    if(!hostMenuPrepareLifecyclePost(f,owner,match.labels[match.count-1],intentValue))return;
    SetLastError(0);
    bool posted=PostMessageW(owner,WM_COMMAND,MAKEWPARAM((WORD)match.id,0),0)!=FALSE;
    DWORD error=posted?0:GetLastError();
    fprintf(f,"\"ok\":%s,\"accepted\":%s,\"queued\":%s,\"completed\":false,\"effect_verified\":false,"
              "\"route\":\"fresh_exact_native_menu_path\",\"slot\":%u,\"raw_state\":%u,"
              "\"owner\":\"%p\",\"owner_is_unicode\":%s,\"request\":%llu,\"post_error\":%lu,\"path\":[",
            posted?"true":"false",posted?"true":"false",posted?"true":"false",match.id,match.state,
            (void*)owner,IsWindowUnicode(owner)?"true":"false",requestId,(unsigned long)error);
    for(int i=0;i<match.count;++i){if(i)fputc(',',f);hostMenuEmitText(f,match.labels[i]);}
    fputs("],\"intent\":",f);jsonString(f,intentValue);
    fputs(",\"observe\":\"inspect dialogs and the intended domain or file/process effect separately\"}",f);
}

