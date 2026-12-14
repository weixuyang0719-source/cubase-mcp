#pragma once
#include "bridge-edit-ambient.hpp"
#include "p0_insert_preset_core.hpp"
#include "p0_insert_slots_profile.hpp"

namespace p0_insert_preset {

using namespace instrument_preset_state;
using Ref = p0_insert_slots::Ref;
using Roles = instrument_state_reader::Roles;

static constexpr const char* receiptKind = "insert_or_strip_preset_state";

struct Binding {
    void* channel = nullptr;
    void* parent = nullptr;
    void* node = nullptr;
    uintptr_t nativeSlot = 0;
    Ref channelID, slotID, instance, access;
    NativePluginUID cid{};
    Roles roles;

    bool same(const Binding& other) const {
        return channel == other.channel && parent == other.parent && node == other.node &&
               nativeSlot == other.nativeSlot && channelID == other.channelID && slotID == other.slotID &&
               instance == other.instance && access == other.access && pluginUIDEqual(cid, other.cid) &&
               instrument_state_reader::same(roles, other.roles);
    }
};

static bool accessRoles(BridgeUnknown* node, Ref& access, Roles& roles) {
    void* result = nullptr;
    if (!node || node->query(controllerAccessIID, &result) != OK || !result) return false;
    access.reset(static_cast<BridgeUnknown*>(result));
    if (!stripProcessingAccessLayout(access.get(), roles.device)) return false;
    const auto address = uintptr_t(access.get());
    auto read = [](uintptr_t base, uintptr_t offset, uintptr_t& value) {
        return base && base <= UINTPTR_MAX - offset && nativeWindowContextRead(base + offset, &value, sizeof(value)) && value;
    };
    roles.complete = read(address, 0xc8, roles.componentWrapper) &&
                     read(address, 0xd0, roles.controllerWrapper) &&
                     read(roles.componentWrapper, 0x28, roles.componentBorrowed) &&
                     read(roles.controllerWrapper, 0x28, roles.controllerBorrowed);
    return roles.complete;
}

static bool bind(void* channels, const Request& request, Binding& result, const char*& error) {
    const auto& scope = request.scope;
    error = "exactly_one_loaded_Insert_or_Strip_instance_required";
    if (request.section == Section::Inserts) {
        result.channel = pluginResolveChannel(channels, scope.serial);
        if (!result.channel || insertSlotChildren(result.channel, scope.index) != 1) return false;
        result.parent = insertSlotNode(result.channel, scope.index);
        auto read = [](uintptr_t address, void* output, size_t size) { return nativeWindowContextRead(address, output, size); };
        const auto image = uintptr_t(GetModuleHandleW(nullptr));
        if (!p0_insert_slot_profile::binary(image, read) ||
            !p0_insert_slot_profile::owner(image, uintptr_t(result.parent), result.nativeSlot, read))
            return false;
    } else {
        StripStandardSelector selector{scope.epoch, scope.serial, scope.index, 0};
        if (!stripModuleParent(channels, selector, &result.channel, &result.parent, &error) ||
            slot<int32_t(*)(void*)>(result.parent, 10)(result.parent) != 1) return false;
    }
    error = "canonical_loaded_slot_channel_and_instance_required";
    result.node = slot<void*(*)(void*, int32_t)>(result.parent, 11)(result.parent, 0);
    result.channelID.reset(pluginStandardIdentity(static_cast<BridgeUnknown*>(result.channel)));
    result.slotID.reset(pluginStandardIdentity(static_cast<BridgeUnknown*>(result.parent)));
    result.instance.reset(pluginStandardIdentity(static_cast<BridgeUnknown*>(result.node)));
    if (!result.channelID || !result.slotID || !result.instance ||
        pluginResolveChannel(channels, 0, result.channelID.get()) != result.channel) return false;

    error = "qualified_component_controller_access_roles_required";
    if (!accessRoles(static_cast<BridgeUnknown*>(result.node), result.access, result.roles)) return false;
    uintptr_t slotDevice = 0;
    if (request.section == Section::Inserts &&
        (!nativeWindowContextRead(result.nativeSlot + 0x260, &slotDevice, sizeof(slotDevice)) ||
         slotDevice != result.roles.device)) return false;

    error = "known_nonempty_typed_processor_CID_required";
    Ref selection;
    if (request.section == Section::Inserts) {
        char key[64];
        sprintf_s(key, "inserts:slot%d:effectType", scope.index + 1);
        selection.reset(parameter(result.channel, key));
    } else selection.reset(parameter(result.parent, "effectType"));
    Ref service(pluginSelectionService());
    if (!service || !effectTypeParameterSupported(selection.get()) ||
        readPluginSelection(service.get(), selection.get(), &result.cid) != OK || pluginUIDZero(result.cid))
        return false;
    error = nullptr;
    return true;
}

struct Interfaces {
    bridge_lifetime::InterfaceCodeLease componentCode, controllerCode;
    Ref component, controller;

    bool acquire(const Roles& roles) {
        instrument_state_reader::NativeOps lookup([] { return true; });
        uintptr_t componentAddress = 0, controllerAddress = 0;
        if (!lookup.acquireOfficial(roles, componentAddress, controllerAddress) ||
            !componentCode.acquire((void*)componentAddress) || !controllerCode.acquire((void*)controllerAddress)) return false;
        component.reset(lookup.component);
        controller.reset(lookup.controller);
        lookup.component = lookup.controller = nullptr;
        return true;
    }

    bool read(const Roles& roles, StripSdkStateBlob& blob, bool& componentOnly) const {
        try {
            instrument_state_reader::NativeOps fresh([] { return true; });
            uintptr_t componentAddress = 0, controllerAddress = 0;
            if (!fresh.acquireOfficial(roles, componentAddress, controllerAddress) ||
                componentAddress != uintptr_t(component.get()) || controllerAddress != uintptr_t(controller.get()))
                return false;
            struct ReleaseStream { void operator()(StripStateStream* stream) const { stream->release(); } };
            std::unique_ptr<StripStateStream, ReleaseStream> processorStream(new StripStateStream);
            std::unique_ptr<StripStateStream, ReleaseStream> controllerStream(new StripStateStream);
            blob.componentResult = slot<Result(*)(void*, void*)>(fresh.component, 13)(fresh.component, processorStream.get());
            blob.componentComplete = blob.componentResult == OK && !processorStream->failed && processorStream->refs == 1;
            if (!blob.componentComplete) return false;
            blob.controllerResult = slot<Result(*)(void*, void*)>(fresh.controller, 7)(fresh.controller, controllerStream.get());
            const bool clean = !controllerStream->failed && controllerStream->refs == 1;
            const auto kind = controllerState(uint32_t(blob.controllerResult), clean, controllerStream->bytes.size(),
                                              controllerStream->position);
            blob.controllerComplete = kind == ControllerState::Serialized;
            componentOnly = kind == ControllerState::ComponentOnly;
            blob.component = std::move(processorStream->bytes);
            if (blob.controllerComplete) blob.controller = std::move(controllerStream->bytes);
        } catch (...) {
            return false;
        }
        return blob.componentComplete && (blob.controllerComplete || componentOnly);
    }
};

struct Owned {
    Request request;
    StripReceiptOwnerLease project;
    Binding binding;
    Interfaces sdk;
    instrument_preset_state::Receipt core;
    std::unique_ptr<DurableArchive> archive;
    bool componentOnly = false;
    unsigned notifications = 0;
};

static std::shared_ptr<Owned>& owned() {
    static auto* state = new std::shared_ptr<Owned>();
    return *state;
}
static unsigned long long pendingSerial() { return owned() ? owned()->core.number : 0; }
static BridgeUnknown* ownerCanonical() { return owned() ? owned()->project.get() : nullptr; }
static void clear() { owned().reset(); }

static bool pendingOnly(unsigned long long receipt) {
    const auto pending = collectNativeEditPending(NativeEditConflictDomain::MixerParameter);
    return !pending.overflow && (receipt ?
           pending.count == 1 && pending.receiptIds[0] == receipt && !strcmp(pending.names[0], receiptKind) :
           pending.count == 0);
}

struct Session {
    using Entry = void*(*)(void*);
    using Busy = bool(*)(void*);
    void* channels = nullptr;
    const Request& request;
    unsigned long long receipt = 0;
    Ref project;
    NativeProjectActivationRuntime runtime;
    project_activation_candidate::Snapshot registry;
    void* history = nullptr;
    void* undo = nullptr;
    void* redo = nullptr;
    HWND foreground = nullptr;

    bool open(const char*& error) {
        error = "expected_PID_root_epoch_and_current_host_thread_required";
        const auto host = hostMenuOwner();
        if (!host || GetWindowThreadProcessId(host, nullptr) != GetCurrentThreadId() ||
            !p0_insert_slots::active(request.scope)) return false;
        project.reset(currentProjectOwned());
        if (!project || uintptr_t(project.get()) != request.scope.root) return false;
        foreground = GetForegroundWindow();

        error = "stable_active_project_registry_and_broker_required";
        registry = runtime.snapshot();
        if (!registry.available || registry.activeRoot != request.scope.root || registry.busy || registry.blocked ||
            !instrument_state_return_operation::brokerMatches(runtime, request.scope.root)) return false;

        history = checkedProjectHistory(project.get(), &error);
        if (!history) return false;
        error = "clean_supported_project_history_and_readable_transport_required";
        if (!partLengthHistoryTransitionBinary(history) || bridge_edit::historyBusy(slot<Busy>(history,14)(history)) ||
            !p0_insert_slots::notRecording()) return false;
        undo = bridge_edit::top<Entry>(history);
        redo = bridge_edit::redo<Entry>(history);
        error = "resolve_pending_changes_before_effect_preset";
        return pendingOnly(receipt);
    }

    bool current() {
        const char* ignored = nullptr;
        return p0_insert_slots::active(request.scope) && pendingOnly(receipt) &&
               nativeActivationSameRegistry(registry, runtime.snapshot()) &&
               instrument_state_return_operation::brokerMatches(runtime, request.scope.root) &&
               checkedProjectHistory(project.get(), &ignored) == history && !bridge_edit::historyBusy(slot<Busy>(history,14)(history)) &&
               bridge_edit::top<Entry>(history) == undo && bridge_edit::redo<Entry>(history) == redo && p0_insert_slots::notRecording();
    }

    bool resolve(Binding& fresh, const char*& error) {
        if (!current()) { error = "effect_preset_owner_or_project_state_changed"; return false; }
        if (!bind(channels, request, fresh, error)) return false;
        if (!current()) { error = "effect_preset_owner_or_project_state_changed"; return false; }
        return true;
    }

    bool matches(const Binding& original) {
        Binding fresh;
        const char* error = nullptr;
        return resolve(fresh, error) && original.same(fresh);
    }
};

struct Ops : SdkStateCalls {
    Session& session;
    const Binding& binding;
    const Interfaces& sdk;
    Identity identity;
    bool componentOnly = false;
    unsigned componentCalls = 0, controllerComponentCalls = 0, controllerCalls = 0;
    RawResult componentRaw, controllerComponentRaw, controllerRaw;

    Ops(Session& scope, const Binding& target, const Interfaces& interfaces, const std::string& fuid)
        : SdkStateCalls{interfaces.component.get(), interfaces.controller.get()}, session(scope), binding(target), sdk(interfaces),
          identity{scope.request.scope.pid, scope.request.scope.root, uintptr_t(target.slotID.get()), uintptr_t(target.channelID.get()),
                   target.roles.device, uintptr_t(component), uintptr_t(controller), fuid, true} {}

    bool current() { return session.matches(binding); }

    bool capture(Frame& output) {
        Binding fresh;
        const char* ignored = nullptr;
        StripSdkStateBlob blob;
        bool observedComponentOnly = false;
        if (!session.resolve(fresh, ignored) || !binding.same(fresh) ||
            !sdk.read(fresh.roles, blob, observedComponentOnly) || observedComponentOnly != componentOnly ||
            !session.matches(binding)) return false;
        output.identity = identity;
        output.state = {std::move(blob.component), std::move(blob.controller), true};
        return true;
    }

    int setComponent(const Bytes& bytes) {
        if (session.foreground != GetForegroundWindow() || !current()) return -1;
        ++componentCalls;
        return SdkStateCalls::setComponent(bytes, &componentRaw);
    }
    int setControllerComponent(const Bytes& bytes) {
        if (session.foreground != GetForegroundWindow() || !current()) return -1;
        ++controllerComponentCalls;
        return SdkStateCalls::setControllerComponent(bytes, &controllerComponentRaw);
    }
    int setController(const Bytes& bytes) {
        if (componentOnly || session.foreground != GetForegroundWindow() || !current()) return -1;
        ++controllerCalls;
        return SdkStateCalls::setController(bytes, &controllerRaw);
    }
};

static const char* sectionName(Section section) { return section == Section::Inserts ? "Inserts" : "Strips"; }
static const char* flag(bool value) { return value ? "true" : "false"; }

static bool localUtf8Path(const std::string& encoded, std::wstring& path) {
    if (!hexField(encoded, 6, 3400)) return false;
    auto nibble = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::string bytes(encoded.size() / 2, 0);
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = char((nibble(encoded[2 * i]) << 4) | nibble(encoded[2 * i + 1]));
        if (!bytes[i]) return false;
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0);
    if (count < 3 || count >= 16384) return false;
    path.resize(count);
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), path.data(), count) != count)
        return false;
    const wchar_t drive = path[0] | 32;
    return drive >= L'a' && drive <= L'z' && path[1] == L':' && (path[2] == L'/' || path[2] == L'\\') &&
           path.find(L':', 2) == path.npos;
}

static bool recordScope(const Owned& record, const std::wstring& path, unsigned long long receipt,
                        const std::string& fuid) {
    const auto file = path + L"/effect-preset-scope-" + std::to_wstring(receipt) + L".json";
    FILE* f = nullptr;
    if (_wfopen_s(&f, file.c_str(), L"wbx") || !f) return false;
    const auto& req = record.request;
    fprintf(f, "{\"receipt_id\":%llu,\"pid\":%u,\"root\":\"%llx\",\"track_id\":\"%llx-%u\","
               "\"section\":\"%s\",\"slot\":%d,\"processor_fuid\":\"%s\",\"original_controller_mode\":\"%s\"}",
            receipt, req.scope.pid, req.scope.root, req.scope.epoch, req.scope.serial, sectionName(req.section),
            req.scope.index, fuid.c_str(), record.componentOnly ? "component_only" : "serialized");
    bool durable = pluginJournalCommit(f, ferror(f) ? -1 : 0);
    return fclose(f) == 0 && durable;
}

static bool recordDirty(Owned& record, const char* phase, const instrument_preset_dirty::Observation& observed) {
    const auto path = record.archive->directory + L"/effect-preset-dirty-" + std::to_wstring(record.core.number) +
                      L"-" + std::to_wstring(record.notifications++) + L".json";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wbx") || !f) return false;
    fprintf(f, "{\"phase\":\"%s\",\"called\":%s,\"accepted\":%s,\"result\":%d,\"unknown\":%s}",
            phase, flag(observed.called), flag(observed.accepted), observed.result, flag(observed.unknown));
    bool durable = pluginJournalCommit(f, ferror(f) ? -1 : 0);
    return fclose(f) == 0 && durable;
}

static bool sameOwner(const Owned& record, Session& session) {
    Ref project(pluginCurrentProjectIdentity());
    return record.project.get() && record.project.get() == project.get() && session.matches(record.binding);
}

static Outcome settleObservation(Ops& ops, Owned& record, bool keep) {
    // A capture can be cancelled before any setter. A known or uncertain
    // transition may also be settled if the original frame is seen twice.
    if (keep) return instrument_preset_state::settle(ops, record.core, true, *record.archive);
    Frame now;
    Outcome failure;
    if (!doubleCapture(ops, now) || !same(now, record.core.original)) {
        failure.error = "fresh_original_effect_state_required_to_release_without_keep";
        return failure;
    }
    auto reconciled = record.core;
    reconciled.expected = std::move(now);
    reconciled.expectedKnown = true;
    auto out = instrument_preset_state::settle(ops, reconciled, true, *record.archive);
    if (out.ok) {
        record.core = std::move(reconciled);
        out.originalRestored = true;
    }
    return out;
}

static const char* verb(Action action) {
    switch (action) {
        case Action::Inspect: return "inspect";
        case Action::Capture: return "capture";
        case Action::ApplyDirty: return "apply_dirty";
        case Action::Restore: return "restore";
        case Action::Settle: return "settle";
        case Action::Retain: return "retain";
        case Action::Undo: return "undo";
    }
    return "";
}

static void emitSetterResults(FILE* f, const Outcome& outcome, const Ops* calls) {
    auto code = [&](const char* key, bool returned, int value) {
        fprintf(f, ",\"%s\":", key);
        if (returned) fprintf(f, "%d", value); else fputs("null", f);
    };
    code("component_result", outcome.componentCalls != 0, outcome.componentOutcome);
    code("controller_component_result", outcome.controllerComponentCalls != 0, outcome.controllerComponentOutcome);
    code("controller_result", outcome.controllerCalls != 0, outcome.controllerOutcome);
    auto raw = [&](const char* key, const SdkStateCalls::RawResult* value) {
        code(key, value && value->returned, value ? value->value : 0);
    };
    raw("component_setState_native_result", calls ? &calls->componentRaw : nullptr);
    raw("controller_setComponentState_native_result", calls ? &calls->controllerComponentRaw : nullptr);
    raw("controller_setState_native_result", calls ? &calls->controllerRaw : nullptr);
    fprintf(f, ",\"controller_setComponentState_not_supported\":%s", flag(outcome.controllerComponentNotSupported));
}

static void emit(FILE* f, const Request& request, const Binding* target, const Frame* observed, bool componentOnly,
                 const Outcome& outcome, unsigned long long receipt, bool released = false, bool effect = false,
                 const instrument_preset_dirty::Observation& dirty = {}, const char* focus = "null", const Ops* calls = nullptr) {
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"action\":\"%s\",\"section\":\"%s\",\"slot\":%d,\"receipt_id\":%llu,"
               "\"receipt_released\":%s,\"state_setter_called\":%s,\"result_unknown\":%s,\"effect_verified\":%s,"
               "\"original_state_bytes_verified\":%s,\"component_setState_calls\":%u,\"controller_setComponentState_calls\":%u,"
               "\"controller_setState_calls\":%u,\"host_dirty_notification_called\":%s,\"host_dirty_notification_accepted\":%s,"
               "\"foreground_window_unchanged\":%s,\"native_undo_verified\":false,\"after\":",
            flag(outcome.ok), flag(!outcome.submitted), verb(request.action), sectionName(request.section), request.scope.index,
            receipt, flag(released), flag(outcome.submitted), flag(outcome.resultUnknown), flag(effect), flag(outcome.originalRestored),
            outcome.componentCalls, outcome.controllerComponentCalls, outcome.controllerCalls,
            flag(dirty.called), flag(dirty.accepted), focus);
    if (!observed || !target) fputs("null", f);
    else {
        fprintf(f, "{\"plugin_class_id\":\"%s\",\"plugin_instance\":\"%llx\",\"component_state_bytes\":%zu,"
                   "\"component_sha256\":",
                observed->identity.processorFuid.c_str(), (unsigned long long)uintptr_t(target->instance.get()),
                observed->state.comp.size());
        jsonString(f, instrument_preset_state_native::hash(observed->state.comp).c_str());
        fprintf(f, ",\"controller_mode\":\"%s\",\"controller_state_bytes\":%zu,\"controller_sha256\":",
                componentOnly ? "component_only" : "serialized", observed->state.cont.size());
        jsonString(f, componentOnly ? nullptr : instrument_preset_state_native::hash(observed->state.cont).c_str());
        fputc('}', f);
    }
    emitSetterResults(f, outcome, calls);
    if (receipt) {
        auto wire = [&](const char* action) {
            const auto& s = request.scope;
            fprintf(f, "\"%s:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=%s:slot=%d:receipt=%llu\"",
                    action, s.pid, s.root, s.epoch, s.serial, sectionName(request.section), s.index, receipt);
        };
        fputs(",\"retain_operation\":", f);
        wire("retain_insert_plugin_preset_state");
        fputs(",\"undo_operation\":", f);
        wire("undo_insert_plugin_preset_state");
    }
    fputs(",\"error\":", f);
    jsonString(f, outcome.error.empty() ? nullptr : outcome.error.c_str());
    fputc('}', f);
}

static void run(FILE* f, void* channels, unsigned long long id, const char* operation) {
    Request request;
    const char* error = nullptr;
    auto existing = owned();
    const bool parsed = operation && parse(operation, request);
    unsigned long long receipt = existing && parsed && sameScope(request, existing->request) ? existing->core.number : 0;
    auto refuse = [&](const char* message) {
        Outcome failure;
        failure.error = message ? message : "effect_preset_scope_unverified";
        emit(f, request, nullptr, nullptr, false, failure, receipt);
    };
    if (!id || !parsed) { refuse("invalid_effect_preset_wire"); return; }
    static bool busy = false;
    if (busy) { refuse("effect_preset_request_already_running"); return; }
    struct BusyGate { bool& active; ~BusyGate() { active = false; } } busyGate{busy};
    busy = true;

    const auto action = request.action;
    const bool fresh = action == Action::Capture || action == Action::Inspect;
    if ((!fresh && (!receipt || request.scope.receipt != receipt)) ||
        (action == Action::Capture && existing)) {
        refuse("exact_original_effect_preset_receipt_required");
        return;
    }
    Session session{channels, request, receipt};
    if (!session.open(error)) { refuse(error); return; }

    if (fresh && !existing) {
        auto pending = std::make_shared<Owned>();
        pending->request = request;
        if (!session.resolve(pending->binding, error) || !pending->sdk.acquire(pending->binding.roles)) {
            refuse(error ? error : "official_component_controller_and_code_leases_required");
            return;
        }
        StripSdkStateBlob initial;
        std::string fuid;
        if (!formalProcessorFuid(pending->binding.cid, fuid) ||
            !pending->sdk.read(pending->binding.roles, initial, pending->componentOnly) || !session.matches(pending->binding)) {
            refuse("stable_component_and_exact_controller_state_support_required");
            return;
        }
        Ops ops(session, pending->binding, pending->sdk, fuid);
        ops.componentOnly = pending->componentOnly;
        if (action == Action::Inspect) {
            Outcome z;
            Frame observation;
            z.ok = doubleCapture(ops, observation);
            if (!z.ok) z.error = "stable_effect_state_required";
            emit(f, request, &pending->binding, z.ok ? &observation : nullptr, pending->componentOnly, z, 0);
            return;
        }

        NativePluginUID expected{};
        if (!parsePluginCID(request.scope.cid, &expected) || !pluginUIDEqual(expected, pending->binding.cid) ||
            request.scope.instance != uintptr_t(pending->binding.instance.get())) {
            refuse("expected_processor_CID_or_instance_changed");
            return;
        }
        Ref project(pluginCurrentProjectIdentity());
        std::wstring archivePath;
        if (!project || !pending->project.acquire(project.get()) || !localUtf8Path(request.archiveHex, archivePath)) {
            refuse("owned_project_and_local_UTF8_archive_directory_required");
            return;
        }
        pending->archive = std::make_unique<DurableArchive>(archivePath);
        auto z = instrument_preset_state::capture(ops, pending->core, id, *pending->archive, false, pending->componentOnly);
        if (z.ok && (!recordScope(*pending, archivePath, id, fuid) || !session.matches(pending->binding))) {
            z.ok = false;
            z.error = "durable_capture_scope_and_stable_target_required";
        }
        if (z.ok) owned() = pending;
        emit(f, request, &pending->binding, z.ok ? &pending->core.original : nullptr, pending->componentOnly, z, z.ok ? id : 0);
        return;
    }

    if (!existing || !sameOwner(*existing, session)) { refuse("exact_original_effect_and_project_required"); return; }
    auto& record = *existing;
    Ops ops(session, record.binding, record.sdk, record.core.original.identity.processorFuid);
    ops.componentOnly = record.componentOnly;
    if (action == Action::Inspect) {
        Frame observation;
        Outcome z;
        z.ok = doubleCapture(ops, observation);
        if (!z.ok) z.error = "current_effect_state_unverified";
        emit(f, request, &record.binding, z.ok ? &observation : nullptr, record.componentOnly, z, receipt);
        return;
    }

    const auto phase = record.core.phase;
    if (action == Action::Settle || action == Action::Retain ||
        (action == Action::Undo && (!record.core.everSetter || phase == Receipt::Restored ||
                                   phase == Receipt::RestorePartialKnown || phase == Receipt::Unknown))) {
        auto z = settleObservation(ops, record, action == Action::Retain || request.keep);
        if (z.ok) clear();
        emit(f, request, &record.binding, nullptr, record.componentOnly, z, z.ok ? 0 : receipt, z.ok);
        return;
    }

    Preset preset;
    if (action == Action::ApplyDirty) {
        std::wstring path;
        std::string message;
        if (!localUtf8Path(request.pathHex, path) || path.size() < 10 ||
            _wcsicmp(path.c_str() + path.size() - 10, L".vstpreset") ||
            !instrument_preset_state_native::readPreset(path, request.sha, preset, message)) {
            refuse(message.empty() ? "verified_local_UTF8_vstpreset_path_required" : message.c_str());
            return;
        }
        if (record.componentOnly && preset.hasCont) {
            refuse("controller_Cont_chunk_has_no_restorable_original_on_this_plugin");
            return;
        }
    }

    const auto beforeCore = record.core.phase;
    instrument_preset_dirty::Lease dirtyLease;
    auto current = [&] { return session.foreground == GetForegroundWindow() && ops.current(); };
    auto dirty = instrument_preset_dirty::acquire((BridgeUnknown*)record.binding.roles.device, current, dirtyLease);
    if (!dirty.qualified || !recordDirty(record, "qualified_before_state", dirty) || !current()) {
        refuse(dirty.error.empty() ? "stable_effect_dirty_provider_and_write_ahead_required" : dirty.error.c_str());
        return;
    }

    auto z = action == Action::ApplyDirty ? p0_insert_preset::apply(ops, record.core, preset, record.componentOnly, *record.archive) :
                                           p0_insert_preset::restore(ops, record.core, record.componentOnly, *record.archive);
    z.submitted = ops.componentCalls || ops.controllerComponentCalls || ops.controllerCalls;
    z.componentCalls = ops.componentCalls;
    z.controllerComponentCalls = ops.controllerComponentCalls;
    z.controllerCalls = ops.controllerCalls;
    if (z.submitted && record.core.expectedKnown && record.core.phase != beforeCore) {
        if (!recordDirty(record, "before_setDirty_true", dirty)) {
            z.ok = false;
            z.error = "effect_state_already_submitted_dirty_journal_failed";
        } else {
            dirty = instrument_preset_dirty::notify(dirtyLease, current);
            Frame afterDirty;
            const bool stable = doubleCapture(ops, afterDirty) && same(afterDirty, record.core.expected);
            if (!stable) {
                record.core.phase = Receipt::Unknown;
                record.core.expectedKnown = false;
            }
            const bool dirtyRecorded = recordDirty(record, "after_setDirty_true", dirty);
            const bool stateRecorded = (*record.archive)(record.core);
            if (!stable || !dirtyRecorded || !stateRecorded) {
                record.core.phase = Receipt::Unknown;
                record.core.expectedKnown = false;
                z.resultUnknown = true;
                z.ok = false;
                z.error = "after_dirty_effect_state_or_durable_record_unverified_no_replay";
            } else if (!dirty.accepted) {
                z.ok = false;
                z.resultUnknown |= dirty.unknown;
                if (z.error.empty()) z.error = dirty.error;
            }
        }
    }
    if (pendingSerial() != receipt) {
        z.ok = false;
        z.resultUnknown |= z.submitted;
        z.error = "effect_preset_original_owner_lost";
        emit(f, request, nullptr, nullptr, record.componentOnly, z, 0, false, false, {}, "null", &ops);
        return;
    }

    const auto finalFocus = GetForegroundWindow();
    const bool focusSame = finalFocus == session.foreground;
    if (!focusSame) {
        z.ok = false;
        if (z.error.empty()) z.error = "foreground_window_changed_during_effect_preset_state_call";
    }
    if (action == Action::ApplyDirty && z.ok && record.core.expectedKnown &&
        record.core.expected.state == record.core.original.state &&
        (preset.comp != record.core.original.state.comp ||
         (preset.hasCont && preset.cont != record.core.original.state.cont))) {
        z.ok = false;
        z.error = "preset_accepted_but_serialized_effect_state_unchanged";
    }
    const bool effect = z.ok && z.submitted && record.core.expectedKnown && dirty.accepted;
    Frame observation;
    if (record.core.expectedKnown) observation = record.core.expected;
    bool released = false;
    if (action == Action::Undo && z.ok) {
        auto settled = settleObservation(ops, record, false);
        if (settled.ok) { released = true; clear(); }
        else { z.ok = false; z.error = settled.error; }
    }
    emit(f, request, &record.binding, observation.state.complete ? &observation : nullptr, record.componentOnly,
         z, released ? 0 : receipt, released, effect, dirty, finalFocus || session.foreground ? flag(focusSame) : "null", &ops);
}

} // namespace p0_insert_preset
