#pragma once
#include "p1_master_loudness_bindings_pins.hpp"

namespace p1_master_loudness_bindings {

enum Role : size_t { M, S, I, MMax, SMax, Range, TruePeak, Gate, Enabled, Hold, DisplayScale, Count };
// Matching uses the stock *registry key* strings (internal, non-localized identifiers
// written by the PE at stock_loudness_contract_names) plus the fixed plug-in ParamIDs
// checked in projection::read. Localized UI display names are never consulted.
constexpr std::array<std::string_view,Count> keys{{
    "LoudnessM","LoudnessS","LoudnessI","LoudnessMMax","LoudnessSTMax",
    "LoudnessRange","TruePeak","GateState","LoudnessOn","holdOnStop","LoudnessScaleMode"
}};
constexpr int missing=-1;
constexpr int maxListNodes=64;
// Fifth-round diagnostics: every observe() exit records the exact step and the raw
// value observed there, so a live failure can be classified without guessing.
struct BindingDiagnostics {
    const char* failedStep=nullptr;
    uintptr_t observedRaw=0;      // raw pointer / vtable / count seen at the failing step
    uintptr_t expectedRaw=0;      // expected value for vtable checks (RVA-relative where noted)
    int failedNode=-1;            // list index for a per-node failure
    int listCount=-1;             // native key-list count at big+0x78
    int walkedNodes=0;
    int skippedLabels=0;          // labels skipped (non-ASCII / too long / unreadable / foreign string type)
    int unmatchedLabels=0;        // decodable labels that are not loudness keys (expected, ignored)
    int matchedRoles=0;
    bool effectPresent=false;     // big+0x48 non-null, recorded before the walk
    bool effectVtableQualified=false;
};
struct KeyMap {
    std::array<int,Count> id{};
    uintptr_t effect=0;
    BindingDiagnostics diag{};
    KeyMap() {id.fill(missing);}
};
template<class Read,class V> bool value(Read& rd, uintptr_t base,uintptr_t off,V& v) {
    return base && base<=UINTPTR_MAX-off && rd(base+off,&v,sizeof(v));
}
template<class Read> bool pointer(Read& rd,uintptr_t object,uintptr_t at,uintptr_t expected) {
    uintptr_t raw=0;
    return value(rd,object,at,raw)&&raw==expected;
}
template<class Read> bool binary(Read& rd, uintptr_t base) {
    unsigned char buf[512]{};
    const auto digit=[](char c){return c<='9'?(c-'0'):(c-'a'+10);};
    for(const auto& p:pins) {
        auto n=compat_pins::length(p.hex);
        if(!n || n>sizeof(buf) || !rd(base+p.rva,buf,n))return false;
        if (!n || compat_pins::compare(buf, p.hex, n)) return false;
    }
    return pointer(rd,base+accessTable,0x20,base+0x35fd440) &&
           pointer(rd,base+keyTable,0x58,base+0x34b81d0) &&
           pointer(rd,base+internalEffectTable,0x1d8,base+nativeBinding);
}
// Returns the first role-table mismatch (nullptr when all three match).
template<class Read> const char* roleCheck(Read& rd,uintptr_t image,uintptr_t big,uintptr_t& raw,uintptr_t& expected) {
    const struct {uintptr_t at,table;const char* step;} checks[]={
        {0,primaryTable,"big_meter_primary_vtable_mismatch_or_unreadable"},
        {0x10,accessTable,"big_meter_access_vtable_mismatch_or_unreadable"},
        {0x50,keyTable,"big_meter_key_vtable_mismatch_or_unreadable"}};
    for(const auto& c:checks) {
        raw=0;expected=c.table;
        if(!value(rd,big,c.at,raw) || raw!=image+c.table) {
            if(raw>=image)raw-=image; // report as RVA when it lies above the image base
            return c.step;
        }
    }
    raw=0;expected=0;
    return nullptr;
}
template<class Read> bool role(Read& rd,uintptr_t image,uintptr_t big) {
    uintptr_t raw=0,expected=0;
    return !roleCheck(rd,image,big,raw,expected);
}
enum class Label { Ok, Skip };
// Decodes the stock key string. Any label that cannot be decoded as printable ASCII
// (localized/non-ASCII text, over-long text, unreadable storage, foreign string type)
// is reported as Skip: it can never equal a loudness registry key, so skipping it is
// exact and never fabricates a binding.
template<class Read> Label name(Read& rd,uintptr_t image,uintptr_t node,
                                std::array<char,192>& text,size_t& chars) {
    uintptr_t data=0;
    uint32_t flags=0;
    chars=0;
    if(!pointer(rd,node,8,image+nativeKeyStringTable) ||
       !value(rd,node,0x10,data) || !value(rd,node,0x18,flags))return Label::Skip;
    chars=flags&0x3fffffff;
    if(!chars || !data || chars>=text.size()) {chars=0;return Label::Skip;}
    if(flags&0x40000000) {
        std::array<uint16_t,192> wide{};
        if(!rd(data,wide.data(),(chars+1)*2) || wide[chars]) {chars=0;return Label::Skip;}
        for(size_t i=0;i<chars;++i) {
            if(wide[i]<0x20 || wide[i]>0x7e) {chars=0;return Label::Skip;}
            text[i]=char(wide[i]);
        }
    } else {
        if(!rd(data,text.data(),chars+1) || text[chars]) {chars=0;return Label::Skip;}
        for(size_t i=0;i<chars;++i) if(text[i]<0x20 || text[i]>0x7e) {chars=0;return Label::Skip;}
    }
    return Label::Ok;
}
template<class Read> bool observe(Read& rd,uintptr_t image,uintptr_t big,KeyMap& out) {
    out={};
    auto& d=out.diag;
    auto fail=[&](const char* step,uintptr_t raw=0,int node=-1){
        d.failedStep=step;d.observedRaw=raw;d.failedNode=node;return false;};
    if(const char* step=roleCheck(rd,image,big,d.observedRaw,d.expectedRaw)) {
        d.failedStep=step;return false;
    }
    if(!value(rd,big,0x48,out.effect))return fail("big_meter_effect_slot_unreadable");
    d.effectPresent=out.effect!=0;
    if(!out.effect)return true; // consumer is genuinely unattached; no lookup or creation.
    uintptr_t effectVt=0;
    if(!value(rd,out.effect,0,effectVt) || effectVt!=image+internalEffectTable) {
        d.expectedRaw=internalEffectTable;
        return fail("existing_effect_vtable_mismatch_or_unreadable",effectVt>=image?effectVt-image:effectVt);
    }
    d.effectVtableQualified=true;
    int n=0;
    uintptr_t node=0,tail=0,prior=0;
    if(!value(rd,big,0x78,n))return fail("key_list_count_unreadable");
    d.listCount=n;
    if(n<0||n>maxListNodes)return fail("key_list_count_out_of_range",uintptr_t(uint32_t(n)));
    if(!value(rd,big,0x80,node) || !value(rd,big,0x88,tail))return fail("key_list_head_or_tail_unreadable");
    if(((n==0)!=(!node)) || ((n==0)!=(!tail)))return fail("key_list_head_tail_inconsistent_with_count",node);
    for(int i=0;i<n;++i) {
        int id=-1;
        uintptr_t next=0,back=0;
        size_t chars=0;
        std::array<char,192> label{};
        if(!node)return fail("key_list_node_null_before_count",0,i);
        if(!value(rd,node,0x28,back) || back!=prior)return fail("key_list_back_link_mismatch",back,i);
        if(!value(rd,node,0,next) || !value(rd,node,0x20,id))return fail("key_list_node_unreadable",node,i);
        d.walkedNodes=i+1;
        if(name(rd,image,node,label,chars)==Label::Skip) {
            ++d.skippedLabels;
        } else {
            const std::string_view seen(label.data(),chars);
            bool matched=false;
            for(size_t j=0;j<keys.size();++j) if(seen==keys[j]) {
                matched=true;
                if(id<0 || id>INT32_MAX-int(nativeBindingOffset))
                    return fail("loudness_key_id_out_of_range",uintptr_t(uint32_t(id)),i);
                if(out.id[j]!=missing)return fail("loudness_key_duplicated",uintptr_t(uint32_t(id)),i);
                for(auto previousId:out.id)if(previousId==id)
                    return fail("loudness_key_id_shared_by_two_roles",uintptr_t(uint32_t(id)),i);
                out.id[j]=id;
                ++d.matchedRoles;
            }
            if(!matched)++d.unmatchedLabels;
        }
        prior=node;
        node=next;
    }
    if(node)return fail("key_list_longer_than_count",node);
    if(prior!=tail)return fail("key_list_tail_mismatch",prior);
    int n2=-1;
    if(!value(rd,big,0x78,n2) || n2!=n || !pointer(rd,big,0x88,tail) ||
       !pointer(rd,big,0x48,out.effect) || !role(rd,image,big))
        return fail("key_list_changed_during_walk",uintptr_t(uint32_t(n2)));
    return true;
}
} // namespace p1_master_loudness_bindings
