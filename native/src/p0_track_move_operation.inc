#include "bridge-edit-ambient.hpp"
#include "p0_track_move_profile.hpp"
#include <charconv>
#include <unordered_map>
#include <unordered_set>

namespace p0_track_move {
using namespace p0_track_rename;
using Refs = std::vector<uintptr_t>;

struct Request {
    Identity project;
    Refs tracks;
    uintptr_t folder = 0;
    uintptr_t before = 0;
};

static bool reference(std::string_view text, uintptr_t& out) {
    const auto result = std::from_chars(text.data(), text.data()+text.size(), out, 16);
    return result.ec == std::errc{} && result.ptr == text.data()+text.size() &&
        (text.size()==1 || text.front()!='0');
}

static bool parse(const char* argument, Request& request, bool move) {
    if (!parseScope(argument,request.project)) return false;
    std::string_view wire(argument);
    constexpr std::string_view trackTag = "track_refs=";
    constexpr std::string_view folderTag = ":folder_ref=";
    constexpr std::string_view beforeTag = ":before_ref=";
    if (wire.substr(0,trackTag.size())!=trackTag) return false;
    wire.remove_prefix(trackTag.size());
    const auto suffix = wire.find(':');
    auto tracks = wire.substr(0,suffix);
    wire = suffix==wire.npos ? std::string_view{} : wire.substr(suffix);
    std::unordered_set<uintptr_t> unique;
    for (;;) {
        const auto bar=tracks.find('|');
        uintptr_t ref=0;
        if (!reference(tracks.substr(0,bar),ref) || !ref || !unique.insert(ref).second) return false;
        request.tracks.push_back(ref);
        if (bar==tracks.npos) break;
        tracks.remove_prefix(bar+1);
    }
    if (move) {
        if (wire.substr(0,folderTag.size())!=folderTag) return false;
        wire.remove_prefix(folderTag.size());
        const auto rest=wire.find(':');
        if (!reference(wire.substr(0,rest),request.folder)) return false;
        wire=rest==wire.npos ? std::string_view{} : wire.substr(rest);
    }
    if (wire.empty()) return true;
    if (wire.substr(0,beforeTag.size())!=beforeTag) return false;
    return reference(wire.substr(beforeTag.size()),request.before) && request.before;
}

struct Step { uintptr_t track; int index; };

static bool containsWithin(const Tree& tree, uintptr_t node, uintptr_t ancestor) {
    while (node) {
        if (node==ancestor) return true;
        auto* parent=find(tree,node);
        if (!parent) return false;
        node=parent->parent;
    }
    return false;
}

static bool isDevFolderPrimary(uintptr_t primary, const unsigned char* image) {
    if (!primary || !image || !vtableMatches(reinterpret_cast<BridgeUnknown*>(primary), image + kFolderPrimaryVTRva)) return false;
    return reinterpret_cast<bool(*)(void*)>(const_cast<unsigned char*>(image) + kDevFolderCheckRva)(reinterpret_cast<void*>(primary));
}

static bool movableTrackNode(const project_track_tree::Node& node, const unsigned char* image,
                             bool move, uintptr_t destination, uintptr_t rootId) {
    if (!node.track) return false;
    if (node.type.verified) {
        if (move && destination != rootId && node.type.type &&
            !strcmp(node.type.type->kind, "native_folder_track") &&
            isDevFolderPrimary(node.type.primary, image)) {
            return false; // Never nest Cubase's built-in 'DevF' system folders inside another folder.
        }
        return true;
    }
    if (!image || node.id < 0x20) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(image);
    const uintptr_t primary = node.id - 0x20;
    for (const auto& entry : kExtraMovableTracks) {
        if (node.vt != base + entry.genericVT) continue;
        uintptr_t primaryVt = 0;
        if (!nativeWindowContextRead(primary, &primaryVt, sizeof(primaryVt)) ||
            primaryVt != base + entry.primaryVT) {
            return false;
        }
        if (entry.isDeviceTrack) {
            int32_t role = 0;
            if (!nativeWindowContextRead(primary + 0x1b0, &role, sizeof(role))) return false;
            return role == kDeviceRoleGroup || role == kDeviceRoleFx || role == kDeviceRoleVca;
        }
        return true;
    }
    return false;
}

static bool positionPlan(const Tree& before, const Request& request, bool move, const unsigned char* image,
                         uintptr_t& destination, std::vector<Step>& steps, Tree& expected) {
    if (!before.complete || before.nodes.empty() || request.tracks.empty()) return false;
    const auto* first=find(before,request.tracks.front());
    if (!first || !first->track) return false;
    const uintptr_t rootId = before.nodes.front().id;
    destination=move ? (request.folder ? request.folder : rootId) : first->parent;
    const auto* parent=find(before,destination);
    if (!parent || (parent->parent && (!parent->track || !parent->type.verified ||
                        strcmp(parent->type.type->kind,"native_folder_track") ||
                        (move && isDevFolderPrimary(parent->type.primary, image))))) return false;
    if (request.before) {
        const auto* anchor=find(before,request.before);
        if (!anchor || !anchor->track || anchor->parent!=destination) return false;
    }
    std::unordered_set<uintptr_t> selected(request.tracks.begin(),request.tracks.end());
    if (selected.count(request.before)) return false;
    std::unordered_map<uintptr_t,std::vector<size_t>> children;
    for (size_t i=1;i<before.nodes.size();++i) children[before.nodes[i].parent].push_back(i);
    auto& target=children[destination];
    for (uintptr_t ref:request.tracks) {
        const auto* node=find(before,ref);
        if (!node || !movableTrackNode(*node, image, move, destination, rootId) || (!move && node->parent!=destination) ||
            containsWithin(before,destination,ref)) return false;
        for (auto ancestor=node->parent;ancestor;) {
            if (selected.count(ancestor)) return false;
            const auto* row=find(before,ancestor);
            if (!row) return false;
            ancestor=row->parent;
        }
        auto& source=children[node->parent];
        const size_t original=static_cast<size_t>(node-before.nodes.data());
        const auto item=std::find(source.begin(),source.end(),original);
        if (item==source.end()) return false;
        const auto originalIndex=item-source.begin();
        source.erase(item);
        const auto anchor=std::find_if(target.begin(),target.end(),[&](size_t row){
            return before.nodes[row].id==request.before;
        });
        const auto newIndex=anchor-target.begin();
        if (newIndex>INT_MAX) return false;
        target.insert(anchor,original);
        if (node->parent!=destination || originalIndex!=newIndex) steps.push_back({ref,(int)newIndex});
    }
    expected=before;
    expected.nodes.clear();
    expected.nodes.reserve(before.nodes.size());
    expected.nodes.push_back(before.nodes.front());
    struct Cursor { const std::vector<size_t>* rows; size_t next; size_t parent; };
    std::vector<Cursor> stack{{&children[before.nodes.front().id],0,0}};
    while (!stack.empty()) {
        auto& cursor=stack.back();
        if (cursor.next==cursor.rows->size()) { stack.pop_back(); continue; }
        auto node=before.nodes[(*cursor.rows)[cursor.next]];
        const auto& owner=expected.nodes[cursor.parent];
        node.parent=owner.id;
        node.path=owner.path;
        node.path.push_back(static_cast<unsigned>(cursor.next++));
        expected.nodes.push_back(std::move(node));
        const auto nested=children.find(expected.nodes.back().id);
        if (nested!=children.end() && !nested->second.empty())
            stack.push_back({&nested->second,0,expected.nodes.size()-1});
    }
    return expected.nodes.size()==before.nodes.size();
}

static Ref parentEditContext(BridgeUnknown* project,const Tree& tree,uintptr_t id,const unsigned char* image) {
    if (id==tree.nodes.front().id) {
        if (!slotMatches(project,16,image+0x31c6400)) return {};
        Ref context(slot<Context>(project,16)(project,nullptr));
        if (!parentContext(context.get(),(uintptr_t)project-0x98,image)) return {};
        return context;
    }
    auto target=resolve(project,tree,id,image);
    if (!target.event || !target.parent || !vtableMatches(target.event.get(),image+0x61e5e68)) return {};
    Ref raw(normalLeftPrimary(target.event.get(),image));
    if (!raw || !vtableMatches(raw.get(),image+0x61e59a8)) return {};
    Ref context(slot<Context>(target.parent.get(),3)(target.parent.get(),raw.get()));
    if (!parentContext(context.get(),(uintptr_t)raw.get(),image)) return {};
    return context;
}

struct Receipt {
    Identity identity;
    unsigned long long request=0;
    Ref project, prior, entry;
    void* history=nullptr;
    wchar_t label[96]{};
    Tree before, after;
    bool observed=false, verified=false, undoAttempted=false;
};
static Receipt pendingMove;
// Build 41 (live d38 A): listed in the pending inventory and retirable like every other family (bridge stop,
// transaction retirement, closed-project release).
static unsigned long long pendingSerial() { return pendingMove.request; }
static void cleanup() { pendingMove = {}; }

enum class Finish { Retain, Undo, Acknowledge };
static void finish(FILE* reply,const char* request,Finish action) {
    Identity identity;
    unsigned long long mutation=0;
    auto& receipt=pendingMove;
    const bool acknowledge=action==Finish::Acknowledge;
    if (!parseControl(request,identity,mutation,acknowledge ? Control::Acknowledge : Control::Retain) ||
        identity.pid!=GetCurrentProcessId() || GetCurrentThreadId()!=bridgeThread || !receipt.project ||
        identity.root!=receipt.identity.root || mutation!=receipt.request || !tnSame(receipt.project.get())) {
        refuse(reply,"matching_track_move_receipt_and_active_project_required");return;
    }
    if (action==Finish::Retain || acknowledge) {
        if (acknowledge ? (receipt.verified && !receipt.undoAttempted) : (!receipt.verified || receipt.undoAttempted)) {
            refuse(reply,"track_move_receipt_state_does_not_allow_requested_close");return;
        }
        receipt={};
        fprintf(reply,"\"ok\":true,\"receipt_released\":true,\"native_undo_called\":false,"
                      "\"unknown_effect_acknowledged\":%s}",acknowledge?"true":"false");
        return;
    }
    auto project=receipt.project.get();
    if (!receipt.observed || !receipt.entry || receipt.undoAttempted ||
        !exactHistory(project,receipt.history,receipt.entry.get()) ||
        !ownedHistoryLabel(receipt.entry.get(),receipt.label) ||
        !project_track_tree::same(receipt.after,project_track_tree::captureTracksIteratively(project))) {
        refuse(reply,"track_move_native_undo_ownership_or_tree_changed");return;
    }
    receipt.undoAttempted=true;
    const bool called=bridge_edit::step<Flag>(receipt.history,5);
    const bool restored=called && exactHistory(project,receipt.history,receipt.prior.get(),receipt.entry.get(),true) &&
        project_track_tree::same(receipt.before,project_track_tree::captureTracksIteratively(project));
    if (restored) receipt={};
    fprintf(reply,"\"ok\":%s,\"native_undo_called\":true,\"restored_before\":%s,\"receipt_released\":%s}",
            restored?"true":"false",restored?"true":"false",restored?"true":"false");
}

static void run(FILE* reply,unsigned long long id,const char* argument,bool move) try {
    Request request;
    const auto* image=(const unsigned char*)GetModuleHandleW(nullptr);
    if (!id || !parse(argument,request,move) || request.project.pid!=GetCurrentProcessId() ||
        GetCurrentThreadId()!=bridgeThread || pendingMove.request || !liveBroker || !exactBuild(image)) {
        refuse(reply,"qualified_project_track_move_and_unresolved_receipt_check_required");return;
    }
    Ref project(currentProjectOwned());
    if ((uintptr_t)project.get()!=request.project.root) {refuse(reply,"active_project_changed");return;}
    const char* error=nullptr;
    auto* history=checkedProjectHistory(project.get(),&error);
    if (!history || !partLengthHistoryTransitionBinary(history)) {refuse(reply,"native_history_required");return;}
    auto* previous=bridge_edit::top<Entry>(history);
    auto* redo=bridge_edit::redo<Entry>(history);
    Ref previousRef(previous ? partLengthRetainHistoryEntry(previous) : nullptr);
    auto before=project_track_tree::captureTracksIteratively(project.get());
    Tree expected;
    uintptr_t destination=0;
    std::vector<Step> steps;
    if ((previous && !previousRef) || !exactHistory(project.get(),history,previous,redo,true) ||
        !positionPlan(before,request,move,image,destination,steps,expected)) {
        refuse(reply,"known_track_subtrees_and_valid_insertion_point_required");return;
    }
    if (project_track_tree::same(before,expected)) {
        fputs("\"ok\":true,\"submitted\":false,\"changed\":false}",reply);return;
    }
    auto context=parentEditContext(project.get(),before,destination,image);
    if (!context) {refuse(reply,"exact_project_or_folder_collection_context_required");return;}

    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using Mode=Result(*)(void*,int);
    using StageMove=Result(*)(void*,void*,void*,int);
    using Submit=void(*)(void*,void*,const wchar_t*);
    BridgeUnknown* raw=nullptr;
    const auto status=slot<Lookup>(liveBroker,3)(liveBroker,editAggregateID,(void**)&raw);
    Ref edit(raw);
    if (status!=OK || !edit || !vtableMatches(edit.get(),image+0x61d3c30) ||
        !slotMatches(edit.get(),3,image+0x31838a0) || !slotMatches(edit.get(),4,image+0x31838d0) ||
        !slotMatches(edit.get(),8,image+0x3184060) || slot<Mode>(edit.get(),3)(edit.get(),0)!=OK ||
        !midiNoteTimeEditModeZero(edit.get(),image)) {
        refuse(reply,"mode_zero_native_track_move_aggregate_required");return;
    }
    std::vector<Ref> held;
    held.reserve(steps.size());
    for (const auto& step:steps) {
        auto target=resolve(project.get(),before,step.track,image);
        Ref member(normalLeftPrimary(target.event.get(),image));
        Ref parent(normalLeftPrimary(target.parent.get(),image));
        void* collection=nullptr;
        using Collection=void*(*)(void*);
        if (!target.event || !member || !parent || !slotMatches(member.get(),0x258/8,image+0x31a6a10) ||
            !nativePointerAt(parent.get(),0x30,&collection) || !collection ||
            slot<Collection>(member.get(),0x258/8)(member.get())!=collection ||
            slot<StageMove>(edit.get(),8)(edit.get(),context.get(),target.event.get(),step.index)!=OK) {
            refuse(reply,"native_track_move_stage_failed");return;
        }
        held.push_back(std::move(target.event));
    }
    if (!midiNoteTimeEditModeZero(edit.get(),image) ||
        !exactHistory(project.get(),history,previous,redo,true) ||
        !project_track_tree::same(before,project_track_tree::captureTracksIteratively(project.get()))) {
        refuse(reply,"before_track_tree_changed_before_submit");return;
    }
    auto& receipt=pendingMove;
    receipt.identity=request.project;
    receipt.request=id;
    receipt.project=std::move(project);
    receipt.prior=std::move(previousRef);
    receipt.history=history;
    receipt.before=std::move(before);
    swprintf_s(receipt.label,L"Codex move tracks %u %llu",request.project.pid,id);
    bridge_edit::submit(edit.get(),receipt.project.get(),receipt.label);
    if (tnSame(receipt.project.get(),history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        auto top=bridge_edit::top<Entry>(history);
        if (top && top!=previous && ownedHistoryLabel(top,receipt.label))
            receipt.entry.reset(partLengthRetainHistoryEntry(top));
    }
    if (tnSame(receipt.project.get(),history)) {
        receipt.after=project_track_tree::captureTracksIteratively(receipt.project.get());
        receipt.observed=receipt.after.complete;
    }
    receipt.verified=receipt.entry && receipt.observed && project_track_tree::same(expected,receipt.after);
    fprintf(reply,"\"ok\":%s,\"submitted\":true,\"effect_verified\":%s,\"independent_readback\":%s,"
                  "\"mutation_request_id\":%llu,\"staged_moves\":%zu,\"destination_ref\":\"%llx\"}",
        receipt.verified?"true":"false",receipt.verified?"true":"false",receipt.observed?"true":"false",
        id,steps.size(),(unsigned long long)destination);
} catch (const std::bad_alloc&) {
    controlError(reply,"track_move_allocation_failed");
} catch (const std::length_error&) {
    controlError(reply,"track_move_size_unrepresentable");
}
}
