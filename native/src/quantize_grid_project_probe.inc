// The quantize GRID the project is actually using -- found through the MODEL, not the panel.
//
// THE PROBLEM THIS PROBE EXISTS FOR. `grid = 'host'` in the assistant is meant to mean "the grid the
// host is using", but every existing reader of that quantity goes through the Quantize PANEL
// (`PQuantizePanelController`): `inspect_quantize_settings` needs an hwnd for the panel, and
// `inspect_semantic_binding_class_lookup` returns `PQuantizePanelController found:false` whenever the
// panel is closed. So with the panel shut there is no host grid at all, and the caller falls back to a
// declared `bar/N` subdivision. Measured 2026-10-25: the command-enabled bits cannot substitute --
// `inspect_edit_state` reports `"active_member_readable":"undetermined"` because the radio-style set
// never disables the member already in effect.
//
// THE WAY ROUND IT. The panel is only a VIEW. The host's class registry (`inspect_class_registry:
// walkmap=1`, 1304 registrations) lists the model-layer value classes behind it, and two of them are
// created by the host itself:
//     MQuantizeGridValue     factory 0x1bfadb0   vtable RVA 0x5f43d80
//     MQuantizePresetValue   factory 0x1bfaf40   vtable RVA 0x5f447b0
// Those vtables were read from live instances created through `inspect_class_registry:find=`, then
// released. A model object exists whether or not its panel is open, so if the project holds one, the
// current grid is reachable with the panel shut.
//
// WHAT THIS OPERATION DOES, AND WHAT IT REFUSES TO DO. It reads the current project object's first
// `scanned_bytes` as qwords and reports every qword that points INSIDE the main image, together with
// the vtable RVA read from that pointer. It calls NOTHING on any object and writes nothing: the only
// host calls are the two `nativeWindowContextRead` copies per candidate. It deliberately does NOT
// guess which candidate is the quantize preset -- that identification is the caller's job, by
// comparing this reply across two known grid settings. Reporting a vtable RVA is the whole point:
// `0x5f447b0` / `0x5f43d80` appearing at a project offset is the evidence, and it is evidence a
// caller can check against its own `inspect_class_registry:find=` result rather than trust.
//
// WHY A BARE OPERATION. A payload form would need a fourth registration site (the client grammar in
// `multi_client.py`), and this probe needs no arguments: the project is the implicit target and the
// scan width is a constant. Bounded output keeps one reply readable.
//
// DEPTH 2 (2026-10-25, second attempt). Depth 1 scanned the project object itself and found 12
// image pointers, NONE of them carrying a quantize vtable -- so the value object is not a direct
// member of the project. Rather than guess a field, this version walks one level: for every
// depth-1 candidate it scans that object's first `quantizeGridProjectDepth2Bytes` as qwords and
// reads each nested object's vtable RVA. Two outputs matter:
//   * `matches` -- nested objects whose vtable RVA is exactly one of the two quantize value
//     classes. That is positive identification, not a resemblance;
//   * `vtable_histogram` -- every distinct nested vtable RVA with a count. If the two known RVAs
//     are stale (a different build), the histogram is what lets a caller re-identify the class by
//     comparing against `inspect_class_registry:find=` instead of trusting a hardcoded number.
// Both are bounded, and depth 2 STILL calls nothing on any object: no slot is invoked, no field is
// interpreted as a grid, and no claim is made that any candidate IS the quantize preset.
static const unsigned long long quantizeGridProjectScanBytes = 1024ULL;
static const unsigned quantizeGridProjectMaxCandidates = 48U;
static const unsigned quantizeGridProjectHeadDwords = 8U;
static const unsigned long long quantizeGridProjectDepth2Bytes = 256ULL;
static const unsigned quantizeGridProjectDepth2MaxRows = 512U;
static const unsigned quantizeGridProjectHistogramMax = 40U;
// The two model-layer value classes behind the Quantize panel, read 2026-10-25 from live instances
// created through `inspect_class_registry:find=` and then released. Stated as constants so the
// reply can be judged against them; the histogram is the fallback when they no longer hold.
static const unsigned long long quantizeGridVtableGridValue = 0x5f43d80ULL;
static const unsigned long long quantizeGridVtablePresetValue = 0x5f447b0ULL;

static void inspectQuantizeGridProject(FILE* f) {
    uintptr_t b = (uintptr_t)GetModuleHandleW(nullptr);
    MidiCensusImage image = midiCensusImage();
    BridgeUnknown* project = currentProjectOwned();
    if (!project) { controlError(f, "current_project_unavailable"); return; }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"operation\":\"inspect_quantize_grid_project\","
               "\"main_module_base\":\"%llx\",\"scanned_bytes\":%llu,\"candidates\":[",
            (unsigned long long)b, (unsigned long long)quantizeGridProjectScanBytes);
    unsigned emitted = 0, inImage = 0, unreadable = 0;
    bool truncated = false;
    unsigned long long firstLevel[quantizeGridProjectMaxCandidates];
    for (unsigned long long offset = 0; offset < quantizeGridProjectScanBytes; offset += 8) {
        unsigned long long qword = 0;
        if (!nativeWindowContextRead((uintptr_t)project + offset, &qword, sizeof(qword))) { ++unreadable; continue; }
        if (!qword) continue;
        if (!midiCensusInImage(image, (const void*)qword)) continue;
        ++inImage;
        if (emitted >= quantizeGridProjectMaxCandidates) { truncated = true; continue; }
        firstLevel[emitted] = qword;
        // The first qword of a host object is its vtable. Reading it is the one measurement that
        // turns "some pointer into the image" into "an object of a class the caller named".
        unsigned long long vtable = 0;
        bool vtableReadable = nativeWindowContextRead((uintptr_t)qword, &vtable, sizeof(vtable));
        unsigned long long vtableRva = vtable ? (unsigned long long)(vtable - b) : 0ULL;
        if (emitted) fputc(',', f);
        fprintf(f, "{\"offset\":%llu,\"pointer\":\"%llx\",\"vtable\":\"%llx\",\"vtable_rva\":\"%llx\","
                   "\"vtable_in_image\":%s,\"head\":[",
                offset, qword, vtable, vtableRva,
                (vtable && midiCensusInImage(image, (const void*)vtable)) ? "true" : "false");
        for (unsigned d = 0; d < quantizeGridProjectHeadDwords; ++d) {
            unsigned value = 0;
            bool read = nativeWindowContextRead((uintptr_t)qword + d * 4u, &value, sizeof(value));
            if (d) fputc(',', f);
            if (read) fprintf(f, "%u", value); else fputs("null", f);
        }
        fputs("]}", f);
        ++emitted;
    }
    fprintf(f, "],\"candidate_count\":%u,\"in_image_qwords\":%u,\"unreadable_qwords\":%u,"
               "\"truncated\":%s,\"calls_on_any_object\":0,\"writes\":0,",
            emitted, inImage, unreadable, truncated ? "true" : "false");
    // ---- depth 2: one level down, same rules, bounded ----
    unsigned long long histRva[quantizeGridProjectHistogramMax];
    unsigned histCount[quantizeGridProjectHistogramMax];
    unsigned histDistinct = 0, histOverflow = 0;
    unsigned long long matchedGrid = 0, matchedPreset = 0, depth2Rows = 0, depth2Unreadable = 0;
    unsigned long long matchAt[16];
    unsigned long long matchParent[16];
    unsigned matchIsPreset[16];
    unsigned matchCount = 0;
    // WHERE THE SCAN STOPS, RECORDED. The first depth-2 run returned depth2_rows=0 together with
    // depth2_unreadable=0, and the read primitive cannot do both (`nativeWindowContextRead` returns
    // false when the span check fails, so a failed read always lands in the unreadable counter).
    // Reasoning could not settle which of the three steps swallowed it, so the reply now records
    // them separately instead of leaving one ambiguous zero:
    //   depth2_entered      -- parents the outer loop actually visited;
    //   depth2_first_read_ok/first_qword -- whether the very first inner read worked, and what it
    //                          read. If entered>0 but first_read_ok=false, the reader is refused on
    //                          the parent address; if first_qword=0, the span is readable but empty;
    //                          if both look sane yet rows stay 0, the defect is in THIS arithmetic
    //                          (offset/base) and not in the host at all.
    unsigned long long depth2Entered = 0, depth2FirstQword = 0;
    bool depth2FirstReadOk = false, depth2FirstRecorded = false;
    for (unsigned i = 0; i < emitted; ++i) {
        ++depth2Entered;
        unsigned long long base = firstLevel[i];
        for (unsigned long long offset = 0; offset < quantizeGridProjectDepth2Bytes; offset += 8) {
            if (depth2Rows >= quantizeGridProjectDepth2MaxRows) break;
            unsigned long long qword = 0;
            bool read = nativeWindowContextRead((uintptr_t)base + offset, &qword, sizeof(qword));
            if (!depth2FirstRecorded) {
                depth2FirstRecorded = true;
                depth2FirstReadOk = read;
                depth2FirstQword = qword;
            }
            if (!read) { ++depth2Unreadable; continue; }
            if (!qword) continue;
            if (!midiCensusInImage(image, (const void*)qword)) continue;
            unsigned long long vtable = 0;
            if (!nativeWindowContextRead((uintptr_t)qword, &vtable, sizeof(vtable))) { ++depth2Unreadable; continue; }
            if (!vtable || !midiCensusInImage(image, (const void*)vtable)) continue;
            ++depth2Rows;
            unsigned long long rva = (unsigned long long)(vtable - b);
            if (rva == quantizeGridVtableGridValue) ++matchedGrid;
            if (rva == quantizeGridVtablePresetValue) ++matchedPreset;
            if ((rva == quantizeGridVtableGridValue || rva == quantizeGridVtablePresetValue)
                && matchCount < 16) {
                matchAt[matchCount] = offset;
                matchParent[matchCount] = base;
                matchIsPreset[matchCount] = (rva == quantizeGridVtablePresetValue) ? 1U : 0U;
                ++matchCount;
            }
            unsigned slot = 0;
            for (; slot < histDistinct; ++slot) if (histRva[slot] == rva) break;
            if (slot == histDistinct) {
                if (histDistinct < quantizeGridProjectHistogramMax) {
                    histRva[histDistinct] = rva; histCount[histDistinct] = 1; ++histDistinct;
                } else ++histOverflow;
            } else ++histCount[slot];
        }
    }
    fprintf(f, "\"depth2_scanned_bytes_per_parent\":%llu,\"depth2_rows\":%llu,"
               "\"depth2_unreadable\":%llu,\"depth2_objects_matched\":%u,"
               "\"depth2_entered\":%llu,\"depth2_first_read_ok\":%s,\"depth2_first_qword\":\"%llx\","
               "\"matched_grid_value\":%llu,\"matched_preset_value\":%llu,\"matches\":[",
            quantizeGridProjectDepth2Bytes, depth2Rows, depth2Unreadable, matchCount,
            depth2Entered, depth2FirstReadOk ? "true" : "false", depth2FirstQword,
            matchedGrid, matchedPreset);
    for (unsigned i = 0; i < matchCount; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "{\"parent\":\"%llx\",\"offset\":%llu,\"class\":\"%s\"}",
                matchParent[i], matchAt[i],
                matchIsPreset[i] ? "MQuantizePresetValue" : "MQuantizeGridValue");
    }
    fputs("],\"vtable_histogram\":[", f);
    for (unsigned i = 0; i < histDistinct; ++i) {
        if (i) fputc(',', f);
        fprintf(f, "{\"vtable_rva\":\"%llx\",\"count\":%u}", histRva[i], histCount[i]);
    }
    fprintf(f, "],\"vtable_histogram_distinct\":%u,\"vtable_histogram_overflow\":%u,", histDistinct, histOverflow);
    // ---- POSITIVE CONTROL: a null is only evidence if the instrument can report a non-null ----
    // The first depth-2 run returned depth2_rows=0 AND depth2_unreadable=0, which is a contradiction:
    // the depth-1 candidates' own head dwords ARE in-image pointers (head[0..1] is the object's
    // vtable qword split in two), so `base + 0` should have counted at least once. A zero from an
    // instrument that has never shown a one proves nothing, so this block runs the IDENTICAL inner
    // scan over the project object itself. Depth 1 already proves that surface yields in-image
    // qwords (this reply's own `in_image_qwords`), so:
    //     control_rows > 0  -> the depth-2 reader works, and a zero below is about the TARGET;
    //     control_rows == 0 -> the reader is broken and the depth-2 zero must not be reported as
    //                          `no quantize object at depth 2`.
    unsigned long long controlRows = 0, controlUnreadable = 0, controlScanned = 0;
    for (unsigned long long offset = 0; offset < quantizeGridProjectDepth2Bytes; offset += 8) {
        ++controlScanned;
        unsigned long long qword = 0;
        if (!nativeWindowContextRead((uintptr_t)project + offset, &qword, sizeof(qword))) { ++controlUnreadable; continue; }
        if (!qword) continue;
        if (!midiCensusInImage(image, (const void*)qword)) continue;
        unsigned long long vtable = 0;
        if (!nativeWindowContextRead((uintptr_t)qword, &vtable, sizeof(vtable))) { ++controlUnreadable; continue; }
        if (!vtable || !midiCensusInImage(image, (const void*)vtable)) continue;
        ++controlRows;
    }
    fprintf(f, "\"control_rows\":%llu,\"control_unreadable\":%llu,\"control_scanned\":%llu,"
               "\"control_interpretation\":\"%s\",",
            controlRows, controlUnreadable, controlScanned,
            controlRows > 0 ? "reader_works_a_zero_in_depth2_is_about_the_target"
                            : "READER_BROKEN_do_not_report_the_depth2_zero_as_no_such_object");
    fprintf(f, "\"how_to_identify\":\"read this twice with two known grid settings; the candidate whose "
               "head dwords change is the live quantize value. Compare vtable_rva against "
               "inspect_class_registry:find=<class> .vtable for MQuantizePresetValue / MQuantizeGridValue\","
               "\"not_done_here\":\"no object slot is called, no field is interpreted as a grid, and no "
               "claim is made that any candidate IS the quantize preset\"");
    // THE CLOSING BRACE IS NOT OPTIONAL. The first version of this op omitted it and the client
    // answered `the fresh reply is not valid JSON (Expecting ',' delimiter)` -- which reads like a
    // bridge timeout but is a malformed reply. `controlError` writes a complete object itself; a
    // handler that emits field-by-field must close it itself.
    fputc('}', f);
    project->release();
}
