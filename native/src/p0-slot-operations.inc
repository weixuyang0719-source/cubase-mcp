#pragma once
#include <algorithm>

namespace p0_slots {

struct Scope {
    unsigned pid = 0;
    unsigned long long root = 0;
    unsigned long long originalRequest = 0;
    StripStandardSelector target;
    bool allowForeground = false;
};

// Canonical wire keeps overflow, signs, duplicate fields, and stray suffixes out
// before looking up the active project or any Mixer object.
static bool parse(const char* op, const char* name, bool strip, bool allowForeground, Scope& out) {
    const size_t prefix = strlen(name);
    if (!op || strlen(op) >= 256 || strncmp(op, name, prefix) || op[prefix] != ':') return false;
    const char* tail = op + prefix + 1;
    auto& s = out.target;
    int used = 0;
    if (sscanf(tail, "expected_pid=%u:expected_root=%llx:track_id=%llx-%u%n",
               &out.pid, &out.root, &s.epoch, &s.serial, &used) != 4 || !used ||
        !out.pid || !out.root || !s.epoch || !s.serial) return false;
    char canonical[256];
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_id=%llx-%u",
             out.pid, out.root, s.epoch, s.serial);
    const size_t length = strlen(canonical);
    if (size_t(used) != length || strncmp(tail, canonical, length)) return false;
    tail += length;
    if (!strip) {
        if (strcmp(name, "reconcile_instrument_slot_clear")) {
            if (!*tail) return true;
            out.allowForeground = allowForeground && !strcmp(tail, ":allow_foreground_ui=1");
            return out.allowForeground;
        }
        constexpr char original[] = ":original_request=";
        if (strncmp(tail, original, sizeof(original) - 1)) return false;
        tail += sizeof(original) - 1;
        return *tail >= '1' && *tail <= '9' &&
               pluginWireUInt(tail, tail + strlen(tail), 10, ~0ull, &out.originalRequest);
    }
    constexpr char section[] = ":section=Strips:slot=";
    if (strncmp(tail, section, sizeof(section) - 1)) return false;
    tail += sizeof(section) - 1;
    if (*tail < '0' || *tail > '5') return false;
    s.slot = *tail++ - '0';
    s.child = 0;
    if (!*tail) return true;
    out.allowForeground = allowForeground && !strcmp(tail, ":allow_foreground_ui=1");
    return out.allowForeground;
}

static bool active(const Scope& scope) {
    if (scope.pid != GetCurrentProcessId() || scope.target.epoch != controlEpoch) return false;
    auto* root = currentProjectOwned();
    const bool matches = root && uintptr_t(root) == scope.root;
    if (root) root->release();
    return matches;
}

static bool uiThread() {
    const auto owner = hostMenuOwner();
    return owner && GetWindowThreadProcessId(owner, nullptr) == GetCurrentThreadId();
}

static void refuse(FILE* f, const char* error, bool requiresForeground = false) {
    fprintf(f, "\"ok\":false,\"submitted\":false,\"effect_verified\":false,"
               "\"requires_foreground_ui\":%s,\"error\":", requiresForeground ? "true" : "false");
    jsonString(f, error);
    fputc('}', f);
}

struct StripFrame {
    StripMenuOwnerState value;
    ~StripFrame() { releaseStripMenuOwner(value); }
};

struct Selection {
    void* parent = nullptr;
    BridgeUnknown* parameterObject = nullptr;
    BridgeUnknown* service = nullptr;
    NativePluginUID cid{};
    float raw = NAN;
    Result result = -1;
    ~Selection() {
        if (service) service->release();
        if (parameterObject) parameterObject->release();
    }
    Selection() = default;
    Selection(const Selection&) = delete;
    Selection& operator=(const Selection&) = delete;

    bool capture(void* node) {
        parent = node;
        parameterObject = STRIP_MODULE_PARAMETER(node, "effectType");
        if (!STRIP_MODULE_SUPPORTED(parameterObject) || !(service = STRIP_MODULE_SERVICE())) return false;
        result = STRIP_MODULE_GET(service, parameterObject, &cid);
        raw = slot<float(*)(void*)>(parameterObject, 28)(parameterObject);
        return true;
    }
    bool empty() const { return result == 1 && pluginUIDZero(cid) && raw == 0.0f; }
    bool loaded() const { return result == OK && !pluginUIDZero(cid) && std::isfinite(raw); }
};

static bool stripSelection(void* channels, const Scope& scope, void* expectedChannel,
                           Selection& value, const char** error) {
    void* channel = nullptr;
    void* module = nullptr;
    return STRIP_RECEIPT_PARENT(channels, scope.target, &channel, &module, error) &&
           channel == expectedChannel && value.capture(module) && active(scope);
}

struct StripSetFxBinding {
    uintptr_t slotOwner = 0;
    uintptr_t device = 0;
    uint32_t category = 0;

    bool sameSlot(const StripSetFxBinding& other) const {
        return slotOwner == other.slotOwner && category == other.category;
    }
};

static bool qualifyStripSetFx(const Selection& selection, StripSetFxBinding& binding) {
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t p, void* out, size_t size) { return nativeWindowContextRead(p, out, size); };
    if (!p0_insert_slot_profile::owner(image, uintptr_t(selection.parent), binding.slotOwner, read) ||
        !p0_background_plugin_load_profile::receiver(image, binding.slotOwner, false, read) ||
        uintptr_t(selection.parameterObject) != binding.slotOwner + 0x5b8) return false;

    // Strips use the APluginSlot class with native type 2 and a stock module category.
    uint32_t type = 0;
    if (!read(binding.slotOwner + 0x284, &type, sizeof(type)) || type != 2 ||
        !read(binding.slotOwner + 0x610, &binding.category, sizeof(binding.category)) ||
        binding.category < 4 || binding.category > 9 ||
        !read(binding.slotOwner + 0x260, &binding.device, sizeof(binding.device))) return false;

    const int children = slot<int32_t(*)(void*)>(selection.parent, 10)(selection.parent);
    if (selection.empty()) return !binding.device && children == 0;
    if (!selection.loaded() || !binding.device || children != 1) return false;
    auto* child = static_cast<BridgeUnknown*>(slot<void*(*)(void*, int32_t)>(selection.parent, 11)(selection.parent, 0));
    void* rawAccess = nullptr;
    if (!child || child->query(controllerAccessIID, &rawAccess) != OK || !rawAccess) return false;
    p0_insert_slots::Ref access(static_cast<BridgeUnknown*>(rawAccess));
    uintptr_t device = 0;
    return stripProcessingAccessLayout(access.get(), device) && device == binding.device;
}

static bool receiptMatches(const Scope& scope, bool clearReceipt) {
    const auto& r = stripNonemptyStateReceipt;
    return r.valid && r.clearedTarget == clearReceipt && r.ownerLease.get() &&
           uintptr_t(r.ownerLease.get()) == r.before.project && pluginSameProject(r.ownerLease.get()) &&
           r.selector.epoch == scope.target.epoch && r.selector.serial == scope.target.serial &&
           r.selector.slot == scope.target.slot && active(scope);
}

static bool stripClearAfterMatches(const StripNonemptyStateReceipt& receipt, const StripMenuOwnerState& frame,
                                   const Scope& scope, const Selection& value) {
    if (!value.empty() || !stripModuleChildShape(frame, scope.target.slot, 0, false)) return false;
    return receipt.afterOwned ? pluginUIDZero(receipt.afterCID) && stripModuleFlatEqual(receipt.after, frame) :
                               stripModuleFlatEqual(receipt.before, frame, scope.target.slot);
}

static void emitStripReceipt(FILE* f, const Scope& scope, const char* operation,
                             bool okay, bool submitted, bool verified, bool released,
                             bool foreground, const char* error, const Selection* observation = nullptr,
                             bool ownerLost = false, bool skipDiscardQuestion = false) {
    const auto& receipt = stripNonemptyStateReceipt;
    fprintf(f, "\"ok\":%s,\"operation\":", okay ? "true" : "false");
    jsonString(f, operation);
    fprintf(f, ",\"section\":\"Strips\",\"slot\":%d,\"submitted\":%s,\"effect_verified\":%s,"
               "\"receipt_released\":%s,\"receipt_pending\":%s,\"requires_foreground_ui\":%s,"
               "\"result_unknown\":%s,\"native_undo_verified\":false,\"discard_prompt_suppressed\":%s,\"after\":",
            scope.target.slot, submitted ? "true" : "false", verified ? "true" : "false",
            released ? "true" : "false", receipt.valid ? "true" : "false", foreground ? "true" : "false",
            ownerLost || (submitted && receipt.recoveryOnly && !okay) ? "true" : "false",
            submitted && skipDiscardQuestion ? "true" : "false");
    if (!observation) fputs("null", f);
    else {
        char cid[34]{};
        instrumentLoadUidText(observation->cid, cid, sizeof(cid));
        fprintf(f, "{\"empty\":%s,\"selection_result\":%d,\"raw\":",
                observation->empty() ? "true" : "false", observation->result);
        controllerNumber(f, observation->raw);
        fputs(",\"selected_class_id\":", f);
        jsonString(f, cid);
        fputc('}', f);
    }
    if (receipt.clearedTarget && receiptMatches(scope, true)) {
        if (pluginUIDZero(receipt.afterCID)) {
            fprintf(f, ",\"retain_operation\":\"retain_strip_module_clear:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=Strips:slot=%d\"",
                    scope.pid, scope.root, scope.target.epoch, scope.target.serial, scope.target.slot);
        }
        fprintf(f, ",\"undo_operation\":\"undo_strip_module_clear:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=Strips:slot=%d:allow_foreground_ui=1\"",
                scope.pid, scope.root, scope.target.epoch, scope.target.serial, scope.target.slot);
    }
    fputs(",\"error\":", f);
    if (error) jsonString(f, error);
    else fputs("null", f);
    fputc('}', f);
}

static void retainStrip(FILE* f, void* channels, unsigned long long request, const Scope& scope, bool clearReceipt) {
    const char* name = clearReceipt ? "retain_strip_module_clear" : "retain_nonempty_strip_module";
    auto fail = [&](const char* e) { emitStripReceipt(f, scope, name, false, false, false, false, false, e); };
    const auto& r = stripNonemptyStateReceipt;
    if (!receiptMatches(scope, clearReceipt) || r.clearInFlight || (!clearReceipt && !r.afterOwned)) {
        fail("owned_strip_receipt_and_matching_slot_required");
        return;
    }
    const char* error = nullptr;
    StripFrame current;
    auto fresh = [&](Selection& selection, bool& originalRemained) {
        if (!STRIP_RECEIPT_CAPTURE(channels, scope.target, current.value, &error) ||
            !stripSelection(channels, scope, current.value.channel, selection, &error)) return false;
        std::vector<unsigned char> binary;
        if (clearReceipt) {
            if (stripClearAfterMatches(r, current.value, scope, selection)) return true;
            originalRemained = !r.afterOwned && selection.loaded() && pluginUIDEqual(selection.cid, r.beforeCID) &&
                               stripModuleFlatEqual(r.before, current.value) &&
                               STRIP_BINARY_CAPTURE(channels, scope.target, binary, &error) && binary == r.beforeBlob && active(scope);
            return originalRemained;
        }
        return stripModuleFlatEqual(r.after, current.value) && selection.loaded() && pluginUIDEqual(selection.cid, r.afterCID) &&
               stripModuleChildShape(current.value, scope.target.slot, 1, true) &&
               STRIP_BINARY_CAPTURE(channels, scope.target, binary, &error) && binary == r.afterBlob && active(scope);
    };
    Selection before;
    bool beforeOriginal = false;
    if (!fresh(before, beforeOriginal)) { fail("strip_owned_after_state_changed"); return; }
    if (!STRIP_MODULE_LOAD_JOURNAL(request, clearReceipt ? "retain_clear" : "retain_nonempty_replace",
                                   scope.target, current.value, before.cid)) {
        fail("strip_retain_journal_failed");
        return;
    }
    Selection after;
    bool afterOriginal = false;
    if (!fresh(after, afterOriginal) || beforeOriginal != afterOriginal || !receiptMatches(scope, clearReceipt)) {
        fail("strip_owned_after_state_changed_after_journal");
        return;
    }
    clearStripNonemptyStateReceipt();
    emitStripReceipt(f, scope, name, !afterOriginal, false, !afterOriginal, true, false,
                     afterOriginal ? "strip_module_remained_loaded" : nullptr, &after);
}

static void clearStrip(FILE* f, void* channels, unsigned long long request, const Scope& scope) {
    constexpr char name[] = "clear_strip_module";
    const char* error = nullptr;
    StripFrame before, confirmation;
    Selection original;
    auto capture = [&](StripFrame& frame, Selection& selected) {
        return STRIP_RECEIPT_CAPTURE(channels, scope.target, frame.value, &error) &&
               stripSelection(channels, scope, frame.value.channel, selected, &error);
    };
    if (!capture(before, original)) { refuse(f, "fresh_strip_slot_selection_required"); return; }
    if (original.empty() && stripModuleChildShape(before.value, scope.target.slot, 0, false)) {
        emitStripReceipt(f, scope, name, true, false, true, false, false, nullptr, &original);
        return;
    }
    if (!original.loaded() || !stripModuleChildShape(before.value, scope.target.slot, 1, true)) {
        refuse(f, "typed_strip_module_with_single_owned_child_required");
        return;
    }
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    auto read = [](uintptr_t p, void* out, size_t size) { return nativeWindowContextRead(p, out, size); };
    StripSetFxBinding originalBinding;
    const bool skipDiscardQuestion = p0_background_plugin_load_profile::binary(image, read) &&
                                     p0_insert_slot_profile::binary(image, read) &&
                                     qualifyStripSetFx(original, originalBinding);
    const bool foreground = !skipDiscardQuestion;
    if (foreground && !scope.allowForeground) {
        refuse(f, "strip_clear_dialog_free_receiver_unverified", true);
        return;
    }
    if (skipDiscardQuestion && !p0_insert_slots::notRecording()) {
        refuse(f, "transport_unreadable_before_strip_clear");
        return;
    }
    auto inventory = collectNativeOrdinaryEditInventory();
    if (!inventory.ownerVerified || inventory.blockers.any() || inventory.recoveries.overflow) {
        refuse(f, "finish_pending_receipts_before_strip_clear", foreground);
        return;
    }
    std::vector<unsigned char> originalBytes, observedBytes;
    if (!STRIP_BINARY_CAPTURE(channels, scope.target, originalBytes, &error)) {
        refuse(f, "original_strip_component_capture_required", foreground);
        return;
    }
    const auto digest = stripBinaryIdentity(originalBytes);
    std::wstring archive;
    // Build 41 (owner: Cubase's undo is the safety net, our archive is redundant): best effort, never a precondition.
    if (!STRIP_BINARY_ARCHIVE(request, scope.target, originalBytes, digest, archive) ||
        !STRIP_MODULE_LOAD_JOURNAL(request, "before_clear_slot", scope.target, before.value, original.cid))
        archive.clear();
    Selection precommit;
    StripSetFxBinding confirmedBinding;
    if (!capture(confirmation, precommit) || !stripMenuOwnerEqual(before.value, confirmation.value) ||
        precommit.parameterObject != original.parameterObject || !precommit.loaded() || precommit.raw != original.raw ||
        !pluginUIDEqual(precommit.cid, original.cid) ||
        !STRIP_BINARY_CAPTURE(channels, scope.target, observedBytes, &error) || observedBytes != originalBytes ||
        (skipDiscardQuestion && (!qualifyStripSetFx(precommit, confirmedBinding) ||
         !originalBinding.sameSlot(confirmedBinding) || originalBinding.device != confirmedBinding.device ||
         !p0_insert_slots::notRecording())) || !active(scope)) {
        refuse(f, "original_strip_slot_changed_after_archive", foreground);
        return;
    }
    StripReceiptOwnerLease owner;
    if (!owner.acquire(confirmation.value.project)) { refuse(f, "strip_owner_lease_unavailable", foreground); return; }
    auto& receipt = stripNonemptyStateReceipt;
    receipt.ownerLease = std::move(owner);
    receipt.valid = receipt.clearedTarget = receipt.recoveryOnly = receipt.clearInFlight = true;
    receipt.clearRequest = request;
    receipt.selector = scope.target;
    receipt.before = stripModuleFlatten(before.value);
    receipt.beforeCID = original.cid;
    receipt.beforeIdentity = digest;
    receipt.beforeBlob = std::move(originalBytes);
    receipt.archivePath = std::move(archive);
    // Do not pin the plug-in/controller across its destruction. The parent slot
    // parameter, project lease and flattened before image remain owned.
    releaseStripMenuOwner(before.value);
    releaseStripMenuOwner(confirmation.value);
    if (skipDiscardQuestion) {
        // SetFx uses a zero CID for normal removal. The pinned entry checks +0x1a
        // before asking to discard the modified effect at 0x1d47030.
        p0_background_plugin_load::submit(confirmedBinding.slotOwner, NativePluginUID{}, true);
    } else STRIP_MODULE_CLEAR(precommit.parameterObject);
    if (!receipt.valid || receipt.clearRequest != request) {
        emitStripReceipt(f, scope, name, false, true, false, false, foreground,
                         "strip_clear_owner_lost_after_setter", nullptr, true, skipDiscardQuestion);
        return;
    }
    receipt.clearInFlight = false;
    StripFrame frame;
    Selection cleared;
    StripSetFxBinding afterBinding;
    const bool fresh = receiptMatches(scope, true) && capture(frame, cleared);
    const bool verified = fresh && cleared.empty() &&
                          (!skipDiscardQuestion || (qualifyStripSetFx(cleared, afterBinding) &&
                           confirmedBinding.sameSlot(afterBinding))) &&
                          stripModuleChildShape(frame.value, scope.target.slot, 0, false) &&
                          stripModuleFlatEqual(receipt.before, frame.value, scope.target.slot);
    if (verified) {
        receipt.after = stripModuleFlatten(frame.value);
        receipt.afterOwned = true;
    }
    const bool journaled = STRIP_MODULE_LOAD_JOURNAL(request, "after_clear_slot", scope.target, frame.value, cleared.cid);
    const bool unchanged = fresh && !verified && stripModuleFlatEqual(receipt.before, frame.value) &&
                           cleared.loaded() && pluginUIDEqual(cleared.cid, receipt.beforeCID) &&
                           STRIP_BINARY_CAPTURE(channels, scope.target, observedBytes, &error) &&
                           observedBytes == receipt.beforeBlob && active(scope);
    if (unchanged && journaled) clearStripNonemptyStateReceipt();
    else receipt.recoveryOnly = !(verified && journaled);
    emitStripReceipt(f, scope, name, verified && journaled, true, verified, false, foreground,
                     !journaled ? "strip_clear_after_journal_failed" :
                     verified ? nullptr : unchanged ? "strip_module_remained_loaded" : "strip_clear_effect_unknown",
                     fresh ? &cleared : nullptr, false, skipDiscardQuestion);
}

static void undoStripClear(FILE* f, void* channels, unsigned long long request, const Scope& scope) {
    if (!scope.allowForeground) { refuse(f, "strip_restore_may_display_native_plugin_ui", true); return; }
    auto& receipt = stripNonemptyStateReceipt;
    if (!receiptMatches(scope, true) || receipt.clearInFlight) { refuse(f, "owned_strip_clear_receipt_required", true); return; }
    if (!receipt.afterOwned) {
        StripFrame current;
        Selection selected;
        const char* error = nullptr;
        if (!STRIP_RECEIPT_CAPTURE(channels, scope.target, current.value, &error) ||
            !stripSelection(channels, scope, current.value.channel, selected, &error) ||
            !stripClearAfterMatches(receipt, current.value, scope, selected)) {
            refuse(f, "independent_empty_strip_readback_required_before_undo", true);
            return;
        }
        receipt.after = stripModuleFlatten(current.value);
        receipt.afterOwned = true;
    }
    const auto original = receipt.clearRequest;
    receipt.clearInFlight = true;
    const auto result = restoreNonemptyStripModule(channels, scope.target, request, true, true,
                                                   uintptr_t(scope.root));
    if (original == receipt.clearRequest) receipt.clearInFlight = false;
    emitStripReceipt(f, scope, "undo_strip_module_clear", result.ok, result.submitted,
                     result.restored, result.restored, true, result.error);
}

struct InstrumentClearPending {
    unsigned long long request = 0;
    bool inFlight = false;
    Scope scope;
    InstrumentLoadRefs refs{};
    NativePluginUID beforeCID{};
    float beforeRaw = NAN;
    vst_instrument_routing::Instrument originalBinding;
    std::vector<unsigned long long> originalLoads;
};
static InstrumentClearPending instrumentClearPending;

static bool bindInstrument(void* channels, const Scope& scope, const InstrumentLoadRefs& refs, void* target) {
    return target && refs.project && refs.identity && active(scope) && pluginSameProject(refs.project) &&
           pluginResolveChannel(channels, scope.target.serial) == target &&
           pluginResolveChannel(channels, 0, refs.identity) == target && active(scope);
}

// Independently resolve the native InstrumentTrack -> SynthSlot -> device.
// A typed zero cannot by itself establish that Cubase removed the device.
static bool instrumentDevice(const Scope& scope, const InstrumentLoadRefs& refs,
                             vst_instrument_routing::Instrument& out) {
    auto* root = currentProjectOwned();
    if (!root) return false;
    struct Release { BridgeUnknown* p; ~Release() { p->release(); } } release{root};
    if (uintptr_t(root) != scope.root || !pluginSameProject(refs.project)) return false;
    const auto tree = project_track_tree::captureOwners(root);
    if (!tree.complete) return false;
    auto read = [](uintptr_t p, void* result, size_t size) { return nativeWindowContextRead(p, result, size); };
    const auto image = uintptr_t(GetModuleHandleW(nullptr));
    unsigned matches = 0;
    for (const auto& node : tree.nodes) {
        if (!node.track || !node.type.verified || strcmp(node.type.type->kind, "native_instrument_track_event")) continue;
        vst_instrument_routing::Instrument bound;
        std::string error;
        const bool known = vst_instrument_routing::receiver(read, image, node.id, node.type.primary, bound, error);
        if (!known && error != "loaded_plugin_not_assessed_VstCtrlInternalEffect") return false;
        if (!instrument_state_return_operation::resolvedChannelCanonicalMatches((void*)bound.channel, refs.identity)) continue;
        if (!known || ++matches != 1) return false;
        out = std::move(bound);
    }
    return matches == 1 && active(scope);
}

static bool sameInstrumentSlot(const vst_instrument_routing::Instrument& before,
                               const vst_instrument_routing::Instrument& after) {
    return before.track == after.track && before.primary == after.primary && before.data == after.data &&
           before.channel == after.channel && before.slot == after.slot;
}

static bool isOriginalInstrumentLoad(const InstrumentLoadReceipt& receipt, const InstrumentClearPending& clear) {
    return receipt.live && receipt.epoch == clear.scope.target.epoch && receipt.project == clear.refs.project &&
           receipt.channel == clear.refs.identity && pluginUIDEqual(receipt.cid, clear.beforeCID);
}

static bool commitInstrumentClear(unsigned long long request, const InstrumentClearPending& clear, const char* phase,
                                  const Selection& observed, const vst_instrument_routing::Instrument* binding) {
    wchar_t path[1024];
    swprintf_s(path, L"%lsinstrument-load-journal.jsonl", bridgeDir);
    FILE* journal = nullptr;
    if (_wfopen_s(&journal, path, L"ab") || !journal) return false;
    char before[34]{};
    instrumentLoadUidText(clear.beforeCID, before, sizeof(before));
    fprintf(journal, "{\"request\":%llu,\"original_request\":%llu,\"action\":\"ordinary_clear_instrument\",\"phase\":",
            request, clear.request);
    jsonString(journal, phase);
    fprintf(journal, ",\"pid\":%u,\"root\":\"%llx\",\"track_id\":\"%llx-%u\",\"original_class_id\":\"%s\","
                     "\"observed_selection_result\":%d,\"observed_raw\":",
            clear.scope.pid, clear.scope.root, clear.scope.target.epoch, clear.scope.target.serial, before, observed.result);
    controllerNumber(journal, observed.raw);
    fprintf(journal, ",\"original_device_ref\":\"%llx\",\"empty_verified\":%s,\"original_load_receipts\":[",
            (unsigned long long)clear.originalBinding.device,
            binding && binding->empty && observed.empty() ? "true" : "false");
    bool first = true;
    for (auto id : clear.originalLoads) {
        if (!first) fputc(',', journal);
        fprintf(journal, "%llu", id);
        first = false;
    }
    fputs("]}\n", journal);
    const bool committed = pluginJournalCommit(journal, ferror(journal) ? -1 : 0);
    fclose(journal);
    return committed;
}

static void emitInstrumentClear(FILE* f, bool okay, bool submitted, bool alreadyEmpty, bool pending,
                                bool readbackVerified, const Selection* observed, const char* error,
                                unsigned long long originalRequest, bool lostOwner = false) {
    fprintf(f, "\"ok\":%s,\"slot\":\"instrument\",\"submitted\":%s,\"already_empty\":%s,"
               "\"effect_verified\":%s,\"result_unknown\":%s,\"operation_request_id\":%llu,"
               "\"requires_foreground_ui\":%s,\"native_undo_verified\":false,\"after\":",
            okay ? "true" : "false", submitted ? "true" : "false", alreadyEmpty ? "true" : "false",
            readbackVerified ? "true" : "false", pending || lostOwner ? "true" : "false", originalRequest,
            submitted ? "true" : "false");
    if (observed) {
        fprintf(f, "{\"empty\":%s,\"typed_empty\":%s,\"device_empty_verified\":%s,\"selection_result\":%d,\"raw\":",
                readbackVerified ? "true" : "false", observed->empty() ? "true" : "false",
                readbackVerified ? "true" : "false", observed->result);
        controllerNumber(f, observed->raw);
        char cid[34]{};
        instrumentLoadUidText(observed->cid, cid, sizeof(cid));
        fputs(",\"selected_class_id\":", f);
        jsonString(f, cid);
        fputc('}', f);
    } else fputs("null", f);
    if (pending) {
        const auto& clear = instrumentClearPending;
        fprintf(f, ",\"reconcile_operation\":\"reconcile_instrument_slot_clear:expected_pid=%u:expected_root=%llx:track_id=%llx-%u:original_request=%llu\"",
                clear.scope.pid, clear.scope.root, clear.scope.target.epoch, clear.scope.target.serial, clear.request);
    }
    fputs(",\"error\":", f);
    if (error) jsonString(f, error);
    else fputs("null", f);
    fputc('}', f);
}

static void releaseInstrumentClear() {
    instrumentLoadRelease(instrumentClearPending.refs);
    instrumentClearPending = {};
}

static void settleInstrumentClear(FILE* f, void* channels, unsigned long long request, const Scope& scope,
                                  void* target, bool submitted) {
    auto& clear = instrumentClearPending;
    const auto originalRequest = clear.request;
    Selection observed;
    vst_instrument_routing::Instrument binding;
    const bool fresh = bindInstrument(channels, scope, clear.refs, target) && observed.capture(target) &&
                       instrumentDevice(scope, clear.refs, binding) && sameInstrumentSlot(clear.originalBinding, binding) &&
                       bindInstrument(channels, scope, clear.refs, target);
    const bool empty = fresh && observed.empty() && binding.empty;
    const bool unchangedSelection = fresh && observed.loaded() && observed.parameterObject == clear.refs.param &&
                                    binding == clear.originalBinding && pluginUIDEqual(observed.cid, clear.beforeCID) &&
                                    observed.raw == clear.beforeRaw;
    const bool durable = (submitted || empty || unchangedSelection) &&
                         commitInstrumentClear(request, clear, submitted ? "after" : "reconciled", observed, fresh ? &binding : nullptr);
    if (empty && durable) {
        for (auto& load : instrumentLoadReceipts) {
            if (!isOriginalInstrumentLoad(load, clear)) continue;
            if (std::find(clear.originalLoads.begin(), clear.originalLoads.end(), load.number) != clear.originalLoads.end())
                instrumentLoadReleaseReceipt(load);
        }
        releaseInstrumentClear();
    } else if (unchangedSelection && durable) releaseInstrumentClear();
    const bool pending = instrumentClearPending.request == originalRequest;
    emitInstrumentClear(f, empty && durable, submitted, false, pending, empty, fresh ? &observed : nullptr,
                        empty ? (durable ? nullptr : "instrument_clear_after_journal_failed") :
                        unchangedSelection && durable ? "instrument_selection_remained_loaded" : "instrument_clear_effect_unknown",
                        originalRequest);
}

static void clearInstrument(FILE* f, void* channels, unsigned long long request, const Scope& scope, bool reconcile) {
    auto& pending = instrumentClearPending;
    if (reconcile) {
        if (!pending.request || pending.inFlight || scope.originalRequest != pending.request || pending.scope.pid != scope.pid ||
            pending.scope.root != scope.root || pending.scope.target.epoch != scope.target.epoch ||
            pending.scope.target.serial != scope.target.serial) {
            refuse(f, "exact_pending_instrument_clear_request_required");
            return;
        }
        settleInstrumentClear(f, channels, request, scope, pluginResolveChannel(channels, scope.target.serial), false);
        return;
    }

    auto inventory = collectNativeOrdinaryEditInventory();
    if (pending.request || !inventory.ownerVerified || inventory.blockers.any() || inventory.recoveries.overflow) {
        refuse(f, "finish_pending_receipts_before_instrument_clear");
        return;
    }
    auto target = pluginResolveChannel(channels, scope.target.serial);
    InstrumentLoadRefs refs{};
    refs.project = pluginCurrentProjectIdentity();
    refs.identity = pluginStandardIdentity((BridgeUnknown*)target);
    struct Release { InstrumentLoadRefs& refs; ~Release() { instrumentLoadRelease(refs); } } release{refs};
    Selection original;
    vst_instrument_routing::Instrument originalBinding;
    if (!bindInstrument(channels, scope, refs, target) || !original.capture(target) ||
        !instrumentDevice(scope, refs, originalBinding) ||
        !bindInstrument(channels, scope, refs, target)) {
        refuse(f, "fresh_typed_instrument_slot_required");
        return;
    }
    if (original.empty() && originalBinding.empty) {
        emitInstrumentClear(f, true, false, true, false, true, &original, nullptr, request);
        return;
    }
    if (!original.loaded() || originalBinding.empty) { refuse(f, "fresh_loaded_instrument_selection_required"); return; }
    if (!scope.allowForeground) { refuse(f, "ordinary_instrument_clear_without_native_dialog_unverified", true); return; }
    InstrumentClearPending transaction{};
    transaction.request = request;
    transaction.inFlight = true;
    transaction.scope = scope;
    transaction.refs.project = refs.project;
    transaction.refs.identity = refs.identity;
    transaction.beforeCID = original.cid;
    transaction.beforeRaw = original.raw;
    transaction.originalBinding = std::move(originalBinding);
    for (const auto& load : instrumentLoadReceipts) {
        if (!isOriginalInstrumentLoad(load, transaction)) continue;
        if (!load.loadVerifiedAndJournalCommitted) { refuse(f, "unverified_original_instrument_load_receipt"); return; }
        transaction.originalLoads.push_back(load.number);
    }
    if (!commitInstrumentClear(request, transaction, "before", original, &transaction.originalBinding)) {
        refuse(f, "instrument_clear_before_journal_failed");
        return;
    }
    Selection current;
    vst_instrument_routing::Instrument currentBinding;
    if (!bindInstrument(channels, scope, refs, target) || !current.capture(target) ||
        !instrumentDevice(scope, refs, currentBinding) || !(currentBinding == transaction.originalBinding) ||
        !bindInstrument(channels, scope, refs, target) || current.parameterObject != original.parameterObject ||
        !current.loaded() || !pluginUIDEqual(current.cid, original.cid) || current.raw != original.raw) {
        refuse(f, "instrument_slot_changed_before_clear");
        return;
    }
    refs.project = refs.identity = nullptr;
    original.parameterObject->addRef();
    transaction.refs.param = original.parameterObject;
    pending = std::move(transaction);
    // Same typed normalized-zero call as instrumentUnloadRun. The result is
    // observed through a newly resolved channel parameter and selection service.
    slot<void(*)(void*,float,bool)>(current.parameterObject, 29)(current.parameterObject, 0.0f, true);
    if (pending.request != request) {
        emitInstrumentClear(f, false, true, false, false, false, nullptr,
                            "instrument_clear_owner_lost_after_setter", request, true);
        return;
    }
    pending.inFlight = false;
    settleInstrumentClear(f, channels, request, scope, target, true);
}

} // namespace p0_slots

static unsigned long long p0InstrumentClearPendingSerial() { return p0_slots::instrumentClearPending.request; }
static BridgeUnknown* p0InstrumentClearOwner() { return p0_slots::instrumentClearPending.refs.project; }
static void p0ReleaseInstrumentClearPending() { p0_slots::releaseInstrumentClear(); }
