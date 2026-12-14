#pragma once
// Build 57 (PE-verified ChannelEQProcessor fix):
// ChannelEQProcessor::process (0x4a5f6c0) caches a fast-bypass flag at [this+0x2dd] (1 when all bands are flat).
// While transport is stopped, Cubase's adapter flush (0x36eb880 -> 0x2c01910) calls process() with numSamples == 0,
// which updates the DSP parameters (IComponent::getState changes) and returns early at 0x4a5f982 WITHOUT clearing
// [this+0x2dd]. Power off->on (setActive/setProcessing) never touches [this+0x2dd]; ONLY ChannelEQProcessor::setState
// (0x4a5f0f0) recomputes [dsp+0xe1] and writes [this+0x2dd] at 0x4a5f2e8.
// Therefore, after a verified Strip EQ alias write we wait for the adapter parameter queue ([adapter+0x208]==[adapter+0x20c])
// to drain into IComponent::getState() and then call official IComponent::setState(afterBytes) under SEH -- glitch-free,
// zero slot-power automation writes, zero project switch.
// Include after p0_insert_power_native.inc, instrument-preset-state-sdk.inc, and bridge-transaction.inc.
static std::vector<unsigned char>& stripEqPreWriteStateBytes() { static std::vector<unsigned char> b; return b; }
// Build 58 (R106): POD-only SEH wrappers around every COM call in the EQ resync path (no C++ unwind objects in __try frames).
static bool stripEqQuerySeh(BridgeUnknown* obj, const unsigned char* iid, void** out, Result* outRes, const char* tag) {
  __try { *outRes = obj->query(iid, out); return true; }
  __except (bridge_edit::sehFilter(GetExceptionInformation(), tag)) { *out = nullptr; *outRes = -1; return false; }
}
static bool stripEqGetStateSeh(BridgeUnknown* comp, StripStateStream* stream, Result* outRes) {
  __try { *outRes = slot<Result(*)(void*, void*)>(comp, 13)(comp, stream); return true; }
  __except (bridge_edit::sehFilter(GetExceptionInformation(), "strip_eq_resync_get_state")) { *outRes = -1; return false; }
}
static bool stripEqReleaseSeh(BridgeUnknown* obj, const char* tag) {
  __try { obj->release(); return true; }
  __except (bridge_edit::sehFilter(GetExceptionInformation(), tag)) { return false; }
}
static bool stripEqCaptureStateGuarded(BridgeUnknown* comp, std::vector<unsigned char>& out, bool& faulted) {
  out.clear(); faulted = false;
  if (!comp) return false;
  auto* stream = new StripStateStream;
  Result res = -1;
  const bool okSeh = stripEqGetStateSeh(comp, stream, &res);
  bool complete = false;
  if (!okSeh) {
    faulted = true;
  } else if (res == OK && !stream->failed && stream->refs == 1 && !stream->bytes.empty()) {
    out = std::move(stream->bytes);
    complete = true;
  }
  stream->release();
  return complete;
}
static bool stripEqCapturePreWriteState(void* node) {
  auto& buf = stripEqPreWriteStateBytes();
  buf.clear();
  if (bridge_transaction::tainted() || bridge_edit::fault().any) return false;
  if (!node) return true;
  BridgeUnknown* access = nullptr; Result aRes = -1;
  if (!stripEqQuerySeh(reinterpret_cast<BridgeUnknown*>(node), controllerAccessIID, reinterpret_cast<void**>(&access), &aRes, "strip_eq_prewrite_access_qi"))
    return false;
  if (aRes != OK || !access) return !(bridge_transaction::tainted() || bridge_edit::fault().any);
  uintptr_t complete = 0, wrapper = 0, borrowed = 0;
  bool faulted = false;
  if (stripProcessingAccessLayout(access, complete) &&
      stripOwnerRead(reinterpret_cast<uintptr_t>(access) + 0xc8, &wrapper, 8) &&
      stripOwnerRead(wrapper + 0x28, &borrowed, 8) && borrowed) {
    BridgeUnknown* comp = nullptr; Result cRes = -1;
    if (!stripEqQuerySeh(reinterpret_cast<BridgeUnknown*>(borrowed), stripComponentIID, reinterpret_cast<void**>(&comp), &cRes, "strip_eq_prewrite_comp_qi")) {
      faulted = true;
    } else if (cRes == OK && comp) {
      std::vector<unsigned char> tmp;
      if (stripEqCaptureStateGuarded(comp, tmp, faulted) && !faulted) buf = std::move(tmp);
      if (!stripEqReleaseSeh(comp, "strip_eq_prewrite_comp_release")) faulted = true;
    }
  }
  if (!stripEqReleaseSeh(access, "strip_eq_prewrite_access_release")) faulted = true;
  return !faulted && !bridge_transaction::tainted() && !bridge_edit::fault().any;
}
static int stripEqCallSetState(BridgeUnknown* comp, const std::vector<unsigned char>& bytes) {
  return instrument_preset_state::SdkStateCalls::streamCall(comp, 12, bytes);
}
static bool stripEqResyncStateSeh(BridgeUnknown* comp, const std::vector<unsigned char>* bytes, int* outRes) {
  __try { *outRes = stripEqCallSetState(comp, *bytes); return true; }
  __except (bridge_edit::sehFilter(GetExceptionInformation(), "strip_eq_resync_set_state")) { return false; }
}
static void stripEqReactivateAfterWrite(FILE* f, void* channels, const StripStandardSelector& s) {
  std::vector<unsigned char> beforeBytes = std::move(stripEqPreWriteStateBytes());
  stripEqPreWriteStateBytes().clear();
  p0_insert_slots::Request req; req.section = p0_insert_slots::Section::Strips; req.pid = GetCurrentProcessId(); req.epoch = s.epoch; req.serial = s.serial; req.index = s.slot;
  { BridgeUnknown* project = currentProjectOwned(); req.root = (unsigned long long)(uintptr_t)project; if (project) project->release(); }
  const char* error = nullptr; p0_insert_power::State before, after;
  bool resynced = false, drained = false, stateChanged = false, tracksDrain = false;
  uint32_t flags210 = 0;
  unsigned long long waitMs = 0;
  auto report = [&](const char* why) {
    char buf[896];
    snprintf(buf, sizeof buf,
             ",\"reactivated_module\":%s,\"may_glitch\":false,\"reactivation_route\":\"channel_eq_processor_set_state_resync\","
             "\"reactivation_slot_identity\":\"strip_slot_index_of_the_alias_target\","
             "\"resync_state_drained\":%s,\"resync_state_changed\":%s,\"resync_wait_ms\":%llu,"
             "\"resync_adapter_tracks_drain\":%s,\"resync_adapter_flags_0x210\":\"%x\","
             "\"reactivation_error\":%s%s%s",
             resynced ? "true" : "false", drained ? "true" : "false", stateChanged ? "true" : "false", waitMs,
             tracksDrain ? "true" : "false", unsigned(flags210),
             why ? "\"" : "", why ? why : "null", why ? "\"" : "");
    bridge_transaction::appendReplyMembers(f, buf);
    bridge_transaction::appendReplyMembers(f, ",\"power_automation_mode_read\":false,\"power_automation_note\":\"Build 58 setState resync does not toggle slot power and writes no automation points\"");
  };
  if (bridge_transaction::tainted() || bridge_edit::fault().any) { report("session_tainted_reactivation_not_attempted"); return; }   // R90
  if (s.slot < 0 || s.slot > 5 || !p0_insert_slots::active(req)) { report("strip_slot_scope_not_active"); return; }
  if (!p0_insert_power::capture(channels, req, before, error)) { report(error ? error : "strip_power_binding_unavailable"); return; }
  if (!before.matches(true)) { report("module_was_off_left_unchanged"); return; }
  BridgeUnknown* comp = nullptr; Result qiRes = -1;
  if (!before.device.vstComponent) { report("strip_eq_component_qi_unavailable"); return; }
  if (!stripEqQuerySeh(reinterpret_cast<BridgeUnknown*>(before.device.vstComponent), stripComponentIID, reinterpret_cast<void**>(&comp), &qiRes, "strip_eq_resync_qi")) {
    report("host_fault_during_eq_qi_resync_session_tainted");
    return;
  }
  if (qiRes != OK || !comp) {
    report("strip_eq_component_qi_unavailable");
    return;
  }
  struct RelComp { BridgeUnknown* p; ~RelComp() { if (p) stripEqReleaseSeh(p, "strip_eq_resync_comp_release"); } } relComp{comp};
  // Build 58 (R105): bit 0x40 of [adapter+0x210] governs whether Vst3Adapter::flush keeps [adapter+0x20c]==[adapter+0x208].
  const bool flagsOk = before.device.adapter &&
                       nativeWindowContextRead(before.device.adapter + 0x210, &flags210, sizeof(flags210));
  tracksDrain = flagsOk && ((flags210 & 0x40u) != 0);
  std::vector<unsigned char> afterBytes;
  bool afterComplete = false, getFaulted = false;
  const uint64_t t0 = GetTickCount64();
  for (int attempt = 0; attempt < 50; ++attempt) {
    uint32_t queued = 0, flushed = 1;
    const bool qOk = before.device.adapter &&
                     nativeWindowContextRead(before.device.adapter + 0x208, &queued, sizeof(queued)) &&
                     nativeWindowContextRead(before.device.adapter + 0x20c, &flushed, sizeof(flushed));
    drained = tracksDrain && qOk && queued == flushed;
    afterComplete = stripEqCaptureStateGuarded(comp, afterBytes, getFaulted);
    if (getFaulted) {
      report("host_fault_during_eq_get_state_resync_session_tainted");
      return;
    }
    stateChanged = afterComplete && !afterBytes.empty() && !beforeBytes.empty() && afterBytes != beforeBytes;
    waitMs = GetTickCount64() - t0;
    if (afterComplete && !afterBytes.empty() &&
        (beforeBytes.empty() ? drained : (stateChanged && (!tracksDrain || drained)))) {
      break;
    }
    if (waitMs >= 250) break;
    Sleep(5);
  }
  if (!afterComplete || afterBytes.empty()) {
    report("strip_eq_after_state_capture_failed");
    return;
  }
  if (!beforeBytes.empty() && !stateChanged) {
    report("strip_eq_state_unchanged_before_resync");
    return;
  }
  if (beforeBytes.empty() && !drained) {
    report("strip_eq_prewrite_state_missing_and_queue_not_drained");
    return;
  }
  int setRes = -1;
  if (!stripEqResyncStateSeh(comp, &afterBytes, &setRes)) {
    report("host_fault_during_eq_set_state_resync_session_tainted");
    return;
  }
  if (setRes != OK) {
    report("strip_eq_set_state_returned_error");
    return;
  }
  if (!p0_insert_power::capture(channels, req, after, error)) {
    report(error ? error : "strip_power_readback_unavailable");
    return;
  }
  resynced = after.matches(true) && p0_insert_power::sameBinding(before, after);
  report(resynced ? nullptr : "module_not_on_after_eq_set_state_resync");
}
