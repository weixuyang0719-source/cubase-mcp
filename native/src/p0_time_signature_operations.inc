#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include "bridge-edit-ambient.hpp"
#include "native-project-activation-core.hpp"
#include "p0_time_signature_profiles.hpp"
#include <array>

static NativeActivationPending collectNativeOrdinaryEditPending();

namespace p0_time_signature {
enum class Action { Add, Edit, Delete };
enum class Control { Retain, Undo, Acknowledge };

struct Identity {
    unsigned pid = 0;
    uintptr_t root = 0;
};
struct Request {
    Identity identity;
    long long bar = 0;
    unsigned numerator = 0;
    unsigned denominator = 0;
};

static bool parseScope(const char*& wire, Identity& identity) {
    if (!wire || strlen(wire) >= 192 || strpbrk(wire, " \t\r\n")) return false;
    unsigned long long root = 0;
    int used = 0;
    if (sscanf(wire, "expected_pid=%u:expected_root=%llx%n", &identity.pid, &root, &used) != 2
            || !used || !identity.pid || !root || wire[used] != ':') return false;
    char canonical[64]{};
    if (snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx", identity.pid, root) != used
            ||  compat_pins::compare(wire, canonical, used)) return false;
    identity.root = (uintptr_t)root;
    wire += used + 1;
    return *wire != 0;
}

static bool parse(const char* wire, Action action, Request& request) {
    if (!parseScope(wire, request.identity)) return false;
    char canonical[104]{};
    if (action == Action::Delete) {
        if (sscanf(wire, "bar_index=%lld", &request.bar) != 1 || request.bar <= 0) return false;
        snprintf(canonical, sizeof(canonical), "bar_index=%lld", request.bar);
    } else {
        if (sscanf(wire, "bar_index=%lld:numerator=%u:denominator=%u", &request.bar, &request.numerator,
                   &request.denominator) != 3 || request.bar < 0 || (action == Action::Add && !request.bar)
                || request.numerator > 64 || request.denominator > 128
                || !timeGridSignatureSane(request.numerator, request.denominator)) return false;
        snprintf(canonical, sizeof(canonical), "bar_index=%lld:numerator=%u:denominator=%u",
                 request.bar, request.numerator, request.denominator);
    }
    return !strcmp(wire, canonical);
}

static bool parseControl(const char* wire, Identity& identity, unsigned long long& request, Control control) {
    if (!parseScope(wire, identity) || sscanf(wire, "mutation_request_id=%llu", &request) != 1 || !request) return false;
    char canonical[96]{};
    snprintf(canonical, sizeof(canonical), "mutation_request_id=%llu%s", request,
             control == Control::Acknowledge ? ":acknowledge_unknown_effect=1" : "");
    return !strcmp(wire, canonical);
}

struct Release { void operator()(BridgeUnknown* value) const { value->release(); } };
using Ref = std::unique_ptr<BridgeUnknown, Release>;
using Context = BridgeUnknown*(*)(void*, void*);
using Entry = void*(*)(void*);
using Flag = bool(*)(void*);
using Allocate = void*(*)(size_t);

struct Row {
    uintptr_t primary = 0;
    uintptr_t click = 0;
    long long bar = 0;
    long long nativeTick = 0;
    unsigned numerator = 0, denominator = 0;
    std::array<uint16_t, 4> subdivisions{};
    bool initial = false;
};

struct Snapshot {
    uintptr_t owner = 0, map = 0, collection = 0;
    int count = 0;
    std::vector<Row> rows;   // build 46: was std::array<Row, 256>
};

struct Plan {
    Snapshot expected;
    int index = 0;
    bool noOp = false;
};

static bool anchors(Snapshot& snapshot) {
    if (snapshot.count <= 0 || (size_t)snapshot.count > snapshot.rows.size()) return false;
    TimeGridSignature grid{};
    grid.count = snapshot.count;
    for (int i = 0; i < snapshot.count; ++i) {
        const auto& row = snapshot.rows[i];
        grid.events[i].position = row.bar;
        grid.events[i].numerator = row.numerator;
        grid.events[i].denominator = row.denominator;
    }
    TimeSigStarts nativeStarts;
    if (!timeGridSignatureNativeAnchors(grid, nativeStarts)) return false;
    // The formal position maps take double ticks. Keep integral coordinates exactly representable.
    if (nativeStarts[snapshot.count - 1] > (1LL << 53)) return false;
    for (int i = 0; i < snapshot.count; ++i) snapshot.rows[i].nativeTick = nativeStarts[i];
    return true;
}

template<class T>
static bool read(const void* object, size_t offset, T& out) {
    if (!object || (uintptr_t)object > UINTPTR_MAX - offset) return false;
    const auto address = (const unsigned char*)object + offset;
    if (!readableNative(address, sizeof(T))) return false;
    memcpy(bridgeTrivialBytes(&out), address, sizeof(T));
    return true;
}

static bool vtableMatches(BridgeUnknown* object, const unsigned char* expected) {
    void* table = nullptr;
    return object && nativePointerAt(object, 0, &table) && table == expected;
}

static bool capture(BridgeUnknown* project, const unsigned char* image, Snapshot& snapshot) {
    if (!tnSame(project) || !vtableMatches(project, image + 0x61d9160)) return false;
    TimeGridSignature grid{};
    timeGridReadSignature(image, (uintptr_t)project - 0x98, 0, grid);
    if (!grid.ok || grid.truncated || grid.unsane || grid.count <= 0) return false;
    snapshot.owner = grid.ownerFind.sigOwner;
    snapshot.map = grid.ownerFind.sigMap;
    snapshot.collection = grid.ownerFind.sigCollection;
    snapshot.count = grid.count;
    try { snapshot.rows.assign((size_t)grid.count, Row{}); } catch (const std::bad_alloc&) { return false; }
    using Lookup = void*(*)(void*, uint32_t, const char*);
    auto lookup = (Lookup)(image + 0x19cf980);
    for (int i = 0; i < snapshot.count; ++i) {
        const auto& source = grid.events[i];
        auto& row = snapshot.rows[i];
        row.primary = source.primary;
        row.bar = source.position;
        row.numerator = source.numerator;
        row.denominator = source.denominator;
        uint32_t flags = 0;
        uintptr_t properties = 0;
        if (!read((void*)row.primary, 0x30, flags) || !read((void*)row.primary, 0x54, row.subdivisions)
                || !read((void*)row.primary, 0x28, properties)
                || (properties && !readableNative((void*)properties, sizeof(void*)))) return false;
        row.initial = (flags & 8) != 0;
        row.click = properties ? (uintptr_t)lookup((void*)(row.primary + 0x28), 0x6b696c43, nullptr) : 0;
    }
    return anchors(snapshot) && tnSame(project);
}

static bool same(const Snapshot& left, const Snapshot& right) {
    if (left.owner != right.owner || left.collection != right.collection || left.map != right.map
            || left.count != right.count) return false;
    for (int i = 0; i < left.count; ++i) {
        const auto& a = left.rows[i];
        const auto& b = right.rows[i];
        if (a.primary != b.primary || a.bar != b.bar || a.nativeTick != b.nativeTick
                || a.numerator != b.numerator || a.denominator != b.denominator
                || a.subdivisions != b.subdivisions || a.click != b.click || a.initial != b.initial) return false;
    }
    return true;
}

static const char* projectChange(const Snapshot& before, const Request& request, Action action, Plan& plan) {
    plan.expected = before;
    auto& expected = plan.expected;
    while (plan.index < before.count && before.rows[plan.index].bar < request.bar) ++plan.index;
    const bool found = plan.index < before.count && before.rows[plan.index].bar == request.bar;
    try { expected.rows.resize((size_t)before.count + 1); } catch (const std::bad_alloc&) { return "time_signature_plan_allocation_failed"; }
    auto event = expected.rows.begin() + plan.index;
    if (action == Action::Add) {
        if (found) return "time_signature_event_already_exists_at_bar";
        std::move_backward(event, expected.rows.begin() + before.count, expected.rows.begin() + before.count + 1);
        *event = {};
        event->bar = request.bar;
        event->numerator = request.numerator;
        event->denominator = request.denominator;
        ++expected.count;
    } else {
        if (!found) return "unique_existing_time_signature_event_required";
        if (action == Action::Edit && event->numerator == request.numerator && event->denominator == request.denominator) {
            plan.noOp = true;
            return nullptr;
        }
        if (event->click || std::any_of(event->subdivisions.begin(), event->subdivisions.end(),
                                        [](uint16_t value) { return value != 0; })) {
            return "ordinary_meter_target_required_custom_click_or_additive_meter_present";
        }
        if (action == Action::Delete) {
            if (event->initial || !request.bar) return "initial_time_signature_event_must_be_preserved";
            std::move(event + 1, expected.rows.begin() + before.count, event);
            --expected.count;
        } else {
            event->numerator = request.numerator;
            event->denominator = request.denominator;
        }
    }
    return anchors(expected) ? nullptr : "projected_time_signature_bar_anchors_unrepresentable";
}

static bool commandProfile(const unsigned char* image, Action action) {
    if (action == Action::Add) return codePins(image, addCode) && slotPins(image, addSlots);
    if (action == Action::Edit) return codePins(image, editCode) && slotPins(image, editSlots);
    return codePins(image, removeCode) && slotPins(image, removeSlots);
}

static bool qualifiedContext(BridgeUnknown* view, uintptr_t owner, uintptr_t collection, const unsigned char* image) {
    if (!view || !owner || !collection || !vtableMatches(view, image + 0x61d4e90)) return false;
    Ref primary(normalLeftPrimary(view, image));
    uintptr_t actualOwner = 0, actualCollection = 0;
    return primary && (uintptr_t)primary.get() + 0xe0 == (uintptr_t)view
        && vtableMatches(primary.get(), image + 0x61d4d78)
        && read(primary.get(), 0x28, actualOwner) && actualOwner == owner
        && read(primary.get(), 0x30, actualCollection) && actualCollection == collection;
}

static Ref ownerContext(BridgeUnknown* project, const Snapshot& before, const unsigned char* image) {
    const uintptr_t projectClass = (uintptr_t)project - 0x98;
    uintptr_t projectCollection = 0;
    if (!read((void*)projectClass, 0x58, projectCollection) || !projectCollection) return {};
    Ref root(slot<Context>(project, 16)(project, nullptr));
    if (!qualifiedContext(root.get(), projectClass, projectCollection, image)) return {};
    Ref meter(slot<Context>(root.get(), 3)(root.get(), (void*)before.owner));
    if (!qualifiedContext(meter.get(), before.owner, before.collection, image)) return {};
    return meter;
}

static Ref qualifiedSubmitProject(BridgeUnknown* project, void* history, const unsigned char* image) {
    // Submit accepts a canonical MRoot. Its fallback otherwise resolves global
    // history, so qualify the exact MRoot and source history while scoped.
    Ref primary(normalLeftPrimary(project, image));
    uintptr_t data = 0, actualHistory = 0;
    using IsKind = bool(*)(void*, const char*, bool);
    if (!primary || (uintptr_t)primary.get() + 0x98 != (uintptr_t)project
            || !vtableMatches(primary.get(), image + tempoProjectClassVtableRva)
            || !slot<IsKind>(primary.get(), 7)(primary.get(), (const char*)(image + 0x5ed9550), true)
            || !read(primary.get(), 0x178, data) || !read((void*)data, 0xc0, actualHistory)
            || !actualHistory || actualHistory != (uintptr_t)history) return {};
    return primary;
}

static bool privateAggregate(BridgeUnknown* primary, BridgeUnknown* view, const unsigned char* image,
                             uintptr_t expectedGroup) {
    int refs = 0, mode = -1;
    uintptr_t group = 0;
    return primary && (uintptr_t)primary + 0x10 == (uintptr_t)view
        && vtableMatches(primary, image + 0x61d3b68)
        && read(primary, 8, refs) && refs == 2
        && read(primary, 0x20, mode) && mode == 0
        && read(primary, 0x28, group) && group == expectedGroup;
}

static Ref detachedEvent(const unsigned char* image, const Request& request) {
    using Create = BridgeUnknown*(*)(void*);
    const auto allocate = (Allocate)(image + 0x4ccb324);
    auto memory = allocate(0x60);
    if (!memory) return {};
    Ref event(((Create)(image + 0x31ceda0))(memory));
    if (!event || event.get() != memory || !vtableMatches(event.get(), image + timeSigEventPrimaryVtableRva)) return {};
    auto payload = (unsigned char*)event.get();
    uint32_t flags = 0;
    long long oldBar = -1;
    if (!read(payload, 0x30, flags) || !read(payload, 0x48, oldBar) || oldBar || !(flags & 8)) return {};
    const uint16_t num = (uint16_t)request.numerator, den = (uint16_t)request.denominator;
    flags &= ~8U;
    // Exact MSignatureMap initialization path. The event is still detached.
    memcpy(payload + 0x30, &flags, sizeof(flags));
    memcpy(payload + 0x48, &request.bar, sizeof(request.bar));
    memcpy(payload + 0x50, &num, sizeof(num));
    memcpy(payload + 0x52, &den, sizeof(den));
    return event;
}

static Ref buildCommand(const Snapshot& before, Plan& plan, const Request& request, Action action,
                        const unsigned char* image) {
    using Membership = BridgeUnknown*(*)(void*, void*, void*, bool);
    using Change = BridgeUnknown*(*)(void*, void*, void*, uint16_t, uint16_t, const uint16_t*, const void*);
    const auto allocate = (Allocate)(image + 0x4ccb324);
    auto collection = (void*)before.collection;
    if (action == Action::Add) {
        auto event = detachedEvent(image, request);
        if (!event) return {};
        auto memory = allocate(0x38);
        if (!memory) return {};
        Ref command(((Membership)(image + 0x316e980))(memory, event.get(), collection, true));
        if (command) plan.expected.rows[plan.index].primary = (uintptr_t)event.release();
        return command;
    }
    auto target = (void*)before.rows[plan.index].primary;
    auto memory = allocate(action == Action::Edit ? 0xd0 : 0x38);
    if (!memory) return {};
    if (action == Action::Edit) {
        return Ref(((Change)(image + 0x31d1fb0))(memory, target, collection,
                      (uint16_t)request.numerator, (uint16_t)request.denominator, nullptr, nullptr));
    }
    // MTimeSignatureEvent slot 87 is false. This is the exact ordinary branch
    // of IEditAggregate::Remove, with the validated collection of the MContext.
    return Ref(((Membership)(image + 0x316ebc0))(memory, target, collection, true));
}

static bool commandMatches(const Snapshot& before, const Plan& plan, const Request& request, Action action,
                           const unsigned char* image, BridgeUnknown* command) {
    if (!command) return false;
    uintptr_t event = 0, collection = 0;
    if (action == Action::Edit) {
        uint16_t num = 0, den = 0;
        uintptr_t subs = 1;
        return vtableMatches(command, image + 0x61d9f90)
            && read(command, 0xc0, collection) && collection == before.collection
            && read(command, 0xc8, event) && event == before.rows[plan.index].primary
            && read(command, 0x28, num) && num == request.numerator
            && read(command, 0x2a, den) && den == request.denominator
            && read(command, 0x30, subs) && !subs;
    }
    uint16_t flags = 0;
    const auto target = action == Action::Add ? plan.expected.rows[plan.index].primary : before.rows[plan.index].primary;
    const auto table = action == Action::Add ? 0x6002678 : 0x61d1608;
    return vtableMatches(command, image + table) && read(command, 0x28, event) && event == target
        && read(command, 0x30, collection) && collection == before.collection
        && read(command, 0x20, flags) && flags == 1;
}

static Ref commandGroup(Ref command, const unsigned char* image) {
    using Create = BridgeUnknown*(*)(void*, int);
    using Append = bool(*)(void*, void*);
    auto memory = ((Allocate)(image + 0x4ccb324))(0x58);
    if (!memory) return {};
    Ref group(((Create)(image + 0x316c160))(memory, 0));
    if (!group || !vtableMatches(group.get(), image + 0x5ee1460)) return {};
    auto list = (BridgeUnknown*)((unsigned char*)group.get() + 0x30);
    int count = -1;
    uint16_t retention = 0;
    uintptr_t head = 0, tail = 0;
    if (!vtableMatches(list, image + 0x5f36738)
            || !read(list, 0x10, count) || count != 0
            || !read(list, 0x14, retention) || retention != 1
            || !read(list, 0x18, head) || head || !read(list, 0x20, tail) || tail) return {};
    // This is the mode-zero queue's native one-command append. Check its Boolean
    // result before handing the private group to IEditAggregate::Submit.
    if (!slot<Append>(list, 28)(list, command.get())) return {};
    auto token = (uintptr_t)command.release();
    uintptr_t next = 0, actual = 0;
    if (!read(list, 0x10, count) || count != 1 || !read(list, 0x18, head) || !head
            || !read(list, 0x20, tail) || tail != head || !read((void*)head, 0, next) || next
            || !read((void*)head, 8, actual) || actual != token) return {};
    return group;
}

struct Receipt {
    bool pending = false;
    bool verified = false;
    bool afterRead = false;
    bool undoAttempted = false;
    Identity identity;
    unsigned long long request = 0;
    long long bar = 0;
    Action action = Action::Edit;
    void* history = nullptr;
    Ref project, prior, entry;
    Snapshot before, expected, after;
    wchar_t label[256]{};
};

static Receipt receipt;

static void cleanup(const char* reason) {
    if (reason && !strcmp(reason, "bridge_stop")) receipt = {};
}

static bool historyTop(BridgeUnknown* project, void* history, void* undo, void* redo = nullptr, bool checkRedo = false) {
    return history && tnSame(project, history) && partLengthHistoryTransitionBinary(history)
        && !bridge_edit::historyBusy(slot<Flag>(history,14)(history)) && bridge_edit::top<Entry>(history) == undo
        && (!checkRedo || bridge_edit::redo<Entry>(history) == redo);
}

static void refuse(FILE* f, const char* error) {
    fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void emitSnapshot(FILE* f, const Snapshot& snapshot) {
    fprintf(f, "{\"owner_ref\":\"%llx\",\"map_ref\":\"%llx\",\"collection_ref\":\"%llx\","
               "\"bar_index_basis\":\"zero_based_bar_index\",\"events\":[",
            (unsigned long long)snapshot.owner, (unsigned long long)snapshot.map,
            (unsigned long long)snapshot.collection);
    for (int i = 0; i < snapshot.count; ++i) {
        const auto& row = snapshot.rows[i];
        fprintf(f, "%s{\"event_ref\":\"%llx\",\"bar_index\":%lld,\"position_native\":%lld,\"numerator\":%u,"
                   "\"denominator\":%u,\"sub_numerators\":[%u,%u,%u,%u],\"custom_click_pattern\":%s,\"initial\":%s}",
                i ? "," : "", (unsigned long long)(row.primary + 0x20), row.bar, row.nativeTick,
                row.numerator, row.denominator, (unsigned)row.subdivisions[0], (unsigned)row.subdivisions[1],
                (unsigned)row.subdivisions[2], (unsigned)row.subdivisions[3],
                row.click ? "true" : "false", row.initial ? "true" : "false");
    }
    fputs("]}", f);
}

static const char* actionName(Action action) {
    if (action == Action::Add) return "add";
    if (action == Action::Edit) return "edit";
    return "delete";
}

static void emitOwner(FILE* f) {
    fprintf(f, "{\"project_root\":\"%llx\",\"history\":\"%llx\",\"entry\":\"%llx\",\"label\":",
            (unsigned long long)receipt.identity.root, (unsigned long long)(uintptr_t)receipt.history,
            (unsigned long long)(uintptr_t)receipt.entry.get());
    emitRenameWideJson(f, receipt.label);
    fputc('}', f);
}

static void edit(FILE* f, unsigned long long requestId, const char* wire, Action action) {
    Request request;
    if (!requestId || !parse(wire, action, request) || request.identity.pid != GetCurrentProcessId()) {
        refuse(f, "current_PID_root_and_valid_time_signature_arguments_required"); return;
    }
    if (!liveBroker) { refuse(f, "native_time_signature_project_broker_unavailable"); return; }
    if (collectNativeOrdinaryEditPending().any()) { refuse(f, "finish_pending_receipts_before_time_signature_edit"); return; }
    Ref project(currentProjectOwned());
    const auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    if ((uintptr_t)project.get() != request.identity.root || !image || !codePins(image, commonCode)
            || !slotPins(image, commonSlots) || !commandProfile(image, action)) {
        refuse(f, "active_project_or_time_signature_profile_mismatch"); return;
    }
    const char* error = nullptr;
    auto history = checkedProjectHistory(project.get(), &error);
    if (!history || !partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        refuse(f, "idle_supported_native_history_required"); return;
    }
    void* prior = bridge_edit::top<Entry>(history);
    void* redo = bridge_edit::redo<Entry>(history);
    Ref priorLease(prior ? partLengthRetainHistoryEntry(prior) : nullptr);
    if (prior && !priorLease) { refuse(f, "previous_native_history_entry_unavailable"); return; }

    Snapshot before, observed;
    Plan plan;
    if (!capture(project.get(), image, before)) { refuse(f, "complete_native_time_signature_grid_required"); return; }
    if (const auto failure = projectChange(before, request, action, plan)) { refuse(f, failure); return; }
    if (plan.noOp) {
        if (!capture(project.get(), image, observed) || !same(before, observed)
                || !historyTop(project.get(), history, prior, redo, true)) {
            refuse(f, "time_signature_or_history_changed_during_read"); return;
        }
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"no_op\":true,\"after\":", f);
        emitSnapshot(f, observed);
        fputc('}', f);
        return;
    }

    auto context = ownerContext(project.get(), before, image);
    if (!context) { refuse(f, "typed_time_signature_owner_context_required"); return; }
    auto submitRoot = qualifiedSubmitProject(project.get(), history, image);
    if (!submitRoot) { refuse(f, "scoped_native_MRoot_submit_history_required"); return; }
    Ref target;
    if (action != Action::Add) {
        const auto event = before.rows[plan.index].primary;
        target.reset(normalLeftPrimary((BridgeUnknown*)(event + 0x20), image));
        if ((uintptr_t)target.get() != event) { refuse(f, "typed_time_signature_event_identity_mismatch"); return; }
    }

    using Lookup = Result(*)(void*, const unsigned char*, void**);
    using Mode = Result(*)(void*, int);
    using Submit = void(*)(void*, void*, const wchar_t*);
    BridgeUnknown* raw = nullptr;
    const auto status = liveBroker ? slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, (void**)&raw) : NO_INTERFACE;
    Ref editView(raw);
    if (status != OK || !editView || !vtableMatches(editView.get(), image + 0x61d3c30)
            || slot<Mode>(editView.get(), 3)(editView.get(), 0) != OK) {
        refuse(f, "supported_mode_zero_edit_aggregate_required"); return;
    }
    Ref editPrimary(normalLeftPrimary(editView.get(), image));
    if (!privateAggregate(editPrimary.get(), editView.get(), image, 0)) {
        refuse(f, "empty_private_edit_aggregate_required"); return;
    }
    if (!capture(project.get(), image, observed) || !same(before, observed)
            || !historyTop(project.get(), history, prior, redo, true)) {
        refuse(f, "time_signature_or_history_changed_before_staging"); return;
    }
    auto command = buildCommand(before, plan, request, action, image);
    if (!commandMatches(before, plan, request, action, image, command.get())) {
        refuse(f, "typed_time_signature_command_construction_failed"); return;
    }
    auto group = commandGroup(std::move(command), image);
    if (!group || !capture(project.get(), image, observed) || !same(before, observed)
            || !historyTop(project.get(), history, prior, redo, true)
            || !privateAggregate(editPrimary.get(), editView.get(), image, 0)) {
        refuse(f, "time_signature_command_queue_or_precommit_guard_failed"); return;
    }

    receipt.pending = true;
    receipt.identity = request.identity;
    receipt.request = requestId;
    receipt.bar = request.bar;
    receipt.action = action;
    receipt.history = history;
    receipt.project = std::move(project);
    receipt.prior = std::move(priorLease);
    receipt.before = before;
    receipt.expected = plan.expected;
    swprintf_s(receipt.label, L"Codex time signature %u %llu", request.identity.pid, requestId);

    // Attach only to the private, typed aggregate, using the exact mode mirror
    // and group pointer slots of the host's mode-zero queue branch.
    auto privateState = (unsigned char*)editPrimary.get();
    auto groupPointer = group.release();
    const int modeMirror = 0;
    memcpy(privateState + 0x24, &modeMirror, sizeof(modeMirror));
    memcpy(privateState + 0x28, &groupPointer, sizeof(groupPointer));
    bridge_edit::submit(editView.get(), receipt.project.get(), receipt.label);

    receipt.afterRead = capture(receipt.project.get(), image, receipt.after);
    if (tnSame(receipt.project.get(), history) && partLengthHistoryTransitionBinary(history) && !bridge_edit::historyBusy(slot<Flag>(history,14)(history))) {
        auto top = bridge_edit::top<Entry>(history);
        if (top && top != prior && partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, receipt.label)) {
            receipt.entry.reset(partLengthRetainHistoryEntry(top));
        }
    }
    receipt.verified = receipt.entry && receipt.afterRead && same(receipt.expected, receipt.after);
    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"native_aggregate_submitted\":true,"
               "\"native_history_undo\":%s,\"history_ownership\":%s,\"independent_readback\":%s,"
               "\"effect_verified\":%s,\"result_unknown\":%s,\"retain_available\":%s,\"undo_available\":%s,"
               "\"requires_foreground_ui\":false,\"semantic_action\":\"%s\",\"expected_root\":\"%llx\","
               "\"bar_index\":%lld,\"mutation_request_id\":\"%llu\",\"before\":",
            receipt.verified ? "true" : "false", receipt.entry ? "true" : "false", receipt.entry ? "true" : "false",
            receipt.afterRead ? "true" : "false", receipt.verified ? "true" : "false",
            receipt.verified ? "false" : "true", receipt.verified ? "true" : "false",
            receipt.entry && receipt.afterRead ? "true" : "false", actionName(receipt.action),
            (unsigned long long)request.identity.root, request.bar, requestId);
    emitSnapshot(f, receipt.before);
    fputs(",\"after\":", f);
    if (receipt.afterRead) emitSnapshot(f, receipt.after); else fputs("null", f);
    fputs(",\"undo_owner\":", f);
    if (receipt.entry) emitOwner(f); else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, receipt.verified ? nullptr : "time_signature_submit_effect_or_history_unverified");
    fputc('}', f);
}

static bool matches(const Identity& identity, unsigned long long request) {
    return receipt.pending && receipt.request == request && receipt.identity.pid == identity.pid
        && receipt.identity.root == identity.root;
}

static void control(FILE* f, const char* wire, Control mode) {
    Identity identity;
    unsigned long long request = 0;
    if (!parseControl(wire, identity, request, mode) || identity.pid != GetCurrentProcessId()
            || !matches(identity, request) || !liveBroker || !tnSame(receipt.project.get())) {
        refuse(f, "matching_PID_active_root_and_original_time_signature_request_required"); return;
    }
    if (mode == Control::Retain) {
        if (!receipt.verified || !receipt.entry || receipt.undoAttempted) {
            refuse(f, "verified_applied_time_signature_edit_required_for_retain"); return;
        }
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"history_command_called\":false,"
                   "\"project_content_changed\":false,\"mutation_request_id\":\"%llu\",\"undo_owner\":", request);
        emitOwner(f);
        fputc('}', f);
        receipt = {};
        return;
    }

    const auto image = (const unsigned char*)GetModuleHandleW(nullptr);
    Snapshot observed;
    if (mode == Control::Acknowledge) {
        if (receipt.verified && !receipt.undoAttempted) {
            refuse(f, "unresolved_time_signature_outcome_required"); return;
        }
        Snapshot check;
        const bool stable = capture(receipt.project.get(), image, observed)
            && capture(receipt.project.get(), image, check) && same(observed, check);
        if (!tnSame(receipt.project.get())) { refuse(f, "time_signature_project_changed_during_acknowledgment"); return; }
        const char* state = "unknown";
        if (stable) {
            state = same(observed, receipt.before) ? "before_matches"
                  : same(observed, receipt.expected) ? "requested_time_signature_matches" : "different";
        }
        fprintf(f, "\"ok\":true,\"receipt_released\":true,\"unknown_effect_acknowledged\":true,"
                   "\"project_content_changed\":false,\"history_command_called\":false,\"current_frame_state\":\"%s\","
                   "\"mutation_request_id\":\"%llu\",\"current\":", state, request);
        if (stable) emitSnapshot(f, observed); else fputs("null", f);
        fputc('}', f);
        receipt = {};
        return;
    }

    const auto ownsTop = [&] {
        return receipt.entry && historyTop(receipt.project.get(), receipt.history, receipt.entry.get())
            && partLengthHistoryEntryState(receipt.entry.get(), 1) && ownedHistoryLabel(receipt.entry.get(), receipt.label);
    };
    if (receipt.undoAttempted || !receipt.afterRead || !ownsTop()
            || !capture(receipt.project.get(), image, observed) || !same(receipt.after, observed) || !ownsTop()) {
        refuse(f, "time_signature_after_frame_or_owned_history_changed_no_Undo"); return;
    }
    receipt.undoAttempted = true;
    const bool invoked = bridge_edit::step<Flag>(receipt.history,5);
    const bool readback = capture(receipt.project.get(), image, observed);
    const bool restored = invoked && readback && same(receipt.before, observed)
        && historyTop(receipt.project.get(), receipt.history, receipt.prior.get(), receipt.entry.get(), true)
        && partLengthHistoryEntryState(receipt.entry.get(), 2) && ownedHistoryLabel(receipt.entry.get(), receipt.label, 2);
    fprintf(f, "\"ok\":%s,\"history_command_called\":true,\"native_undo_called\":true,"
               "\"native_undo_verified\":%s,\"full_time_signature_map_restored\":%s,\"receipt_released\":%s,"
               "\"result_unknown\":%s,\"mutation_request_id\":\"%llu\",\"after\":",
            restored ? "true" : "false", restored ? "true" : "false", restored ? "true" : "false",
            restored ? "true" : "false", restored ? "false" : "true", request);
    if (readback) emitSnapshot(f, observed); else fputs("null", f);
    fputs(",\"error\":", f);
    jsonString(f, restored ? nullptr : "time_signature_native_undo_outcome_unverified");
    fputc('}', f);
    if (restored) receipt = {};
}
}

