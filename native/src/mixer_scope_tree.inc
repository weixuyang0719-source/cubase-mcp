#include "bridge-collection-ceiling.hpp"
// The mixer's scope tree, and which parameter names resolve under each scope.
// Include after channel_parameters.inc (parameter, emitScopeName's emitter deps) and
// plugins-v2/controller_readonly.inc. Call on the host UI thread.
// The `channels` owner is borrowed: the caller keeps the mixer alive and releases it.
//
// Wire format (no spaces, because the mailbox reads one whitespace-delimited token; `:` ends the
// section list, `,` separates entries, and `_` inside a candidate means `:` so a composite key
// like `instrument:effectType` is expressible at all):
//
//   inspect_mixer_scopes                                    read only: scope names + child counts
//   inspect_mixer_scopes:names=a,b,c                         read only: + which names resolve
//   inspect_mixer_scopes:skip=a,b                            read only: omit those child WALKS
//   inspect_mixer_scopes:depth=N                             read only: N=0 suppresses the walk
//   inspect_mixer_scopes:serial=S                            read only: one channel only
//   inspect_mixer_scopes:channel=1                           read only: ask the CHANNEL node only
//
// Only slots this repository already calls live are used: 3 (node name), 8 (parameter by name),
// 10 (child count), 11 (child by index), 17 (display formatter). Nothing here writes, edits or sets.
//
// Why the budget exists and why `skip=` is not cosmetic: `Inserts` holds 16 empty `Slot` children at
// 96 bytes each = 2685 against an 1800-byte channel budget, so it alone stops the walk at scope 3
// of 11 and the scopes that carry the instrument are never printed -- reported only as
// `scopes_capped`, which reads like "this channel has nothing else". Measured, see
// instrument-slot-key-found.md.
#define SCOPE_TREE_MAX_DEPTH 5
#define SCOPE_TREE_CHILD_CAP 32
#define SCOPE_TREE_CHANNEL_BUDGET 1800
#define SCOPE_TREE_TOTAL_BUDGET 5200
#define SCOPE_TREE_CANDIDATE_CAP 24
#define SCOPE_TREE_NAME_CAP 48

// ASCII-only and JSON-safe. A node name is a label the user typed, so it is neither trusted nor
// assumed UTF-8: a byte outside the safe set becomes '?'. channelName() decodes a name PARAMETER to
// UTF-8 and is used where a channel label is reported; a scope node's slot-3 name is a narrow string.
static void emitScopeName(FILE* f,const char* text){
    fputc('"',f);
    for(int i=0;text&&text[i]&&i<SCOPE_TREE_NAME_CAP;++i){unsigned char c=(unsigned char)text[i];
        if(c=='"'||c=='\\'){fputc('\\',f);fputc((char)c,f);}else if(c<32||c>126)fputc('?',f);else fputc((char)c,f);}
    fputc('"',f);
}

// A scope node's child list to `depth` levels, capped per node and in total. `budget` is spent as
// text is emitted so a deep tree cannot exceed what the mailbox carries; running out reports
// `truncated` rather than cutting silently.
//
// THE COMMA IS PAID FOR BEFORE IT IS WRITTEN, and that is the whole reason `SCOPE_TREE_NODE_COST` exists.
// The loop used to guard on `*budget>0`, emit the comma, THEN subtract the cost and recurse -- and the
// callee's first line returns when `*budget<=0`. So a budget of 1..47 passed the guard, was spent to a
// negative number, and the callee wrote NOTHING after a comma that had already been printed:
//
//     ...,"children_capped":0},]           <- invalid JSON
//
// Measured twice by two independent agents. It is worth naming what it looks like from outside: the
// client cannot parse the reply, and a parse failure reported as a timeout reads exactly like a host that
// never answered. One agent recovered the real measurement by hand from the raw file with trailing commas
// stripped. A generator that can emit a dangling comma is the same defect class as the census body that
// was spliced into a response stream, and both were paid for.
static const int SCOPE_TREE_NODE_COST=48;
static void emitScopeNode(FILE* f,void* node,int depth,int* budget,int* nodes){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    if(depth<0||*budget<=0)return;
    int children=slot<Count>(node,10)(node);
    if(children<0||children>4096)children=0;
    fprintf(f,"{\"kind\":");emitScopeName(f,slot<Name>(node,3)(node));
    fprintf(f,",\"child_count\":%d",children);
    // `children_capped` follows the array with an UNCONDITIONAL comma, and both halves matter: a
    // conditional comma emits `"children":[],"children_capped":5` when the budget ends before a
    // node's first child -- the usual case for `Inserts` -- and a strict parser then rejects the
    // WHOLE reply, which is how a real measurement had to be recovered by hand from the raw file
    // with trailing commas stripped. The count is what was NOT emitted, computed from `emitted`
    // rather than predicted, because the budget ends the loop before the cap does.
    if(depth>0&&children>0){
        fputs(",\"children\":[",f);int emitted=0;
        // `*budget>SCOPE_TREE_NODE_COST`, not `*budget>0`: after the subtraction below the callee must
        // still find a positive budget, or it returns without writing and leaves the comma orphaned.
        for(int i=0;i<children&&emitted<SCOPE_TREE_CHILD_CAP&&*budget>SCOPE_TREE_NODE_COST;++i){
            void* child=slot<Child>(node,11)(node,i);if(!child)continue;
            if(emitted++)fputc(',',f);++*nodes;*budget-=SCOPE_TREE_NODE_COST;
            emitScopeNode(f,child,depth-1,budget,nodes);}
        fputc(']',f);fprintf(f,",\"children_capped\":%d",children-emitted);
    }else{fputs(",\"children_capped\":0",f);}
    fputc('}',f);
}

// Which of the offered candidate names resolve under this node, and what the host renders
// for them. Read-only: `parameter()` and the slot-17 formatter are the same two calls the
// mapped sweep makes for all 131 of its rows.
//
// The candidate list is a pointer to a fixed-size row (`char (*)[N]`), not `char**`: the
// names are stored inline in one 2D array, and `char**` would not accept it. That is a
// compile-time property, not a design choice.
static void emitScopeCandidates(FILE* f,void* node,
                                const char (*candidates)[SCOPE_TREE_NAME_CAP+1],
                                int candidateCount,int* budget){
    using Get=float(*)(void*);
    fputs("[",f);int emitted=0;
    for(int i=0;i<candidateCount&&*budget>0;++i){
        BridgeUnknown* p=parameter(node,candidates[i]);if(!p)continue;
        wchar_t display[256]={};int32_t capacity=256;
        slot<void(*)(void*,wchar_t*,int32_t*)>(p,17)(p,display,&capacity);display[255]=0;
        float raw=slot<Get>(p,28)(p);char utf8[1024]={};
        WideCharToMultiByte(CP_UTF8,0,display,-1,utf8,1024,nullptr,nullptr);p->release();
        if(emitted++)fputc(',',f);
        fputs("{\"key\":",f);emitScopeName(f,candidates[i]);
        fputs(",\"display\":",f);emitUtf8(f,utf8);
        if(_finite(raw))fprintf(f,",\"raw\":%.9g",(double)raw);
        fputc('}',f);*budget-=64;
    }
    fputc(']',f);
}

// Every scope node of one channel, each annotated with the candidate names that resolve on it
// directly. A candidate that resolves on the channel but not on a scope is not a contradiction:
// the map is per node.
static void emitChannelScopes(FILE* f,void* channel,
                              const char (*candidates)[SCOPE_TREE_NAME_CAP+1],int candidateCount,
                              int depth,int* budget,
                              const char (*skip)[SCOPE_TREE_NAME_CAP+1],int skipCount){
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);using Name=const char*(*)(void*);
    int children=slot<Count>(channel,10)(channel);
    if(children<0||children>4096)children=0;
    fprintf(f,"\"child_count\":%d,\"scopes\":[",children);
    int emitted=0;
    for(int i=0;i<children&&*budget>0;++i){
        void* child=slot<Child>(channel,11)(channel,i);if(!child)continue;
        if(emitted++)fputc(',',f);
        fputs("{\"index\":",f);fprintf(f,"%d,\"name\":",i);
        emitScopeName(f,slot<Name>(child,3)(child));
        fputs(",\"candidates\":",f);
        emitScopeCandidates(f,child,candidates,candidateCount,budget);
        fputs(",\"node\":",f);
        int nodes=1;bool skipped=false;
        const char* childName=slot<Name>(child,3)(child);
        for(int s=0;childName&&s<skipCount;++s){if(!strcmp(childName,skip[s])){skipped=true;break;}}
        if(skipped){
            // The NAME and child_count survive; only the expensive child walk is dropped. One
            // scope can otherwise hide the whole channel: `Inserts` holds 16 empty `Slot` children
            // at 96 bytes each = 2685 against the 1800-byte channel budget, so the scopes that
            // carry the instrument (`Slot`, `MidiChannel`) were never printed and all that came
            // back was `scopes_capped=7`, which reads like "this channel has nothing else".
            fputs("{\"kind\":",f);emitScopeName(f,childName);
            int childChildren=slot<Count>(child,10)(child);
            if(childChildren<0||childChildren>4096)childChildren=0;
            fprintf(f,",\"child_count\":%d,\"node_omitted\":\"skip\"}",childChildren);
            *budget-=48;
        }else{emitScopeNode(f,child,depth,budget,&nodes);}
        fputc('}',f);*budget-=64;
    }
    fputc(']',f);
    if(emitted<children)fprintf(f,",\"scopes_capped\":%d",children-emitted);
}

// `names=a,b,c` / `skip=a,b` / `depth=n` / `serial=<n>` / `channel=1`. Candidate names are copied
// and validated against the same charset a key uses, so nothing reaches the host lookup that could
// not have been written as a key.
//
// `_` IN A CANDIDATE MEANS `:`, and that is the fix for a defect that made a whole family of keys
// untestable rather than a convenience: the parser used to terminate a candidate at `:` as well as
// at `,` on the grounds that the section markers are introduced by a colon, but real parameter keys
// CONTAIN colons (`insert_plugin` writes `inserts:slot1:effectType`), so every composite key was cut
// to its first segment. Measured on a live instrument channel: 14 of 15 candidates never reached the
// host, and `instrument:effectType` could not have registered a hit whether or not it is real. So
// the wire says `instrument_effectType` and the host is asked for `instrument:effectType`. A literal
// underscore in a key is unreachable this way -- a stated limitation, and no key here uses one.
static int scopeTreeCandidates(const char* op,char (*names)[SCOPE_TREE_NAME_CAP+1],int capacity){
    const char* marker=strstr(op,"names=");if(!marker)return 0;marker+=6;
    int count=0;
    while(*marker&&count<capacity){
        const char* end=marker;
        // Only `,` separates candidates; `:` still ends the LIST so a following `depth=` marker
        // cannot be swallowed into the last candidate.
        while(*end&&*end!=','&&*end!=':')++end;
        size_t length=(size_t)(end-marker);
        if(length>0&&length<=SCOPE_TREE_NAME_CAP){
            memcpy(names[count],marker,length);names[count][length]=0;
            for(size_t index=0;index<length;++index){if(names[count][index]=='_')names[count][index]=':';}
            if(parameterKeyLooksSafe(names[count]))++count;
        }
        if(*end!=',')break;
        marker=end+1;
    }
    return count;
}

static int scopeTreeDepth(const char* op){
    const char* marker=strstr(op,"depth=");
    if(!marker)return 2;
    int value=atoi(marker+6);
    if(value<0)value=0;
    if(value>SCOPE_TREE_MAX_DEPTH)value=SCOPE_TREE_MAX_DEPTH;
    return value;
}

static int scopeTreeSerial(const char* op){
    const char* marker=strstr(op,"serial=");
    if(!marker)return 0;
    int value=atoi(marker+7);
    return value>0?value:0;
}

// `channel=1`: offer the candidates on the CHANNEL node itself, and do nothing else.
//
// This is the cheapest possible question and it is the one that decides the whole route. Codex's
// effect key `inserts:slotN:effectType` resolves through `parameterInScope`, whose DIRECT lookup
// runs FIRST -- so the question "does this channel expose a parameter by this name" has to be
// answered on the channel node, not on a child scope. Walking every scope to ask it spends the
// budget on nodes that cannot answer, and `Inserts` alone can consume it before the node of
// interest is reached at all.
static bool scopeTreeChannelOnly(const char* op){
    const char* marker=strstr(op,"channel=");
    return marker&&marker[8]=='1';
}

// `skip=a,b` / `skip=a`: scope names whose CHILD WALK is omitted while their name, index and
// child_count are still reported. Same separator rules as `names=` (`:` ends the list, `,`
// separates), so it must also be the LAST section on the wire.
//
// This exists because of a measured failure, not for convenience. `emitChannelScopes` spends one
// budget on both the scope list and the nested walk, and on an instrument channel the `Inserts`
// scope alone (16 empty `Slot` children, ~112 bytes each) exhausted the 1800-byte channel budget
// before `Slot` and `MidiChannel` -- the two scopes that carry the instrument -- were reached.
// The reply said `scopes_capped=7` and looked like "this channel has nothing else".
static int scopeTreeSkip(const char* op,char (*names)[SCOPE_TREE_NAME_CAP+1],int capacity){
    const char* marker=strstr(op,"skip=");
    if(!marker)return 0;
    marker+=5;
    int count=0;
    while(*marker&&count<capacity){
        const char* end=marker;
        while(*end&&*end!=','&&*end!=':')++end;
        size_t length=(size_t)(end-marker);
        if(length>0&&length<=SCOPE_TREE_NAME_CAP){
            memcpy(names[count],marker,length);names[count][length]=0;
            ++count;
        }
        if(*end!=',')break;
        marker=end+1;
    }
    return count;
}

#include <climits>
#include <unordered_set>
// D102. A single channel-only observation for a set of existing serials.
// Never interpret an invalid or empty group as an unfiltered request. The
// original single-channel, all-channel and child-walk paths remain untouched.
static bool scopeSerialGroup(const char* p,std::unordered_set<int>& serials) {
    for (;;) {
        if(*p<'1'||*p>'9')return false;
        int value=0;
        do {
            const int digit=*p-'0';
            if(value>(INT_MAX-digit)/10)return false;
            value=value*10+digit;
            ++p;
        } while(*p>='0'&&*p<='9');
        if(!serials.insert(value).second)return false;
        if(*p!=',')return !strncmp(p,":channel=1:names=",17)&&p[17]&&!strchr(p+17,':');
        ++p;
    }
}
static void inspectMixerScopes(FILE* f,void* channels,const char* op){
    constexpr const char* prefix="inspect_mixer_scopes:serials=";
    const bool grouped=!strncmp(op,prefix,(sizeof("inspect_mixer_scopes:serials=")-1));
    std::unordered_set<int> serials;
    if(grouped){
        try {
            if(!scopeSerialGroup(op+(sizeof("inspect_mixer_scopes:serials=")-1),serials)){
                controlError(f,"invalid_channel_serial_group");return;
            }
        } catch(const std::bad_alloc&) {
            controlError(f,"channel_group_allocation_failed");return;
        }
    }
    using Count=int32_t(*)(void*);using Child=void*(*)(void*,int32_t);
    int n=slot<Count>(channels,10)(channels);
    if(n<0||n>bridge_ceiling::kMixerChannels){controlError(f,"channel_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_CHANNELS_TEXT);return;}
    static char candidates[SCOPE_TREE_CANDIDATE_CAP][SCOPE_TREE_NAME_CAP+1];
    int candidateCount=scopeTreeCandidates(op,candidates,SCOPE_TREE_CANDIDATE_CAP);
    int depth=scopeTreeDepth(op);
    int onlySerial=grouped?0:scopeTreeSerial(op);
    static char skips[SCOPE_TREE_CANDIDATE_CAP][SCOPE_TREE_NAME_CAP+1];
    int skipCount=scopeTreeSkip(op,skips,SCOPE_TREE_CANDIDATE_CAP);
    bool channelOnly=scopeTreeChannelOnly(op);
    int budget=SCOPE_TREE_TOTAL_BUDGET;
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"channel_child_scopes\"",f);
    if(grouped)fputs(",\"group_selected\":true",f);
    fprintf(f,",\"depth\":%d,\"candidate_count\":%d,\"candidates_are_partial\":true",depth,candidateCount);
    fputs(",\"candidates\":[",f);
    for(int i=0;i<candidateCount;++i){if(i)fputc(',',f);emitScopeName(f,candidates[i]);}
    fputs("],\"skipped\":[",f);
    for(int i=0;i<skipCount;++i){if(i)fputc(',',f);emitScopeName(f,skips[i]);}
    fputs("],\"channels\":[",f);
    int emitted=0,truncated=0;
    for(int i=0;i<n;++i){
        void* channel=slot<Child>(channels,11)(channels,i);
        if(!channel)continue;
        int handle=handleFor(channel);
        int serial=handle>=0?(int)channelHandles[handle].serial:0;
        if(onlySerial&&serial!=onlySerial)continue;
        if(grouped&&!serials.count(serial))continue;
        if(budget<=0){++truncated;continue;}
        char label[1024]={};bool named=channelName(channel,label,1024);
        if(emitted++)fputc(',',f);
        fprintf(f,"{\"channel_index\":%d,\"serial\":%d,\"name\":",i,serial);
        if(named)emitUtf8(f,label);else fputs("null",f);
        fputc(',',f);
        int channelBudget=SCOPE_TREE_CHANNEL_BUDGET;
        if(channelBudget>budget)channelBudget=budget;
        // Charge only the available slice on grouped requests. At the fifth
        // channel the remaining budget is below the normal per-channel cap.
        const int granted=grouped?channelBudget:SCOPE_TREE_CHANNEL_BUDGET;
        if(channelOnly){
            // Only the channel node is asked, so no scope can spend the budget first. A hit here
            // means the key resolves DIRECTLY, which is the same lookup shape `insert_plugin`
            // relies on for `inserts:slotN:effectType`.
            fputs("\"channel_candidates\":",f);
            emitScopeCandidates(f,channel,candidates,candidateCount,&channelBudget);
            fputs(",\"channel_only\":true}",f);
        }else{
            emitChannelScopes(f,channel,candidates,candidateCount,depth,&channelBudget,skips,skipCount);
            fputc('}',f);
        }
        budget-=granted-channelBudget;
    }
    fprintf(f,"],\"truncated\":%s}",(truncated||budget<=0)?"true":"false");
}
