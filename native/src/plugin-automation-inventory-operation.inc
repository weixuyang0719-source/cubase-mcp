#pragma once
// Deploy 18: read-only inventory of the existing automation lanes of one loaded Insert or Instrument plugin.
// Include after plugin-point-curve-operation.inc (owner/collection/binding helpers are all defined by then).
//
// Reuses exactly the lane-ensure join, page by page and never with create=true: the formal binding target
// (mixerAutomationBindingAcquire), the controller-access complete owner (+ the Instrument device identity
// join), the explicit SDK ParamID -> native node -> observed owner key (mixerAutomationReadBindingSDK +
// pluginOwnerKeyFields), and the owner's formal relative collection (pluginOwnerCollectionWalk), whose
// original lookup is called with create=false. Two complete scans must agree and the instance must be
// unchanged for ok=true. Nothing is set, created, selected or submitted.
#include "plugin-automation-section-core.hpp"

static void inspectPluginAutomationLanes(FILE* f, void* channels, const char* arg, bool profile, bool gui) {
    namespace pas = plugin_automation_section;
    pas::InventoryWire w;
    if (!pas::parseInventory(arg, w)) { controlError(f, "explicit_plugin_automation_inventory_scope_required"); return; }
    if (!profile || !gui) { controlError(f, "plugin_automation_inventory_requires_GUI_verified_profile"); return; }
    if (w.pid != GetCurrentProcessId()) { controlError(f, "fresh_explicit_PID_required"); return; }
    if (w.epoch != controlEpoch) { controlError(f, "stale_session_epoch"); return; }
    MixerAutomationBindingRequest r;
    r.target.epoch = w.epoch; r.target.serial = w.serial; r.target.slot = w.slot; r.target.child = 0;
    // Deploy 19: Strips (r.inserts == r.instrument == false) acquire the loaded strip module via stripStandardAcquire.
    r.inserts = w.inserts(); r.instrument = w.instrument; r.offset = w.offset; r.limit = w.limit;
    StripStandardTarget target;
    const char* error = nullptr;
    if (!mixerAutomationBindingAcquire(channels, r, target, &error)) { controlError(f, error ? error : "plugin_instance_unavailable"); return; }
    struct TargetLease { StripStandardTarget& t; ~TargetLease() { stripStandardRelease(t); } } targetLease{target};
    BridgeUnknown* project = currentProjectOwned();
    struct Lease { BridgeUnknown* p; ~Lease() { if (p) p->release(); } } projectLease{project};
    if (!project || (uintptr_t)project != w.root) { controlError(f, "exact_current_project_root_required"); return; }
    if (!automationLaneProfileVerified() || !pluginOwnerKeyConstructorProfile()) { controlError(f, "unsupported_constructor_or_lane_profile"); return; }
    BridgeUnknown* access = nullptr;
    auto aq = ((BridgeUnknown*)target.node)->query(controllerAccessIID, (void**)&access);
    Lease accessLease{access};
    void* unit = nullptr;
    if (aq != OK || !access || !mixerAutomationBindingOwner(access, &unit) || !unit) { controlError(f, "independent_controller_owner_required"); return; }
    if (w.instrument && !pluginAutomationInstrumentOwnerMatches(target, access)) { controlError(f, "Instrument_controller_owner_is_not_the_formal_device"); return; }
    const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    const uintptr_t expected = (uintptr_t)access - controller_owner1530::accessOffset;
    BridgeUnknown* owner = pluginLaneCanonical((BridgeUnknown*)expected);
    Lease ownerLease{owner};
    BridgeUnknown* generic = nullptr;
    if (!owner || project->query(genericEventID, (void**)&generic) != OK || !generic) {
        if (generic) generic->release();
        controlError(f, "plugin_owner_or_project_generic_unavailable");
        return;
    }
    Lease genericLease{generic};
    const int count = slot<int (*)(void*)>(target.controller, 8)(target.controller);
    if (count < 0 || count > 65536) { controlError(f, "invalid_controller_parameter_count"); return; }
    PluginOwnerCollectionScan a, b;
    a.target = b.target = owner;
    pluginOwnerCollectionWalk(generic, 0, base, a);
    if (!pluginOwnerCollectionComplete(a)) {
        fputs("\"ok\":false,\"read_only\":true,\"owner_collection\":", f);
        pluginOwnerEmitScanSummary(f, a, base);
        fputs(",\"error\":\"complete_owner_lane_collection_required\"}", f);
        return;
    }
    const int end = w.offset >= count ? w.offset : (w.offset + w.limit < count ? w.offset + w.limit : count);
    fprintf(f, "\"section\":\"%s\",\"slot\":%d,\"child\":0,\"read_only\":true,\"create_called\":false,"
               "\"parameter_count\":%d,\"offset\":%d,\"has_more\":%s,\"node_identity\":\"%llx\",\"controller_identity\":\"%llx\","
               "\"owner_identity\":\"%llx\",\"collection_identity\":\"%llx\",\"rows\":[",
            pas::name(w.inserts(), w.instrument), w.slot, count, w.offset, end < count ? "true" : "false",
            (unsigned long long)(uintptr_t)target.nodeIdentity, (unsigned long long)(uintptr_t)target.controllerIdentity,
            (unsigned long long)(uintptr_t)owner, (unsigned long long)(uintptr_t)a.canonicalCollection);
    int present = 0;
    for (int i = w.offset; i < end; ++i) {
        ControllerParameterInfo info{};
        const bool readable = slot<Result (*)(void*, int, ControllerParameterInfo*)>(target.controller, 9)(target.controller, i, &info) == OK;
        pas::LaneState state = pas::classify(readable, info.flags);
        uint32_t key = 0;
        long long points = -1;
        bool typed = false, pointsTruncated = false;
        if (state == pas::LaneState::Absent) {
            auto binding = mixerAutomationReadBindingSDK(unit, target.controller, i, count, info.id, expected, base);
            auto fields = pluginOwnerKeyFields((void*)binding.nativeNodeToken, expected, info.id, base);
            if (!binding.explicitSDKJoinVerified || !fields.complete) state = pas::LaneState::OwnerKeyUnavailable;
            else {
                key = fields.key;
                BridgeUnknown* lane = pluginOwnerExistingLane(a, (int)fields.key, base);
                if (lane) {
                    state = pas::LaneState::Present;
                    ++present;
                    BridgeUnknown* descriptor = pluginOwnerLaneDescriptor(lane, typed);
                    if (descriptor) descriptor->release();
                    auto it = slot<BridgeUnknown* (*)(void*)>(lane, 28)(lane);
                    if (it) {
                        points = 0;
                        while (!slot<bool (*)(void*)>(it, 4)(it)) {
                            if (!slot<BridgeUnknown* (*)(void*)>(it, 3)(it)) { points = -1; break; }
                            if (++points >= 100000) { pointsTruncated = true; break; }
                        }
                        it->release();
                    }
                    lane->release();
                }
            }
        }
        if (i > w.offset) fputc(',', f);
        fprintf(f, "{\"sdk_index\":%d,\"published_parameter_readable\":%s", i, readable ? "true" : "false");
        if (readable) {
            fprintf(f, ",\"parameter_id\":%u,\"flags\":%d,\"step_count\":%d,\"can_automate\":%s,\"read_only\":%s,\"hidden\":%s,"
                       "\"writer_eligible\":%s,\"title\":",
                    info.id, info.flags, info.stepCount, info.flags & 1 ? "true" : "false", info.flags & 2 ? "true" : "false",
                    info.flags & 16 ? "true" : "false", pas::writerEligible(info.flags, info.stepCount) ? "true" : "false");
            controllerText(f, info.title);
            fprintf(f, ",\"title_complete\":%s", mixerAutomationTextComplete(info.title) ? "true" : "false");
        }
        fprintf(f, ",\"lane\":\"%s\"", pas::laneStateName(state));
        if (key) fprintf(f, ",\"native_key\":%u", key);
        if (state == pas::LaneState::Present) {
            fprintf(f, ",\"typed_lane_role_verified\":%s,\"point_count\":", typed ? "true" : "false");
            if (points >= 0) fprintf(f, "%lld", points); else fputs("null", f);
            if (pointsTruncated) fputs(",\"point_count_truncated\":true", f);
        }
        fputc('}', f);
    }
    fputc(']', f);
    pluginOwnerCollectionWalk(generic, 0, base, b);
    const bool scansAgree = existingPluginLaneSameScans(a, b) && !a.failed;
    BridgeUnknown* after = currentProjectOwned();
    const bool projectSame = after && after == project;
    if (after) after->release();
    const bool instanceSame = mixerAutomationBindingSame(channels, r, target) &&
                              slot<int (*)(void*)>(target.controller, 8)(target.controller) == count;
    const bool ok = scansAgree && projectSame && instanceSame;
    fprintf(f, ",\"present_in_page\":%d,\"two_complete_scans_agree\":%s,\"project_unchanged\":%s,\"instance_unchanged\":%s,"
               "\"lane_lookup\":\"formal_owner_relative_collection_lookup_create_false\",\"ok\":%s,\"error\":",
            present, scansAgree ? "true" : "false", projectSame ? "true" : "false", instanceSame ? "true" : "false", ok ? "true" : "false");
    jsonString(f, ok ? nullptr : "plugin_automation_inventory_unstable_reread");
    fputc('}', f);
}
