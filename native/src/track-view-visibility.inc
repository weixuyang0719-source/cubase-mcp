// Project-window visibility only. Route project-wide operations through
// Cubase's command service. Explicit targets use the same native view setters.
namespace track_view_visibility {
enum class Action { ShowUsed, ShowAutomation, HideAutomation, ExpandFolder, CollapseFolder };
enum class Scope { Selection, All, Tracks };
struct Request {
    Action action;
    Scope scope;
    unsigned pid = 0;
    uintptr_t root = 0;
    std::vector<uintptr_t> ids;
};

static bool parse(const char* args, Request& req) {
    unsigned long long root = 0;
    char action[24]{}, scope[16]{};
    int end = 0;
    if (!args || sscanf(args, "expected_pid=%u:expected_root=%llx:action=%23[a-z_]:scope=%15[a-z]%n",
                        &req.pid, &root, action, scope, &end) != 4 || !end || !root) return false;
    req.root = static_cast<uintptr_t>(root);
    if (!strcmp(action, "show_used")) req.action = Action::ShowUsed;
    else if (!strcmp(action, "show_automation")) req.action = Action::ShowAutomation;
    else if (!strcmp(action, "hide_automation")) req.action = Action::HideAutomation;
    else if (!strcmp(action, "expand_folder")) req.action = Action::ExpandFolder;
    else if (!strcmp(action, "collapse_folder")) req.action = Action::CollapseFolder;
    else return false;
    if (!strcmp(scope, "all")) req.scope = Scope::All;
    else if (!strcmp(scope, "selection")) req.scope = Scope::Selection;
    else if (!strcmp(scope, "tracks")) req.scope = Scope::Tracks;
    else return false;
    if (req.scope != Scope::Tracks) return !args[end];
    constexpr char prefix[] = ":tracks=";
    return !strncmp(args + end, prefix, sizeof(prefix) - 1) &&
           track_selection::refs(args + end + sizeof(prefix) - 1, req.ids) && !req.ids.empty();
}

struct Command { const char* category; const char* name; };
static Command nativeCommand(Action action, Scope scope) {
    if (scope == Scope::All) {
        switch (action) {
        case Action::ShowUsed:
        case Action::ShowAutomation: return {"Automation", "Show All Used Automation"};
        case Action::HideAutomation: return {"Automation", "Hide All Automation"};
        case Action::ExpandFolder: return {"Project", "Folding: Unfold Tracks"};
        case Action::CollapseFolder: return {"Project", "Folding: Fold Tracks"};
        default: break;
        }
    }
    if (scope == Scope::Selection) {
        switch (action) {
        case Action::ShowUsed: return {"Automation", "Show Used Automation (Selected Tracks)"};
        case Action::ShowAutomation: return {"Automation", "Show Automation"};
        case Action::HideAutomation: return {"Automation", "Hide Automation"};
        default: break;
        }
    }
    return {nullptr, nullptr};
}

static void runCommand(FILE* f, const Command& command) {
    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Run = Result(*)(void*, const char*, const char*);
    BridgeUnknown* service = nullptr;
    auto result = liveBroker ? slot<Lookup>(liveBroker, 3)(liveBroker, commandServiceID,
                                                          reinterpret_cast<void**>(&service)) : NO_INTERFACE;
    MidiDynamicRef serviceLease(service);
    if (result != OK || !service) { controlError(f, "project_view_command_service_unavailable"); return; }
    auto invoke = [&] {
        result = slot<Run>(service, 7)(service, command.category, command.name);
    };
    if (!nativeGuardedWindow(invoke, "track_view_command")) {
        fputs("\"ok\":true,\"status\":\"incomplete\",\"error\":\"native_view_command_interrupted\"}", f);
        return;
    }
    fputs("\"ok\":true,\"status\":", f);
    jsonString(f, result == OK ? "submitted" : "native_command_returned");
    fputs(",\"native_command\":", f);
    jsonString(f, command.name);
    fprintf(f, ",\"native_result\":%d,\"view_confirmed\":false}", int(result));
}

static bool isFolder(const project_track_tree::Node& node) {
    return node.type.verified && !strcmp(node.type.type->kind, "native_folder_track");
}

static uintptr_t virtualAt(uintptr_t ptr, uintptr_t offset) {
    uintptr_t table = 0, entry = 0;
    if (automationLaneReadWord(ptr, table) && table)
        automationLaneReadWord(table + offset, entry);
    return entry;
}

using GroupForTrack = void*(*)(void*);
using ReadView = bool(*)(void*);
using SetView = void(*)(void*, bool);
using NotifyView = void(*)(void*, int);
using SetFolder = void(*)(void*, bool, bool);
using UsedLane = bool(*)(void*, bool, bool);
using GroupIterator = BridgeUnknown*(*)(void*, int);
using NextLane = void*(*)(void*);

constexpr uintptr_t folderSetterRva = 0x3223270;
constexpr uintptr_t folderGroupSetterRva = 0x3211990;
constexpr uintptr_t groupGetterRva = 0x31eba90;
constexpr uintptr_t laneSetterRva = 0x224ae50;
constexpr uintptr_t laneUsedRva = 0x224c740;
constexpr uintptr_t markViewChangedRva = 0x318cae0;
static constexpr const auto& markViewChangedCode = ::compat_pins::tokens.k1331;
static constexpr const auto& groupGetterCode = ::compat_pins::tokens.k1332;
static constexpr const auto& laneSetterCode = ::compat_pins::tokens.k1333;
static constexpr const auto& laneUsedCode = ::compat_pins::tokens.k1334;
static constexpr const auto& folderSetterCode = ::compat_pins::tokens.k1335;
static constexpr const auto& folderGroupSetterCode = ::compat_pins::tokens.k1336;

static bool hostCode(uintptr_t image, uintptr_t entry) {
    MEMORY_BASIC_INFORMATION memory{};
    if (!entry || !VirtualQuery(reinterpret_cast<const void*>(entry), &memory, sizeof(memory)) ||
        reinterpret_cast<uintptr_t>(memory.AllocationBase) != image || memory.State != MEM_COMMIT) return false;
    const DWORD execution = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (memory.Protect & execution) && !(memory.Protect & PAGE_GUARD);
}

static bool folderExpanded(uintptr_t folder, bool& expanded) {
    uint32_t flags = 0;
    if (!nativeWindowContextRead(folder + 0x78, &flags, sizeof(flags))) return false;
    expanded = (flags & 0x200) != 0;
    return true;
}
static void setFolder(uintptr_t image, uintptr_t folder, bool expand, bool withFolderAutomation) {
    reinterpret_cast<SetFolder>(image + folderSetterRva)(reinterpret_cast<void*>(folder), expand, false);
    if (withFolderAutomation)
        reinterpret_cast<SetView>(image + folderGroupSetterRva)(reinterpret_cast<void*>(folder), expand);
}

struct Row {
    uintptr_t id;
    const char* state = "unvisited";
    unsigned used = 0;
    unsigned showable = 0;
    bool changed = false;
};

static void applyFolder(uintptr_t image, const project_track_tree::Node& node, Action action, Row& row) {
    if (!isFolder(node)) { row.state = "not_a_folder"; return; }
    bool before = false, after = false;
    if (!folderExpanded(node.type.primary, before)) { row.state = "native_folder_state_unavailable"; return; }
    const bool expand = action == Action::ExpandFolder;
    if (before != expand) setFolder(image, node.type.primary, expand, true);
    if (!folderExpanded(node.type.primary, after)) { row.state = "native_folder_state_unavailable"; return; }
    row.changed = before != after;
    row.state = after == expand ? (after ? "expanded" : "collapsed") : "unconfirmed";
}

// Show Used's own loop uses MAutomationTrackEvent::hasData(true,false),
// the lane display flag and the parent group's regular open/close setter.
static bool setUsedLanes(void* group, uintptr_t image, Row& row) {
    const auto getIterator = virtualAt(uintptr_t(group), 0xe8);
    if (!hostCode(image, getIterator)) return false;
    auto* iterator = reinterpret_cast<GroupIterator>(getIterator)(group, 0);
    MidiDynamicRef lease(iterator);
    if (!iterator) return false;
    const auto entry = virtualAt(uintptr_t(iterator), 0xc8);
    if (!hostCode(image, entry)) return false;
    const auto next = reinterpret_cast<NextLane>(entry);
    auto hasData = reinterpret_cast<UsedLane>(image + laneUsedRva);
    auto setLane = reinterpret_cast<SetView>(image + laneSetterRva);
    for (void* lane = next(iterator); lane; lane = next(iterator)) {
        const uintptr_t track = reinterpret_cast<uintptr_t>(lane);
        uintptr_t table = 0;
        if (!automationLaneReadWord(track, table) ||
            table != image + automation_lane_display::lanePrimaryVtableRva) continue;
        uint32_t flags = 0;
        if (!nativeWindowContextRead(track + 0x78, &flags, sizeof(flags))) return false;
        const bool used = hasData(lane, true, false);
        row.used += used;
        if (flags & 0x8000) continue; // handled specially by Cubase's used-data routine
        row.showable += used;
        if (((flags & 0x4000) != 0) != used) {
            setLane(lane, used);
            row.changed = true;
        }
    }
    return true;
}

static void applyAutomation(uintptr_t image, const project_track_tree::Node& node, Action action, Row& row) {
    auto primary = normalLeftPrimary(reinterpret_cast<BridgeUnknown*>(node.id),
                                     reinterpret_cast<const unsigned char*>(image));
    MidiDynamicRef primaryLease(primary);
    if (!primary || virtualAt(uintptr_t(primary), 0x3d0) != image + groupGetterRva) {
        row.state = "native_automation_view_unavailable";
        return;
    }
    auto* group = reinterpret_cast<GroupForTrack>(image + groupGetterRva)(primary);
    if (!group) { row.state = "no_automation_view"; return; }
    const uintptr_t view = uintptr_t(group) + 0x110;
    const auto get = reinterpret_cast<ReadView>(virtualAt(view, 0x50));
    const auto set = reinterpret_cast<SetView>(virtualAt(view, 0x48));
    if (!hostCode(image, uintptr_t(get)) || !hostCode(image, uintptr_t(set))) {
        row.state = "native_automation_view_unavailable";
        return;
    }
    const bool before = get(reinterpret_cast<void*>(view));
    bool expand = action == Action::ShowAutomation;
    if (action == Action::ShowUsed) {
        if (!setUsedLanes(group, image, row)) { row.state = "automation_lanes_unavailable"; return; }
        expand = row.showable != 0;
    }
    if (before != expand) set(reinterpret_cast<void*>(view), expand);
    if (row.changed) {
        // ShowParameter uses this change flag and notification after altering lane
        // visibility. A group that was already open still needs to repaint.
        const auto notify = virtualAt(uintptr_t(group), 0x50);
        if (!hostCode(image, notify)) { row.state = "view_refresh_unavailable"; return; }
        reinterpret_cast<NotifyView>(image + markViewChangedRva)(group, 0x10);
        reinterpret_cast<NotifyView>(notify)(group, 1);
    }
    const bool after = get(reinterpret_cast<void*>(view));
    row.changed |= before != after;
    row.state = after != expand ? "unconfirmed" : after ? "shown" : "hidden";
}

static bool unresolved(const Row& row) {
    return !strcmp(row.state, "unvisited") || !strcmp(row.state, "not_a_folder") ||
           !strcmp(row.state, "unconfirmed") || strstr(row.state, "_unavailable") != nullptr;
}

static void run(FILE* f, const char* args) {
    Request request{};
    if (!parse(args, request)) { controlError(f, "invalid_track_view_request"); return; }
    auto project = currentProjectOwned();
    MidiDynamicRef projectLease(project);
    if (request.pid != GetCurrentProcessId() || !project || uintptr_t(project) != request.root) {
        controlError(f, "expected_active_project_changed");
        return;
    }
    const auto command = nativeCommand(request.action, request.scope);
    if (command.name) { runCommand(f, command); return; }

    const bool folders = request.action == Action::ExpandFolder || request.action == Action::CollapseFolder;
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    using automation_lane_display::pinned;
    const bool showUsed = request.action == Action::ShowUsed;
    if (!image ||
        ((folders || showUsed) && !pinned(image + folderSetterRva, folderSetterCode)) ||
        (folders && !pinned(image + folderGroupSetterRva, folderGroupSetterCode)) ||
        (!folders && !pinned(image + groupGetterRva, groupGetterCode)) ||
        (showUsed && (!pinned(image + laneSetterRva, laneSetterCode) ||
                      !pinned(image + laneUsedRva, laneUsedCode) ||
                      !pinned(image + markViewChangedRva, markViewChangedCode)))) {
        controlError(f, "native_track_view_not_qualified_for_this_build");
        return;
    }
    const auto tree = project_track_tree::captureTracksIteratively(project, request.scope == Scope::Selection);
    if (!tree.complete) { controlError(f, tree.error); return; }
    std::vector<Row> rows;
    std::vector<const project_track_tree::Node*> targets;
    std::unordered_map<uintptr_t, const project_track_tree::Node*> parents;
    for (const auto& node : tree.nodes) {
        if (!node.track) continue;
        if (showUsed) parents.emplace(node.id, &node);
        bool match = request.scope == Scope::All ||
            (request.scope == Scope::Selection && node.selection.known && node.selection.selected) ||
            (request.scope == Scope::Tracks && std::binary_search(request.ids.begin(), request.ids.end(), node.id));
        if (!match || (folders && request.scope != Scope::Tracks && !isFolder(node))) continue;
        rows.push_back({node.id});
        targets.push_back(&node);
    }
    if (request.scope == Scope::Tracks && rows.size() != request.ids.size()) {
        controlError(f, "specified_track_no_longer_exists_refresh_project_overview");
        return;
    }
    auto active = currentProjectOwned();
    MidiDynamicRef activeLease(active);
    if (active != project) { controlError(f, "expected_active_project_changed"); return; }

    auto apply = [&] {
        for (size_t index = 0; index < targets.size(); ++index) {
            auto& row = rows[index];
            const auto& track = *targets[index];
            if (folders) {
                applyFolder(image, track, request.action, row);
                continue;
            }
            applyAutomation(image, track, request.action, row);
            if (!showUsed || !row.used || unresolved(row)) continue;
            // The native Show Used operation opens ancestor folders that would
            // otherwise hide the requested lanes.
            auto parent = parents.find(track.parent);
            while (parent != parents.end()) {
                const auto& node = *parent->second;
                if (isFolder(node)) {
                    bool expanded = false;
                    if (!folderExpanded(node.type.primary, expanded)) {
                        row.state = "parent_folder_view_unavailable";
                        break;
                    }
                    if (!expanded) {
                        setFolder(image, node.type.primary, true, false);
                        row.changed = true;
                    }
                }
                parent = parents.find(node.parent);
            }
        }
    };
    const bool returned = nativeGuardedWindow(apply, "batch_track_view");
    const bool complete = returned && std::none_of(rows.begin(), rows.end(), unresolved);
    fprintf(f, "\"ok\":true,\"status\":\"%s\",\"track_count\":%zu,\"results\":[",
            !complete ? "incomplete" : rows.empty() ? "no_matching_tracks" : "applied", rows.size());
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        fprintf(f, "%s{\"track_ref\":\"%llx\",\"status\":", i ? "," : "", (unsigned long long)row.id);
        jsonString(f, row.state);
        fprintf(f, ",\"changed\":%s", row.changed ? "true" : "false");
        if (request.action == Action::ShowUsed) fprintf(f, ",\"used_lanes\":%u", row.used);
        fputc('}', f);
    }
    fputc(']', f);
    if (!returned) fputs(",\"error\":\"native_track_view_interrupted\"", f);
    fputc('}', f);
}
} // namespace track_view_visibility

