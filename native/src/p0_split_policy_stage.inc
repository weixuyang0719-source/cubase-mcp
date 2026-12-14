#include "bridge-edit-ambient.hpp"
#include "p0_split_policy_stage_profiles.hpp"
#include "part-native-lock-state.hpp"

namespace p0_split {
using Entry = void*(*)(void*);
using Flag = bool(*)(void*);
using Lookup = Result(*)(void*, const unsigned char*, void**);
using Submit = void(*)(void*, void*, const wchar_t*);
using part_split::Frame;
using part_split::Part;

static bool stageProfile(const unsigned char* host) {
    if (!host || !audio_history_write_profile::submitBinary(nativeWindowContextRead, (uintptr_t)host)
        || !existingDeleteBinary(host) || !midiPartConcreteLayout(host)
        || !noteExpressionCensusBinary(host) || !noteExpressionAttributesBinary(host)
        || !noteExpressionAdditionalStorageBinary(host))
        return false;
    for (const auto& pin : stageCodePins) {
        if (!readableNative(host + pin.rva, pin.size)) return false;
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = 0; i < pin.size; ++i) {
            hash ^= host[pin.rva+i];
            hash *= 1099511628211ULL;
        }
        if (hash != pin.fnv1a) return false;
    }
    for (const auto& pin : stageSlots)
        if (!pointer(nativeWindowContextRead, (uintptr_t)host + pin.table, pin.offset,
                     (uintptr_t)host + pin.target)) return false;
    return true;
}

static bool active(const BridgeUnknown* project) {
    const MidiDynamicRef fresh(currentProjectOwned());
    return project && fresh.value == project;
}

static bool historyBoundary(BridgeUnknown* project, void* history, void* top, void* redo) {
    const char* error = nullptr;
    return active(project) && history && checkedProjectHistory(project, &error) == history
        && partLengthHistoryTransitionBinary(history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))
        && bridge_edit::top<Entry>(history) == top && bridge_edit::redo<Entry>(history) == redo;
}

static bool rootIsSubmitOwner(BridgeUnknown* project, void* history, const unsigned char* host) {
    const MidiDynamicRef primary(normalLeftPrimary(project, host));
    const auto address = (uintptr_t)primary.value;
    uintptr_t data = 0;
    using IsKind = bool(*)(void*, const char*, bool);
    return primary.value && address + 0x98 == (uintptr_t)project
        && pointer(nativeWindowContextRead, address, 0, (uintptr_t)host + 0x61d8c80)
        && slot<IsKind>(primary.value, 7)(primary.value, (const char*)(host + 0x5ed9550), true)
        && read(nativeWindowContextRead, address, 0x178, data)
        && pointer(nativeWindowContextRead, data, 0xc0, (uintptr_t)history);
}

static bool nativeContextOwner(BridgeUnknown* generic, BridgeUnknown* primary,
                               uintptr_t owner, const unsigned char* host) {
    const auto context = probeMidiTimeContext(generic, host);
    uintptr_t held = 0;
    return !context.error && primary && context.primary_id == (uintptr_t)primary
        && owner && context.owner_id
        && read(nativeWindowContextRead, context.primary_id, 0x28, held)
        && (held == owner || context.owner_id == owner)
        && part_endpoint_batch::formalContextGetterRoles(primary, host);
}

struct DetachedPart {
    MidiDynamicRef original{nullptr};
    Part part;
};

static bool ownDetached(void* raw, uintptr_t source, const unsigned char* host, DetachedPart& output) {
    const auto address = (uintptr_t)raw;
    if (address == source || !pointer(nativeWindowContextRead, address, 0, (uintptr_t)host + 0x5f3f960)
        || !midiPartConcreteRole((BridgeUnknown*)(address + 0x20), host)) return false;
    // Qualify the exact Release thunk before adopting the builder's reference.
    const MidiDynamicRef proof(nlPinPart((void*)(address + 0x20), host));
    if (!proof.value) return false;
    output.original.value = (BridgeUnknown*)raw;
    return true;
}

static bool observeDetached(DetachedPart& output, const Part& source,
                            const unsigned char* host, uintptr_t owner) {
    auto primary = output.original.value;
    if (!primary) return false;
    auto& row = output.part;
    row.id = (uintptr_t)primary + 0x20;
    if (!read(nativeWindowContextRead, (uintptr_t)primary, 0x58, row.data) || !row.data || row.data == source.data)
        return false;
    row.path = source.path;
    row.target = std::make_shared<part_endpoint_batch::DynamicTarget>();
    auto& target = *row.target;
    target.part = row.id;
    if (primary->query(genericEventID, (void**)&target.find.event) != OK || (uintptr_t)target.find.event != row.id)
        return false;
    target.find.parentContext = source.target->find.parentContext;
    target.find.parentContext->addRef();
    target.pc = normalLeftPrimary(target.find.parentContext, host);
    if (!nativeContextOwner(target.find.parentContext, target.pc, owner, host)) return false;
    using Context = BridgeUnknown*(*)(void*, void*);
    target.find.partContext = slot<Context>(target.find.parentContext, 3)(target.find.parentContext, primary);
    if (!target.find.partContext) return false;
    target.cc = normalLeftPrimary(target.find.partContext, host);
    if (!nativeContextOwner(target.find.partContext, target.cc, (uintptr_t)primary, host)) return false;
    part_endpoint_batch::capture(nullptr, host, target, target.first, false, false, detachedFrame);
    part_endpoint_batch::capture(nullptr, host, target, target.second, false, false, detachedFrame);
    row.policyNotes.emplace();
    return target.first.complete && part_endpoint_batch::sameFrames(target.first, target.second)
        && readOrdinaryNotes(target, host, *row.policyNotes);
}

static bool endpointsAndPayload(const Part& part, double start, double end, const Notes& expected,
                                double cut, bool allowCutControllers, bool& extraAtCut, const Notes* source = nullptr) {
    extraAtCut = false;
    return part.target->first.start.endpoint.scalar == start && part.target->first.end.endpoint.scalar == end
        && part.policyNotes && payloadMatches(*part.policyNotes, expected, cut, allowCutControllers, extraAtCut, source);
}

static bool namesAndLock(const Part& part, const unsigned char* host, const wchar_t* name, uint32_t sourceFlags) {
    auto event = part.target->find.event;
    const auto lock = part_native_lock_state::capture((uintptr_t)host, part.id, nativeWindowContextRead);
    wchar_t current[256]{};
    constexpr uint32_t muteAndLocks = 0x404a;
    return lock.complete && (lock.rawFlags & muteAndLocks) == (sourceFlags & muteAndLocks)
        && copiedEventName(event, current) && !wcscmp(name, current);
}

static bool commands(BridgeUnknown* edit, const unsigned char* host,
                     const std::array<StageCommand,3>& expected, size_t count) {
    uintptr_t macro = 0;
    return audio_event_geometry::privateAggregate(edit, host, count == 0)
        && read(nativeWindowContextRead, (uintptr_t)edit - 0x10, 0x28, macro)
        && (count == 0 ? !macro : queueMatches(nativeWindowContextRead, macro, (uintptr_t)host, expected, count));
}

static const project_track_tree::Node* treeNode(const project_track_tree::Frame& frame, uintptr_t id) {
    const auto here = std::find_if(frame.nodes.begin(), frame.nodes.end(),
        [&](const project_track_tree::Node& row) { return row.id == id; });
    return here == frame.nodes.end() ? nullptr : &*here;
}

static bool sameUntargetedTree(project_track_tree::Frame before, project_track_tree::Frame after,
                               uintptr_t source, uintptr_t left, uintptr_t right) {
    if (!before.complete || !after.complete || after.visited != before.visited + 1) return false;
    auto ignore = [&](const project_track_tree::Node& row) {
        return row.id == source || row.id == left || row.id == right;
    };
    const auto* old = treeNode(before, source);
    const auto* l = treeNode(after, left);
    const auto* r = treeNode(after, right);
    if (!old || !l || !r || l->parent != old->parent || r->parent != old->parent
        || treeNode(after, source) || treeNode(before, left) || treeNode(before, right)) return false;
    const auto owner = old->parent;
    before.nodes.erase(std::remove_if(before.nodes.begin(), before.nodes.end(), ignore), before.nodes.end());
    after.nodes.erase(std::remove_if(after.nodes.begin(), after.nodes.end(), ignore), after.nodes.end());
    if (before.nodes.size() != after.nodes.size()) return false;
    for (size_t i = 0; i < before.nodes.size(); ++i) {
        auto& a = before.nodes[i];
        auto& b = after.nodes[i];
        // Adding two siblings shifts sibling indices on this exact track.
        if (a.id == b.id && a.parent == owner && b.parent == owner && a.path.size() == b.path.size()
            && !a.path.empty() && std::equal(a.path.begin(), a.path.end() - 1, b.path.begin()))
            b.path.back() = a.path.back();
    }
    after.visited = before.visited;
    return project_track_tree::same(before, after);
}

static bool changedOnlySource(const Frame& before, const Frame& after, uintptr_t source) {
    if (!before.complete || !after.complete || after.parts.size() != before.parts.size() + 1
        || part_split::find(after, source)) return false;
    for (const auto& row : before.parts) {
        if (row.id == source) continue;
        const auto* found = part_split::find(after, row.id);
        if (!found || !part_split::samePart(row, *found)) return false;
    }
    return true;
}
}
