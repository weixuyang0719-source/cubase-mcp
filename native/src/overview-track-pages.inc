#include "bridge-edit-ambient.hpp"

// Keep only owned C++ values between host callbacks. Rebuild the native
// iterator stack on each request and verify its bookmarked owners/tails.
namespace overview_track_pages {
using Tree = project_track_tree::Frame;
using Node = project_track_tree::Node;
using Ptr = std::unique_ptr<BridgeUnknown, void(*)(BridgeUnknown*)>;
using Entry = void*(*)(void*);
using Flag = bool(*)(void*);
using Iterate = BridgeUnknown*(*)(void*);
using Next = BridgeUnknown*(*)(void*);

static Ptr held(BridgeUnknown* p = nullptr) {
    return Ptr(p, [](BridgeUnknown* obj) { if (obj) obj->release(); });
}
static Ptr generic(BridgeUnknown* obj) {
    BridgeUnknown* result = nullptr;
    if (obj) obj->query(genericEventID, (void**)&result);
    return held(result);
}

struct Revision {
    uintptr_t history = 0, undo = 0, redo = 0;
    int undoState = -1, redoState = -1;
    bool grouped = false;
    bool operator==(const Revision& r) const {
        return history == r.history && undo == r.undo && redo == r.redo &&
               undoState == r.undoState && redoState == r.redoState && grouped == r.grouped;
    }
};

static int historyState(void* entry) {
    return !entry ? -1 : partLengthHistoryEntryState(entry, 1) ? 1 : partLengthHistoryEntryState(entry, 2) ? 2 : 0;
}

static Revision revision(BridgeUnknown* project) {
    const char* ignored = nullptr;
    void* history = checkedProjectHistory(project, &ignored);
    if (!history) return {};
    auto undo = bridge_edit::top<Entry>(history);
    auto redo = bridge_edit::redo<Entry>(history);
    return {(uintptr_t)history, (uintptr_t)undo, (uintptr_t)redo, historyState(undo), historyState(redo),
            bridge_edit::historyBusy(slot<Flag>(history,14)(history))};
}

struct Bookmark {
    size_t owner = 0;
    unsigned next = 0;
    uintptr_t previous = 0;
};

struct Capture {
    unsigned long long id = 0;
    uintptr_t root = 0;
    bool mixer = false;
    Revision version;
    Tree tree;
    std::vector<Bookmark> stack;
};
static Capture pending;

static bool rebuild(const Capture& capture, BridgeUnknown* root, std::vector<Ptr>& iterators) {
    auto owner = generic(root);
    for (const auto& bookmark : capture.stack) {
        if (!owner || (uintptr_t)owner.get() != capture.tree.nodes[bookmark.owner].id) return false;
        auto current = held(slot<Iterate>(owner.get(), 28)(owner.get()));
        if (!current) return false;
        BridgeUnknown* previous = nullptr;
        for (unsigned index = 0; index < bookmark.next; ++index) {
            if (slot<Flag>(current.get(), 4)(current.get())) return false;
            previous = slot<Next>(current.get(), 3)(current.get());
        }
        auto tail = generic(previous);
        if (bookmark.next && (!tail || (uintptr_t)tail.get() != bookmark.previous)) return false;
        owner = std::move(tail);
        iterators.push_back(std::move(current));
    }
    return true;
}

static const char* scan(Capture& capture, std::vector<Ptr>& cursors) {
    const auto begin = bridge_edit::nowUs();
    size_t observed = 0;
    while (!cursors.empty()) {
        if (observed && (observed >= 256 || bridge_edit::nowUs() - begin >= 6000)) break;
        auto& mark = capture.stack.back();
        auto* iterator = cursors.back().get();
        if (slot<Flag>(iterator,4)(iterator)) {
            cursors.pop_back();
            capture.stack.pop_back();
            continue;
        }
        if (mark.next >= bridge_ceiling::kChildrenPerNode || capture.tree.nodes.size() >= bridge_ceiling::kProjectNodes)
            return "overview_track_tree_exceeds_existing_memory_ceiling";
        auto child = generic(slot<Next>(iterator,3)(iterator));
        if (!child || !capture.tree.seen.insert((uintptr_t)child.get()).second)
            return "overview_tree_identity_changed";
        const auto& parent = capture.tree.nodes[mark.owner];
        auto path = parent.path;
        path.push_back(mark.next++);
        mark.previous = (uintptr_t)child.get();
        auto node = project_track_tree::observeNode(child.get(),parent.id,path,false,false);
        Ptr sub = held();
        if (node.track) {
            sub.reset(slot<Iterate>(child.get(),28)(child.get()));
            if (path.size() > bridge_ceiling::kNestingDepth || (!sub && !project_track_tree::iteratorlessLeaf(node)))
                return "overview_formal_track_iterator_unavailable";
            node.iteratorKnown = bool(sub);
        }
        if (sub) {
            capture.stack.push_back({capture.tree.nodes.size()});
            cursors.push_back(std::move(sub));
        }
        capture.tree.nodes.push_back(std::move(node));
        ++observed;
    }
    return nullptr;
}

static bool readSelections(Capture& capture, BridgeUnknown* project) {
    // Replay only formal-track paths. Walking through sibling clips needs
    // iterator advances, not names, type inspection, or payload reads.
    auto root = generic(project);
    if (!root || (uintptr_t)root.get() != capture.tree.nodes.front().id) return false;
    bool known = true;
    for (auto& node : capture.tree.nodes) {
        if (!node.track) continue;
        auto owner = generic(root.get());
        for (unsigned index : node.path) {
            if (!owner) return false;
            auto cursor = held(slot<Iterate>(owner.get(),28)(owner.get()));
            if (!cursor) return false;
            BridgeUnknown* child = nullptr;
            for (unsigned i = 0; i <= index; ++i) {
                if (slot<Flag>(cursor.get(),4)(cursor.get())) return false;
                child = slot<Next>(cursor.get(),3)(cursor.get());
            }
            owner = generic(child);
        }
        if (!owner || (uintptr_t)owner.get() != node.id) return false;
        node.selection = project_track_tree::readSelection(owner.get());
        if (node.type.verified && node.selection.primary != node.type.primary) return false;
        known &= node.selection.known;
    }
    return known;
}


static void run(FILE* f, unsigned long long request, const char* arg) try {
    unsigned pid = 0, mixer = 0;
    unsigned long long root = 0, job = 0;
    int end = 0;
    if (!arg || sscanf(arg,"expected_pid=%u:expected_root=%llx:mixer=%u:job=%llu%n",&pid,&root,&mixer,&job,&end) != 4 ||
        !end || arg[end] || pid != GetCurrentProcessId() || !root || mixer > 1) {
        controlError(f,"explicit_current_PID_root_and_overview_job_required");
        return;
    }
    auto project = held(currentProjectOwned());
    if (!project || (uintptr_t)project.get() != root) {
        pending = {};
        controlError(f,"overview_active_project_changed");
        return;
    }
    const auto now = revision(project.get());
    if (!now.history || (job && (pending.id != job || pending.root != root || pending.mixer != bool(mixer) ||
                                 !(now == pending.version)))) {
        pending = {};
        controlError(f,"overview_snapshot_invalidated");
        return;
    }

    if (!job) {
        pending = {};
        auto event = generic(project.get());
        if (!event) {
            controlError(f,"project_generic_event_unavailable");
            return;
        }
        pending.id = request;
        pending.root = root;
        pending.mixer = bool(mixer);
        pending.version = now;
        auto node = project_track_tree::observeNode(event.get(),0,{},true,false);
        node.iteratorKnown = true;
        pending.tree.seen.insert(node.id);
        pending.tree.nodes.push_back(std::move(node));
        pending.stack.push_back({});
    }
    const auto invalidate = [&] {
        pending = {};
        controlError(f,"overview_snapshot_invalidated");
    };
    const auto stillCurrent = [&] {
        auto active = held(currentProjectOwned());
        return active.get() == project.get() && revision(project.get()) == pending.version;
    };

    if (!pending.stack.empty()) {
        std::vector<Ptr> cursors;
        if (!rebuild(pending,project.get(),cursors)) {
            invalidate();
            return;
        }
        // Scope page-region metadata to one synchronous walk. No cache or
        // native cursor survives the callback. Check history and active root
        // outside this window. Leave a separate turn for selection and output.
        const char* error = nullptr;
        auto visit = [&]{
            NativeRegionCacheScope regions;
            error = scan(pending,cursors);
        };
        if (!nativeGuardedWindow(visit,"overview_page_scan")) error="overview_scan_read_fault";
        if (error) {
            pending = {};
            controlError(f,error);
            return;
        }
        if (!stillCurrent()) {
            invalidate();
            return;
        }
        fprintf(f,"\"ok\":true,\"job\":%llu,\"more\":true,\"observed_nodes\":%zu}",
                pending.id,pending.tree.nodes.size());
        return;
    }

    if (!readSelections(pending,project.get()) || !stillCurrent()) {
        invalidate();
        return;
    }
    fprintf(f,"\"ok\":true,\"job\":%llu,\"more\":false,\"selected_set_complete\":true,\"selected_track_refs\":[",
            pending.id);
    bool comma = false;
    for (const auto& node : pending.tree.nodes) {
        if (!node.track || !node.selection.selected) continue;
        fprintf(f,"%s\"%llx\"",comma ? "," : "",(unsigned long long)node.id);
        comma = true;
    }
    fputs("],\"overview_mixer_links\":",f);
    if (pending.mixer) ::writeOverviewMixerLinks(f,pending.tree);
    else fputs("null",f);
    fputs(",\"tree\":",f);
    project_track_tree::emit(f,pending.tree);
    fputc('}',f);
    pending = {};
} catch (const std::bad_alloc&) {
    pending = {};
    controlError(f,"overview_track_page_allocation_failed");
}
}
