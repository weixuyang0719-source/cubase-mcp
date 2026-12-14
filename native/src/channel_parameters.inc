#include "bridge-collection-ceiling.hpp"
// HostChannelAccess 0x6255: node+0x40 lookup returns an owned parameter interface.
// 0x4cbc: float getter +0xe0. 0x4d60: edit +0x78, float setter +0xe8.
static BridgeUnknown* parameter(void* node,const char* name){
    using Lookup=BridgeUnknown*(*)(void*,const char*);return slot<Lookup>(node,8)(node,name);
}

// ---------------------------------------------------------------------------------------
// SCOPE TRAVERSAL: `Scope[<index>]` on the front of a key.
//
// `parameter()` looks a name up on ONE node, and every mixer control that is not a direct
// child of the channel has therefore been unreachable through the write path: the send
// family lives under a `Sends` node, the sends' pan under a `Panner` node below that, and
// `inspect_mapped_parameters` reaches them only because it walks the child list itself.
//
// A key may now name the path, using ONLY calls this repository has already made live:
// slot 8 (parameter lookup by name, used for all 131 mapped rows), slot 10 (child count)
// and slot 11 (child by index) -- the last two are the ones mapped_parameters.inc and
// describeChannels already use on the same objects. No new slot is called, so no new
// guessed ABI is introduced.
//
//     Sends:0:volume          child of the channel named `Sends`, child 0, key `volume`
//     Sends[0]:Panner:panX    the same, then its `Panner` child, key `panX`
//
// `[n]` is an EXPLICIT index, which is what makes a row addressable that is empty but
// still exists -- a send slot that is switched off is exactly that case. The order is
// NAME FIRST, position second, and that order is not a preference: `mapped_parameters.inc`
// reaches these same scopes by comparing the child's own name (slot 3) and falling back to
// the j-th child, so a traversal that tried positions first would address a different node
// than the reader and the two would disagree about the same control.
//
// Scope names come from the host at runtime, so they are copied into a local buffer and
// re-validated before being handed back to the lookup rather than being passed through as
// caller-controlled text.
// ---------------------------------------------------------------------------------------
#define SCOPE_MAX_DEPTH 6
#define SCOPE_NAME_LIMIT 64
#define SCOPE_MAX_INDEX 255
// Deepest `[i][j]...` run the index syntax will take, so a key made only of brackets cannot
// spend unbounded time in the parser.
#define SCOPE_MAX_INDEX_GROUPS 4

// A key's CHARACTER SET is necessary but not sufficient: every scope segment must be
// `Name` or `Name[digits]`, '[' and ']' must be balanced, and the whole thing must be
// bounded. Enforced here so that the native side and the client can share one definition of
// a well-formed key -- the charset alone accepted `Sends[[[` and left it to be refused later
// with an error about the wrong field.
static bool parameterKeyStructure(const char* key){
    if(!key)return false;
    int groups=0;
    bool open=false;
    for(const char* p=key;*p;++p){
        if(*p=='['){
            if(open)return false;
            if(++groups>SCOPE_MAX_INDEX_GROUPS)return false;
            if(p==key||!(p[-1]>='0'&&p[-1]<='9'||p[-1]==']'
                         ||(p[-1]>='a'&&p[-1]<='z')||(p[-1]>='A'&&p[-1]<='Z')||p[-1]=='_'))return false;
            open=true;
        }else if(*p==']'){
            if(!open)return false;
            if(p[-1]<'0'||p[-1]>'9')return false;
            open=false;
        }else if(open){
            if(*p<'0'||*p>'9')return false;
        }
    }
    return !open;
}

static bool parameterKeyCharset(const char* key,bool allowIndexSyntax){
    if(!key)return false;
    size_t length=strlen(key);
    if(length==0||length>64)return false;
    for(const char* p=key;*p;++p){
        char c=*p;
        bool ok=(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c==':'||c=='_'||c=='-'||c=='.';
        // '[' and ']' exist solely for the `scope[index]` form, so a lookup of a BARE key
        // accepts exactly what it always did and a bracket can never reach the host
        // lookup as part of a name.
        if(allowIndexSyntax&&(c=='['||c==']'))ok=true;
        if(!ok)return false;
    }
    return true;
}
static bool parameterKeyLooksSafe(const char* key){
    return parameterKeyCharset(key,true)&&parameterKeyStructure(key);
}

// Resolve named groups and indexed children; preserve host full-key aliases.
// Uses existing parameter() and slot 3/10/11. Direct full-key host lookup wins.
static bool scopeNodeName(char* output,int capacity,const char* name,size_t length,int index){
    if(!output||capacity<=0||!name||length==0||length>SCOPE_NAME_LIMIT)return false;
    int n=index<0?snprintf(output,(size_t)capacity,"%.*s",(int)length,name)
                 :snprintf(output,(size_t)capacity,"%.*s[%d]",(int)length,name,index);
    return n>0&&n<capacity;
}

// Name[index] means named GROUP, then the group's indexed child. Never a
// positional fallback among the channel's children. This matches mapped reader.
static void* indexedScopeStep(void* current,const char* segment,size_t length,
                              char* canonical,int canonicalCapacity){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
    using Name=const char*(*)(void*);
    if(!current||!segment||length==0||length>SCOPE_NAME_LIMIT)return nullptr;
    char name[SCOPE_NAME_LIMIT+1];memcpy(name,segment,length);name[length]=0;
    char* bracket=strchr(name,'[');int index=-1;
    if(bracket){
        *bracket=0;const char* digits=bracket+1;const char* close=strchr(digits,']');
        if(!close||close[1]||close==digits)return nullptr;
        index=0;
        for(const char* p=digits;p<close;++p){
            if(*p<'0'||*p>'9')return nullptr;
            index=index*10+(*p-'0');if(index>SCOPE_MAX_INDEX)return nullptr;
        }
    }
    const size_t nameLength=strlen(name);if(!nameLength)return nullptr;
    int count=slot<Count>(current,10)(current);if(count<0||count>512)return nullptr;
    void* group=nullptr;
    for(int i=0;i<count;++i){
        void* candidate=slot<Child>(current,11)(current,i);if(!candidate)continue;
        const char* actual=slot<Name>(candidate,3)(candidate);
        if(actual&&!strcmp(actual,name)){group=candidate;break;}
    }
    if(!group)return nullptr;
    void* target=group;
    if(index>=0){
        int slots=slot<Count>(group,10)(group);
        if(slots<0||slots>512||index>=slots)return nullptr;
        target=slot<Child>(group,11)(group,index);if(!target)return nullptr;
    }
    if(!scopeNodeName(canonical,canonicalCapacity,name,nameLength,index))return nullptr;
    return target;
}

static bool appendResolvedScope(char* resolved,int capacity,const char* step){
    if(!resolved)return true;
    if(capacity<=0)return false;
    size_t used=strlen(resolved),length=strlen(step);
    if(used+length+(used?1:0)>=(size_t)capacity)return false;
    if(used)resolved[used++]='.';
    memcpy(resolved+used,step,length+1);return true;
}

static void* nodeForScopes(void* root,const char* scopes,char* resolved,int capacity,int* depth){
    if(resolved&&capacity>0)resolved[0]=0;if(depth)*depth=0;
    if(!root||!scopes||!*scopes)return nullptr;
    void* node=root;const char* cursor=scopes;
    for(int n=0;n<SCOPE_MAX_DEPTH;++n){
        const char* colon=strchr(cursor,':');size_t length=colon?(size_t)(colon-cursor):strlen(cursor);
        char step[SCOPE_NAME_LIMIT+32]={};
        void* next=indexedScopeStep(node,cursor,length,step,sizeof(step));
        if(!next||!appendResolvedScope(resolved,capacity,step))return nullptr;
        node=next;if(depth)*depth=n+1;
        if(!colon)return node;
        cursor=colon+1;if(!*cursor)return nullptr;
    }
    return nullptr; // Do not return a partially resolved over-depth path.
}

static BridgeUnknown* parameterInScope(void* root,const char* key,char* resolved,
                                       int capacity,int* depth){
    if(resolved&&capacity>0)resolved[0]=0;if(depth)*depth=0;
    if(!root||!key||!*key)return nullptr;
    void* node=root;const char* suffix=key;
    for(int n=0;n<=SCOPE_MAX_DEPTH;++n){
        // Preserve channel aliases, including panner:panX and any real indexed
        // full-key alias. A suffix can itself be a literal colon-bearing key.
        BridgeUnknown* direct=parameter(node,suffix);if(direct)return direct;
        if(n==SCOPE_MAX_DEPTH)return nullptr;
        const char* colon=strchr(suffix,':');if(!colon||!colon[1])return nullptr;
        char step[SCOPE_NAME_LIMIT+32]={};
        void* next=indexedScopeStep(node,suffix,(size_t)(colon-suffix),step,sizeof(step));
        if(!next||!appendResolvedScope(resolved,capacity,step))return nullptr;
        node=next;suffix=colon+1;if(depth)*depth=n+1;
    }
    return nullptr;
}

static bool channelName(void* node,char* output,int capacity){
    BridgeUnknown* p=parameter(node,"name");if(!p)return false;
    wchar_t text[256]={};int32_t length=256;
    using String=void(*)(void*,wchar_t*,int32_t*);slot<String>(p,17)(p,text,&length);text[255]=0;
    p->release();return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,-1,output,capacity,nullptr,nullptr)>0;
}
static void emitUtf8(FILE* f,const char* s){
    fputc('"',f);for(int i=0;s&&s[i]&&i<1024;++i){unsigned char c=(unsigned char)s[i];if(c=='"'||c=='\\')fputc('\\',f);if(c<32)fprintf(f,"\\u%04x",c);else fputc(c,f);}fputc('"',f);
}
static bool getVolume(void* channel,float* value){
    BridgeUnknown* p=parameter(channel,"volume");if(!p)return false;
    using Get=float(*)(void*);*value=slot<Get>(p,28)(p);p->release();return _finite(*value)!=0;
}
static void describeChannels(FILE* f,void* channels){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channels,10)(channels);if(n<0||n>bridge_ceiling::kMixerChannels){fputs("\"ok\":false,\"error\":\"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT "\"}",f);return;}
    fputs("\"ok\":true,\"channels\":[",f);int emitted=0;
    for(int i=0;i<n;++i){void* c=slot<Child>(channels,11)(channels,i);if(!c)continue;if(emitted++)fputc(',',f);
        const char* kind=slot<Name>(c,3)(c);char label[1024]={};bool named=channelName(c,label,1024);float volume=0;bool valued=getVolume(c,&volume);
        fprintf(f,"{\"index\":%d,\"kind\":",i);jsonString(f,kind);fputs(",\"name\":",f);if(named)emitUtf8(f,label);else fputs("null",f);
        fputs(",\"volume_raw\":",f);if(valued)fprintf(f,"%.9g",(double)volume);else fputs("null",f);fputc('}',f);
    }fputs("]}",f);
}
static void volumeRoundtrip(FILE* f,void* channels,unsigned long long id){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int n=slot<Count>(channels,10)(channels);void* target=nullptr;int matches=0;
    if(n<0||n>bridge_ceiling::kMixerChannels){fputs("\"ok\":false,\"error\":\"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT "\"}",f);return;}
    for(int i=0;i<n;++i){void* c=slot<Child>(channels,11)(channels,i);if(!c)continue;
        const char* kind=slot<Name>(c,3)(c);if(!kind||strcmp(kind,"AudioChannel"))continue;
        char label[1024]={};if(channelName(c,label,1024)&&!strcmp(label,"LLM_TEST")){target=c;++matches;}}
    if(matches!=1){fputs("\"ok\":false,\"error\":\"require_exactly_one_LLM_TEST_audio_channel\"}",f);return;}
    BridgeUnknown* p=parameter(target,"volume");if(!p){fputs("\"ok\":false,\"error\":\"volume_unavailable\"}",f);return;}
    using Get=float(*)(void*);using Set=void(*)(void*,float,bool);using Edit=void(*)(void*,bool);
    float before=slot<Get>(p,28)(p);
    if(!_finite(before)||before<=0||before>16){p->release();fputs("\"ok\":false,\"error\":\"volume_outside_probe_range\"}",f);return;}
    float desired=before*0.99f;
    FILE* journal=nullptr;
    wchar_t journalPath[1024];swprintf_s(journalPath,L"%lsvolume-roundtrip-journal.jsonl",bridgeDir);
    _wfopen_s(&journal,journalPath,L"ab");
    if(!journal){p->release();fputs("\"ok\":false,\"error\":\"journal_unavailable\"}",f);return;}
    fprintf(journal,"{\"id\":%llu,\"phase\":\"before\",\"track\":\"LLM_TEST\",\"before_raw\":%.9g,\"desired_raw\":%.9g}\n",id,(double)before,(double)desired);fflush(journal);_commit(_fileno(journal));
    slot<Edit>(p,15)(p,true);slot<Set>(p,29)(p,desired,true);float changed=slot<Get>(p,28)(p);
    slot<Set>(p,29)(p,before,true);float restored=slot<Get>(p,28)(p);slot<Edit>(p,15)(p,false);p->release();
    bool restoredOK=restored==before;bool changedOK=fabsf(changed-desired)<0.000001f;
    fprintf(journal,"{\"id\":%llu,\"phase\":\"restored\",\"changed_raw\":%.9g,\"restored_raw\":%.9g,\"restored_exactly\":%s}\n",id,(double)changed,(double)restored,restoredOK?"true":"false");fclose(journal);
    fprintf(f,"\"ok\":%s,\"track\":\"LLM_TEST\",\"before_raw\":%.9g,\"changed_raw\":%.9g,\"restored_raw\":%.9g,\"restored_exactly\":%s,\"undo_verified\":false}",(changedOK&&restoredOK)?"true":"false",(double)before,(double)changed,(double)restored,restoredOK?"true":"false");
}
