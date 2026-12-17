#pragma once
// Deploy 30. Include after mixer-parameter-display-values-operation.inc (mixerAutomationBindingParse/Acquire/Same,
// stripStandardRelease, ControllerParameterInfo).
//
//   inspect_plugin_parameter_values:<epochHex>-<serial>:section=Inserts|Strips|Instrument:slot=N:child=M:ids=<id,..|all>
//       [:offset=K:limit=L (ids=all only, L<=256)][:format=<id>@<binary32 hex>,...][:parse=<id>@<utf16 hex>,...][:steps=1]
//     READ ONLY. One exchange: ParameterInfo (title, short title, units, step count, default, unit, flags) + current
//     normalized + getParamStringByValue(current) + normalizedParamToPlain for many ids; getParamStringByValue for
//     caller-given normalized values (format=); getParamValueByString for caller text (parse=); every step label of
//     list/stepped parameters with <=128 steps (steps=1).
//   inspect_plugin_program_lists:<same head>:section=..:slot=..:child=..[:list=<id>[:offset=K][:limit=L<=512]]
//     READ ONLY. IUnitInfo units, program lists (+ one list's program names), kIsProgramChange parameters,
//     IMidiMapping program-change (CC 130) assignment per channel. No setter, no selectUnit, no program change.
// Same target gates as inspect_mixer_parameter_display_values (fresh epoch/serial, official controller by exact QI;
// Instrument via the formal session in metadata mode, so it may run while the transport plays).
//   resolve_plugin_parameter_display:<same body as inspect_plugin_parameter_values>
//     Build 54.1 (Round 21, R92): the OPT-IN probe. A WRITE (not a registered read: refused in read_batch; the taint,
//     ledger and take rules of writes apply): for a parameter classified Needs (plugin_parameter_values::classifyProbe)
//     the value is set on the edit controller, its text read and the captured value restored (one retry). Refused while
//     the transport plays or records (or its state is unreadable): nothing set. A failed restore answers ok:false with
//     restore_failures [{id, original_normalized, current_normalized}]. inspect_plugin_parameter_values never sets.
//   D151 (plugin_target_identity_v1): all three accept the optional expected-target guard fields
//     expected_pid=<dec>:expected_root=<hex>:node=<hex>:controller=<hex> (plugin-target-guard.hpp). When the target
//     this request acquired is another project root / node / controller the answer is plugin_target_project_changed or
//     plugin_target_instance_changed with write_attempted:false, setter_called:false, probe_sets:0, restore_failures:[]
//     and the expected and observed tokens: checked before the first set, so there is nothing to restore.
#include "plugin-parameter-values-core.hpp"

// R92 #3: the probe runs only while the transport is known stopped and not recording. nullptr = allowed.
static const char* pluginProbeTransportRefusal() {
    NativeTransportState s{}; const char* error = nullptr;
    if (!readNativeTransport(s, &error)) return "probe_refused_transport_state_unreadable";
    if (s.playing || s.recording) return "probe_refused_transport_playing_or_recording";
    return nullptr;
}

static void pluginParameterValuesOperation(FILE* f, void* channels, const char* body, bool programs, bool guiLease, bool probe = false) {
    plugin_parameter_values::Wire w;
    if (const char* e = plugin_parameter_values::parse(body, w, programs)) { controlError(f, e); return; }
    if (!guiLease) { controlError(f, "host_UI_thread_required"); return; }
    if (probe && !programs) {   // R92 #3: clean refusal before anything is acquired or set
        if (const char* refused = pluginProbeTransportRefusal()) { fputs("\"write_attempted\":false,\"setter_called\":false,", f); controlError(f, refused); return; }
    }
    MixerAutomationBindingRequest r;
    const std::string wire = plugin_parameter_values::bindingWire(w);
    if (!mixerAutomationBindingParse(wire.c_str(), r, true)) { controlError(f, "target_head_rejected_by_the_binding_gate"); return; }
    StripStandardTarget target; const char* error = nullptr;
    if (!mixerAutomationBindingAcquire(channels, r, target, &error)) { controlError(f, error ? error : "official_controller_unavailable"); return; }
    struct Cleanup { StripStandardTarget& t; ~Cleanup() { stripStandardRelease(t); } } cleanup{target};
    // D151 (plugin_target_identity_v1): the caller's expected root / node / controller against the target this request
    // holds, before the table is read and, for the probe, before any setParamNormalized. The probe's sets and its
    // restore all go to target.controller (owned for the whole call), so a guard that holds here also fixes the object
    // the restore is addressed to; a guard that fails answers with nothing set and nothing to restore.
    if (w.guard.present) {
        BridgeUnknown* root = currentProjectOwned();
        const unsigned long long observedRoot = (unsigned long long)(uintptr_t)root, observedNode = (unsigned long long)(uintptr_t)target.nodeIdentity,
                                 observedController = (unsigned long long)(uintptr_t)target.controllerIdentity;
        if (root) root->release();
        if (const char* changed = plugin_target_guard::compare(w.guard, GetCurrentProcessId(), observedRoot, observedNode, observedController)) {
            plugin_target_guard::emitRefusalMembers(f, w.guard, GetCurrentProcessId(), observedRoot, observedNode, observedController);
            fprintf(f, "\"probe_sets\":0,\"restore_failures\":[],\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\",", observedNode, observedController);
            controlError(f, changed);
            return;
        }
    }
    const bool probing = probe && !programs;
    fprintf(f, "\"read_only\":%s,\"operation\":\"%s\",\"section\":\"%s\",\"slot\":%d,\"child\":%d,\"controller_source\":", probing ? "false" : "true",
            programs ? "inspect_plugin_program_lists" : probing ? "resolve_plugin_parameter_display" : "inspect_plugin_parameter_values", w.section.c_str(), w.slot, w.child);
    jsonString(f, target.controllerSource);
    fprintf(f, ",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"",
            (unsigned long long)(uintptr_t)target.nodeIdentity, (unsigned long long)(uintptr_t)target.controllerIdentity);
    plugin_target_guard::emitVerifiedMember(f, w.guard, "at_target_acquisition_before_any_read_or_set");
    fputc(',', f);
    bool complete = true;
    plugin_parameter_values::ProbeCtx ctx; ctx.enabled = probing;
    if (programs) plugin_parameter_values::emitPrograms(f, target.controller, w);
    else complete = plugin_parameter_values::emitValues(f, target.controller, w, &ctx);
    const bool same = mixerAutomationBindingSame(channels, r, target);
    const bool restoreFailed = !ctx.failures.empty();
    if (probing) { fprintf(f, ",\"probe_sets\":%d,\"host_undo_entry\":false,\"setter\":\"IEditController::setParamNormalized\"", ctx.sets); plugin_parameter_values::emitRestoreFailures(f, ctx); }
    fprintf(f, ",\"target_unchanged\":%s,\"setter_called\":%s,\"calls_guarded\":\"access_violation_per_call\",\"ok\":%s,\"error\":", same ? "true" : "false", ctx.sets ? "true" : "false",
            complete && same && !restoreFailed ? "true" : "false");
    jsonString(f, restoreFailed ? "probe_restore_failed_after_retry_see_restore_failures" : !complete ? "parameter_table_unreadable" : !same ? "loaded_instance_changed_during_read" : nullptr);
    fputc('}', f);
}
