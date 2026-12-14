#pragma once
#include "bridge-edit-ambient.hpp"
#include "p0_channel_automation_create_profile.hpp"
#include "p0_channel_lane_settle_core.hpp"

namespace p0_channel_automation_create {
using namespace p0_channel_automation;

enum class Action { Ensure, Retain, Undo, Reconcile, Inspect };

struct Observation {
    Binding binding;
    BridgeUnknown* parent = nullptr;
    BridgeUnknown* primaryLane = nullptr;
    void* history = nullptr;
    void* historyTop = nullptr;
    uint32_t parentFlags = 0;
    uintptr_t currentVisibleLane = 0;
    HWND foreground = nullptr;
    float raw = 0;
    float readWrite[2]{};
    std::vector<uintptr_t> children;
};

struct Receipt {
    Scope scope;
    Observation before;
    Ref historyTop, created;
    uint64_t number = 0;
    bool removalAttempted = false;
    bool removing = false;
};

static std::unique_ptr<Receipt>& owned() {
    static auto* scope = new std::unique_ptr<Receipt>();
    return *scope;
}
static uint64_t pendingSerial() { return owned() ? owned()->number : 0; }
static BridgeUnknown* ownerIdentity() { return owned() ? owned()->before.binding.project.get() : nullptr; }
static void cleanup() { owned().reset(); }

static bool pendingAllowed(uint64_t ownReceipt) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerAutomation);
    if (pending.overflow) return false;
    for (unsigned i = 0; i < pending.count; ++i) {
        if (!ownReceipt || pending.receiptIds[i] != ownReceipt ||
            strcmp(pending.names[i], "channel_automation_lane_creation")) return false;
    }
    return true;
}

static bool readChildren(Observation& state, uintptr_t base) {
    if (!automationMethodRvaV2(state.parent, 0xe8 / 8, base, listIterator)) return false;
    Ref iterator(slot<BridgeUnknown*(*)(void*, int)>(state.parent, 0xe8 / 8)(state.parent, 0));
    if (!vtable(iterator.get(), base + iteratorPrimary) ||
        !automationMethodRvaV2(iterator.get(), 0xc8 / 8, base, iteratorNext)) return false;
    std::unordered_set<uintptr_t> seen;
    for (unsigned i = 0; i <= 4096; ++i) {
        auto* child = slot<BridgeUnknown*(*)(void*)>(iterator.get(), 0xc8 / 8)(iterator.get());
        if (!child) return true;
        if (i == 4096 || !seen.insert(uintptr_t(child)).second) return false;
        state.children.push_back(uintptr_t(child));
    }
    return false;
}

static bool capture(void* channels, const Scope& scope, Observation& state, uintptr_t base, const char*& error) {
    NativeTransportState transport{};
    error = "channel_lane_transport_unreadable";
    if (!projectNotRecording(transport)) return false;
    if (!bind(channels, scope, state.binding, base, error)) return false;
    error = "channel_lane_exact_hidden_automation_collection_required";
    state.parent = reinterpret_cast<BridgeUnknown*>(uintptr_t(state.binding.collection.get()) - collectionOffset);
    uintptr_t project = 0;
    Ref projectIdentity = query(state.binding.project.get(), unknownID);
    if (!projectIdentity || !vtable(state.parent, base + collectionPrimary) ||
        !memoryRead(uintptr_t(state.parent) + collectionProject, &project, sizeof(project)) ||
        project != uintptr_t(projectIdentity.get()) ||
        !memoryRead(uintptr_t(state.parent) + collectionFlags, &state.parentFlags, sizeof(state.parentFlags)) ||
        (state.parentFlags & 0xc) ||
        !memoryRead(uintptr_t(state.parent) + collectionDisplayedLane, &state.currentVisibleLane,
                    sizeof(state.currentVisibleLane))) return false;
    if (!readChildren(state, base)) return false;
    error = "channel_lane_uninhibited_history_and_known_Read_Write_required";
    const char* why = nullptr;
    state.history = checkedProjectHistory(state.binding.project.get(), &why);
    if (!state.history || !epiHistoryProfile(state.history) ||
        slot<bool(*)(void*)>(state.history, 14)(state.history) ||
        !readWriteFlags(state.binding.channel, state.readWrite)) return false;
    state.historyTop = bridge_edit::top<void*(*)(void*)>(state.history);
    state.raw = instrumentLoadRaw(state.binding.liveParameter.get());
    state.foreground = GetForegroundWindow();

    if (state.binding.lane) {
        state.primaryLane = reinterpret_cast<BridgeUnknown*>(uintptr_t(state.binding.lane.get()) - genericOffset);
        uintptr_t parent = 0;
        error = "channel_lane_exact_leaf_membership_required";
        if (!vtable(state.primaryLane, base + lanePrimary) ||
            !memoryRead(uintptr_t(state.primaryLane) + parentOffset, &parent, sizeof(parent)) ||
            parent != uintptr_t(state.parent) ||
            std::count(state.children.begin(), state.children.end(), uintptr_t(state.primaryLane)) != 1) return false;
    }
    error = "channel_lane_scope_or_transport_changed_during_read";
    NativeTransportState after{};
    return stableProject(scope) && std::isfinite(state.raw) && projectNotRecording(after) &&
           transportHeld(after, transport) && pluginResolveChannel(channels, scope.serial) == state.binding.channel;
}

static bool sameContext(const Observation& before, const Observation& now) {
    const auto& a = before.binding;
    const auto& b = now.binding;
    return a.project == b.project && a.channel == b.channel && a.channelOwner == b.channelOwner &&
           a.owner == b.owner && a.ownerAccess == b.ownerAccess && a.liveParameter == b.liveParameter &&
           a.collection == b.collection && a.collectionIdentity == b.collectionIdentity && !strcmp(a.relative, b.relative) &&
           before.parent == now.parent && before.parentFlags == now.parentFlags &&
           before.currentVisibleLane == now.currentVisibleLane && before.history == now.history &&
           before.historyTop == now.historyTop && before.raw == now.raw && before.readWrite[0] == now.readWrite[0];
}

static bool exactBaseline(const Observation& before, const Observation& current) {
    return sameContext(before, current) && before.children == current.children && !current.primaryLane;
}

static bool emptyRemovable(const Observation& current, uintptr_t base) {
    if (!current.primaryLane || uintptr_t(current.primaryLane) == current.currentVisibleLane) return false;
    uint32_t laneFlags = 0, trackFlags = 0;
    if (!memoryRead(uintptr_t(current.primaryLane) + laneViewFlags, &laneFlags, sizeof(laneFlags)) ||
        !memoryRead(uintptr_t(current.primaryLane) + trackViewFlags, &trackFlags, sizeof(trackFlags)) ||
        (laneFlags & 0xf) || (trackFlags & 0xc000)) return false;
    if (!automationMethodRvaV2(current.binding.lane.get(), 28, base, genericPointIterator)) return false;
    Ref points(slot<BridgeUnknown*(*)(void*)>(current.binding.lane.get(), 28)(current.binding.lane.get()));
    return points && slot<bool(*)(void*)>(points.get(), 4)(points.get());
}

// Deploy 20: every predicate of the created-lane proof, measured separately. Deploy 19 measured three Sampler /
// Instrument creations (pan, mute) where the lane existed, the history boundary held and the child count rose by one,
// yet the single combined predicate failed, so no receipt action could release the receipt. The parts below say
// which predicate differs; the structural part (identity, empty, exact child delta, history) is what a settle needs.
using p0_channel_lane_settle::CreatedCheck;
using p0_channel_lane_settle::settleable;
using p0_channel_lane_settle::displayOnly;
using p0_channel_lane_settle::removable;

static bool structuralContext(const Observation& before, const Observation& now) {
    const auto& a = before.binding;
    const auto& b = now.binding;
    return a.project == b.project && a.channel == b.channel && a.channelOwner == b.channelOwner &&
           a.owner == b.owner && a.ownerAccess == b.ownerAccess && a.liveParameter == b.liveParameter &&
           a.collection == b.collection && a.collectionIdentity == b.collectionIdentity && !strcmp(a.relative, b.relative) &&
           before.parent == now.parent && before.history == now.history;
}

static bool laneHasNoPoints(const Observation& current, uintptr_t base) {
    if (!current.binding.lane || !automationMethodRvaV2(current.binding.lane.get(), 28, base, genericPointIterator)) return false;
    Ref points(slot<BridgeUnknown*(*)(void*)>(current.binding.lane.get(), 28)(current.binding.lane.get()));
    return points && slot<bool(*)(void*)>(points.get(), 4)(points.get());
}

static bool childDeltaIsOnlyLane(const std::vector<uintptr_t>& before, const Observation& state) {
    if (!state.primaryLane || before.size() + 1 != state.children.size()) return false;
    auto original = before.begin();
    for (const auto child : state.children) {
        if (child == uintptr_t(state.primaryLane)) continue;
        if (original == before.end() || *original++ != child) return false;
    }
    return original == before.end();
}

static CreatedCheck checkCreated(const Receipt& receipt, const Observation& state, uintptr_t base) {
    CreatedCheck c;
    const auto& before = receipt.before;
    c.createdIsBound = receipt.created && receipt.created == state.binding.lane;
    c.structural = structuralContext(before, state);
    c.history = before.historyTop == state.historyTop;
    c.value = before.raw == state.raw;
    c.readFlag = before.readWrite[0] == state.readWrite[0];
    c.displayedSame = before.currentVisibleLane == state.currentVisibleLane;
    c.parentFlagsSame = before.parentFlags == state.parentFlags;
    c.laneDisplayed = state.primaryLane && uintptr_t(state.primaryLane) == state.currentVisibleLane;
    c.flagsRead = state.primaryLane &&
                  memoryRead(uintptr_t(state.primaryLane) + laneViewFlags, &c.laneFlags, sizeof(c.laneFlags)) &&
                  memoryRead(uintptr_t(state.primaryLane) + trackViewFlags, &c.trackFlags, sizeof(c.trackFlags));
    c.viewFlagsClear = c.flagsRead && !(c.laneFlags & 0xf) && !(c.trackFlags & 0xc000);
    c.laneEmpty = laneHasNoPoints(state, base);
    c.childrenDelta = childDeltaIsOnlyLane(before.children, state);
    return c;
}

static void emitCheck(FILE* f, const CreatedCheck& c, const char* mode) {
    fprintf(f, ",\"verification\":{\"mode\":\"%s\",\"created_is_bound\":%s,\"structural_context_same\":%s,"
               "\"history_top_same\":%s,\"value_same\":%s,\"read_flag_same\":%s,\"displayed_lane_same\":%s,"
               "\"parent_flags_same\":%s,\"lane_empty\":%s,\"lane_displayed\":%s,\"view_flags_read\":%s,"
               "\"lane_view_flags\":\"%x\",\"track_view_flags\":\"%x\",\"children_delta_exact\":%s}",
            mode, c.createdIsBound ? "true" : "false", c.structural ? "true" : "false", c.history ? "true" : "false",
            c.value ? "true" : "false", c.readFlag ? "true" : "false", c.displayedSame ? "true" : "false",
            c.parentFlagsSame ? "true" : "false", c.laneEmpty ? "true" : "false", c.laneDisplayed ? "true" : "false",
            c.flagsRead ? "true" : "false", c.laneFlags, c.trackFlags, c.childrenDelta ? "true" : "false");
}

static bool exactCreated(const Receipt& receipt, const Observation& state, uintptr_t base) {
    if (!receipt.created || receipt.created != state.binding.lane || !sameContext(receipt.before, state) ||
        !emptyRemovable(state, base) || receipt.before.children.size()+1 != state.children.size()) return false;
    return childDeltaIsOnlyLane(receipt.before.children, state);
}

// After a compensating remove: our lane is gone, the collection holds exactly the original children, and the
// structural context and history boundary are the original ones (display state may differ and is reported).
static bool structuralBaseline(const Observation& before, const Observation& current) {
    return structuralContext(before, current) && before.historyTop == current.historyTop &&
           before.children == current.children && !current.primaryLane;
}

static bool matchingScope(const Scope& a, const Scope& b) {
    return a.pid == b.pid && a.root == b.root && a.epoch == b.epoch && a.serial == b.serial &&
           !strcmp(a.parameterKey, b.parameterKey);
}

static bool journal(const Receipt& receipt, uint64_t id, const char* stage, const Observation* state) {
    wchar_t path[1200]{};
    swprintf_s(path, L"%lschannel-automation-lane-creation-journal.jsonl", bridgeDir);
    FILE* raw = nullptr;
    _wfopen_s(&raw, path, L"ab");
    std::unique_ptr<FILE, decltype(&fclose)> log(raw, &fclose);
    if (!log) return false;
    return pluginJournalCommit(log.get(), fprintf(log.get(),
        "{\"phase\":\"%s\",\"request_id\":%llu,\"receipt\":%llu,\"pid\":%u,\"root\":\"%llx\","
        "\"channel\":\"%llx-%u\",\"parameter_key\":\"%s\",\"lane\":\"%llx\",\"children\":%zu}\n",
        stage, static_cast<unsigned long long>(id), static_cast<unsigned long long>(receipt.number),
        receipt.scope.pid, static_cast<unsigned long long>(receipt.scope.root),
        static_cast<unsigned long long>(receipt.scope.epoch), receipt.scope.serial, receipt.scope.parameterKey,
        static_cast<unsigned long long>(state ? uintptr_t(state->binding.lane.get()) : 0),
        state ? state->children.size() : 0));
}

static void emit(FILE* f, bool success, bool submitted, bool released,
                 const Receipt& receipt, const Observation* after, const char* error,
                 const CreatedCheck* check = nullptr, const char* mode = nullptr) {
    fprintf(f, "\"ok\":%s,\"mutation_submitted\":%s,\"effect_verified\":%s,\"receipt\":%llu,"
               "\"receipt_released\":%s,\"parameter_key\":\"%s\",\"after\":",
            success ? "true" : "false", submitted ? "true" : "false", success ? "true" : "false",
            static_cast<unsigned long long>(receipt.number), released ? "true" : "false", receipt.scope.parameterKey);
    if (after) {
        fprintf(f, "{\"lane_present\":%s,\"stored_native_key\":%u,\"lane\":\"%llx\","
                   "\"automation_child_count\":%zu,\"history_boundary_preserved\":%s}",
                after->primaryLane ? "true" : "false", receipt.scope.parameter.key,
                static_cast<unsigned long long>(uintptr_t(after->binding.lane.get())), after->children.size(),
                after->historyTop == receipt.before.historyTop ? "true" : "false");
    } else fputs("null", f);
    if (check) emitCheck(f, *check, mode ? mode : "unverified");
    fputs(",\"recovery_kind\":\"owned_native_empty_lane_compensation\",\"settle_contract\":\"v20_structural\",\"error\":", f);
    jsonString(f, error);
    fputc('}', f);
}

static void run(FILE* f, void* channels, uint64_t id, const char* wire, Action action, bool dispatcherThread) {
    const auto base = uintptr_t(GetModuleHandleW(nullptr));
    if (!dispatcherThread || !id || !automationLaneProfileVerified() || !binary(base, memoryRead) ||
        !pluginLaneCreateSourceProfile(base) || !createBinary(base, memoryRead)) {
        controlError(f, "channel_lane_exact_dispatch_and_native_factory_profile_required");
        return;
    }

    const char* error = nullptr;
    if (action == Action::Inspect) {
        // Read-only: the owned creation receipt (if any) and every created-lane predicate against a fresh capture.
        Scope scope;
        if (!parseScope(wire, scope) || !stableProject(scope)) {
            controlError(f, "channel_lane_receipt_inspect_exact_scope_required");
            return;
        }
        const auto& held = owned();
        fprintf(f, "\"ok\":true,\"read_only\":true,\"settle_contract\":\"v20_structural\",\"owned_receipt\":%llu,"
                   "\"owned_parameter_key\":",
                static_cast<unsigned long long>(held ? held->number : 0));
        jsonString(f, held ? held->scope.parameterKey : "");
        const bool same = held && matchingScope(scope, held->scope);
        fprintf(f, ",\"scope_matches_owned\":%s", same ? "true" : "false");
        Observation fresh;
        if (same && capture(channels, scope, fresh, base, error)) {
            const auto c = checkCreated(*held, fresh, base);
            fprintf(f, ",\"lane_present\":%s,\"automation_child_count\":%zu,\"exact_created\":%s,\"settleable\":%s,"
                       "\"structural_baseline\":%s",
                    fresh.primaryLane ? "true" : "false", fresh.children.size(),
                    exactCreated(*held, fresh, base) ? "true" : "false", settleable(c) ? "true" : "false",
                    structuralBaseline(held->before, fresh) ? "true" : "false");
            emitCheck(f, c, "inspect");
        } else if (same) {
            fputs(",\"capture_error\":", f);
            jsonString(f, error);
        }
        fputc('}', f);
        return;
    }
    if (action == Action::Ensure) {
        auto next = std::make_unique<Receipt>();
        if (!parseScope(wire, next->scope) || !stableProject(next->scope) || owned() || !pendingAllowed(0)) {
            controlError(f, "channel_lane_exact_scope_and_no_pending_write_required");
            return;
        }
        if (!capture(channels, next->scope, next->before, base, error)) {
            controlError(f, error);
            return;
        }
        if (next->before.primaryLane) {
            Observation fresh;
            const bool stable = capture(channels, next->scope, fresh, base, error) &&
                                sameContext(next->before, fresh) && next->before.children == fresh.children &&
                                next->before.primaryLane == fresh.primaryLane;
            emit(f, stable, false, false, *next, stable ? &fresh : nullptr,
                 stable ? nullptr : "channel_lane_existing_lane_changed_during_observation");
            return;
        }
        next->number = id;
        next->historyTop.reset(next->before.historyTop ? epiRetainHistoryEntry(next->before.historyTop) : nullptr);
        if ((next->before.historyTop && !next->historyTop) ||
            !journal(*next, id, "before_create", &next->before)) {
            controlError(f, "channel_lane_owned_history_and_durable_create_intent_required");
            return;
        }
        Observation before;
        if (!capture(channels, next->scope, before, base, error) || !exactBaseline(next->before, before) ||
            before.foreground != next->before.foreground || !pendingAllowed(0)) {
            controlError(f, "channel_lane_exact_absent_baseline_changed_before_create");
            return;
        }
        owned() = std::move(next);
        auto& receipt = *owned();
        auto* collection = before.binding.collection.get();
        auto* returned = slot<BridgeUnknown*(*)(void*, const char*, int, bool)>(collection, 3)(
            collection, before.binding.relative, int(receipt.scope.parameter.key), true);
        receipt.created = query(returned, genericEventID);
        Observation after;
        const bool observed = capture(channels, receipt.scope, after, base, error);
        CreatedCheck check;
        if (observed) check = checkCreated(receipt, after, base);
        const bool exact = observed && exactCreated(receipt, after, base);
        const bool display = observed && !exact && displayOnly(check);
        const bool effect = (exact || display) && before.foreground == after.foreground;
        const bool logged = journal(receipt, id, effect ? (exact ? "after_create" : "after_create_display_only")
                                                        : "unverified_create", observed ? &after : nullptr);
        emit(f, effect && logged, true, false, receipt, observed ? &after : nullptr,
             effect && logged ? nullptr : "channel_lane_create_requires_receipt_recovery_no_replay",
             observed ? &check : nullptr, exact ? "exact" : display ? "display_only" : "unverified");
        return;
    }

    PointReceiptRequest request;
    if (!parsePointReceipt(wire, request) || !owned() || request.number != owned()->number ||
        !matchingScope(request.scope, owned()->scope) || !stableProject(request.scope) ||
        !pendingAllowed(request.number) || owned()->removing) {
        controlError(f, "channel_lane_exact_process_project_channel_and_receipt_required");
        return;
    }
    auto& receipt = *owned();
    Observation before, fresh;
    const bool ready = capture(channels, request.scope, before, base, error) &&
                       capture(channels, request.scope, fresh, base, error) &&
                       sameContext(before, fresh) && before.foreground == fresh.foreground &&
                       before.children == fresh.children && before.primaryLane == fresh.primaryLane &&
                       pendingAllowed(request.number);
    if (!ready) {
        emit(f, false, false, false, receipt, nullptr, "channel_lane_receipt_readback_incomplete");
        return;
    }

    const CreatedCheck check = checkCreated(receipt, fresh, base);
    if (action == Action::Retain || action == Action::Reconcile) {
        // Retain settles our lane when it is exactly the one empty lane we added (identity, empty, exact child delta,
        // unchanged structural context and history boundary); display / value / Read differences are reported, not
        // left as a receipt only a Cubase restart could clear. Reconcile settles a structurally restored baseline.
        const bool exact = action == Action::Retain ? exactCreated(receipt, fresh, base) : exactBaseline(receipt.before, fresh);
        const bool relaxed = !exact && (action == Action::Retain ? settleable(check) : structuralBaseline(receipt.before, fresh));
        const bool settled = exact || relaxed;
        const char* stage = action == Action::Retain ? (exact ? "retain" : "retain_settled_with_differences")
                                                     : (exact ? "reconcile" : "reconcile_settled_with_differences");
        const bool verified = settled && journal(receipt, id, stage, &fresh);
        emit(f, verified, false, verified, receipt, &fresh,
             verified ? nullptr : "channel_lane_receipt_state_or_journal_unconfirmed", &check,
             exact ? "exact" : relaxed ? "settled_with_differences" : "unverified");
        if (verified) cleanup();
        return;
    }

    // Compensating remove of our own empty lane. A lane Cubase is displaying is never removed underneath the
    // view: retain settles it instead.
    if (receipt.removalAttempted || !(exactCreated(receipt, fresh, base) || removable(check)) ||
        !journal(receipt, id, "before_compensating_remove", &fresh)) {
        emit(f, false, false, false, receipt, &fresh,
             check.laneDisplayed && settleable(check) ? "channel_lane_displayed_retain_settles_it"
                                                      : "channel_lane_undo_requires_exact_empty_leaf_and_original_history",
             &check, "unverified");
        return;
    }
    receipt.removalAttempted = receipt.removing = true;
    using Remove = bool(*)(void*, void*);
    const bool invoked = reinterpret_cast<Remove>(base + nativeRemoveTrack)(fresh.primaryLane, fresh.parent);
    receipt.removing = false;
    Observation after;
    const bool afterCaptured = capture(channels, request.scope, after, base, error);
    const bool restored = invoked && afterCaptured &&
                          (exactBaseline(receipt.before, after) || structuralBaseline(receipt.before, after)) &&
                          after.foreground == fresh.foreground;
    const bool logged = journal(receipt, id, restored ? "after_compensating_remove" : "unverified_remove",
                                afterCaptured ? &after : nullptr);
    emit(f, restored && logged, true, restored && logged, receipt, afterCaptured ? &after : nullptr,
         restored && logged ? nullptr : "channel_lane_compensation_requires_reconcile_no_replay");
    if (restored && logged) cleanup();
}

} // namespace p0_channel_automation_create
