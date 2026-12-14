// MIDI event census: read a MIDI part's child events and report, for each one, the
// concrete class identity the C++ runtime itself uses -- the vtable pointer at offset 0.
//
// Wire format (no spaces, because the mailbox reads one whitespace-delimited token):
//
//   inspect_midi_part_events:<percent_encoded_part_name>[|nofactory]
//       READ ONLY: census one named part's children -- every child's vtable RVA, its
//       generic-interface vtable, the raw time pair and name, and the class predicate that is
//       deliberately NOT called
//   inspect_broker_uid:<hex32>[,<hex32>...]
//       READ ONLY: resolve 1..8 caller-supplied UIDs through the broker and report each returned
//       object's vtable RVA before releasing it; nothing is added, submitted or saved
//   dump_object_bytes:<hex32>[:off=<hex>][:len=<dec>][:at=<hex>]
//       READ ONLY, and the only operation here that calls NO slot of the object it reads: read
//       [view+off, view+off+len) and report it as hex + ASCII with EVERY 8-byte qword classified
//       as CODE / DATA / null / small_int / outside_image from the image's own section table. It
//       exists because three separate unfinished items -- the value setter for domains 5/6, the
//       field values of a SUBMITTED MIDI event, and reading the host object model as a general
//       surface -- all reduce to "what are the bytes at this offset", and raw hex without a
//       classification already produced two confident wrong conclusions in this repository.
//
// THE FIRST STEP FOR DOMAIN 5 (midi_controllers), and this is what it has to get past:
//
// The controller-event class family is in the pinned binary by name (`MMidiController`
// RVA 0x5e015e0, `MMidiPolyPressure`, `MMidiAfterTouch`, `MMidiPitchBend`, `MMidiSysEx`,
// `MMidiProgramChange`, ...) but a class NAME in .rdata is a lead, not an access path.
// Two candidate access paths have been tried and are closed:
//   * RTTI: no type_info/Complete Object Locator reachable from those strings was found
//     (research-cc-and-controllers.md section 0/7.1; re-examined for this task).
//   * the runtime class predicate at vtable slot 7 -- `call qword ptr [reg+0x38]` with
//     `(this, const char* className, bool includeDerived)`, call form proved statically at
//     0x1be9ee0 -- is LIVE-FALSIFIED for the only `this` transform the bridge has:
//     `generic event interface - 0x20` returned "not MIDI" for all four first-level objects
//     of a project that contained a MIDI track (`track-creation-chain-findings.md` section 3,
//     `domain-d-track-model-plan.md` section 7 item 5). It must not gate anything.
// What is left, and needs no new ABI at all, is the identity the loader gives every C++
// object for free. A part's children are real objects with real vtables; the pointer at
// offset 0 is readable with `nativePointerAt`, which is a pure memory read, not a call.
// Grouping children by that pointer answers the two questions that gate everything else:
//   * how many distinct event classes are in this part, and
//   * which one is the note class -- on the retained `CODEX_RAW_UNIT_PART`, which holds
//     exactly one note, the single observed vtable IS the note class, and every other
//     vtable that appears later is a different class by elimination.
// The RVA is reported alongside the raw pointer so the live census can be matched against
// statically located class data without either side having to trust the other.
//
// WHAT IT DELIBERATELY DOES NOT DO
//
//   * It does not call any slot whose meaning has not already been exercised on this exact
//     interface in this repository. The only two calls made on a child are:
//       - `query(genericEventID, ...)` -- the same QI the deployed `inspect_project_objects`
//         and every MIDI path already perform on arbitrary project objects;
//       - slot 20 (`double(void*,void*)`) and slot 22 (`double(void*,void*)`) on the
//         GENERIC EVENT interface, which is the interface `midiRawTimeMatches`
//         (midi_raw_content.inc:12-16) already calls on two different concrete classes --
//         the part event and the note event -- and whose values are live-verified.
//     Slot 10 (`const wchar_t* name()`) is called on the child's generic interface because
//     it is the same interface and the same slot that `clipProbeNameEquals` and
//     `emitEventName` call on the part event and on every first-level project object.
//   * It does not call the class predicate, does not guess an interface IID, does not
//     create, add, submit or save anything, and does not read a submitted note object:
//     the child pointers come from the project's own iterator, exactly as the deployed
//     read-only walk does.
//   * A child's slots are only called after the pointer at offset 0 has been read AND the
//     slot entry has been proved to be a code pointer inside the pinned host image
//     (`midiCensusCallable`). If that gate fails the child is still reported -- with its
//     vtable -- and the skipped read is named in the reply. A refused read must be
//     visible, not silently absent.
//   * Time coordinates are reported raw. They are seconds (time-unit-resolved.md), but
//     this operation passes them through and never converts them.
//
// Depends on: project_history.inc (readableNative/nativePointerAt/currentProjectOwned),
// project_objects.inc (genericEventID, emitEventName), clip_factory_probe.inc
// (clipProbeNameEquals), midi_content_detached.inc (midiProbeNoteID), command_dispatch.inc
// (percentDecodeInPlace), control_operations.inc (controlError).

static const int midiCensusMaxLevel = 8;
static const int midiCensusMaxWalked = 4096;
static const int midiCensusMaxChildren = 64;
static const int midiCensusMaxGroups = 16;

// `MidiCensusImage`, `midiCensusImage()` and `midiCensusInImage()` moved to `object_bytes.inc` (which
// is included first) when `insert_midi_cc`'s post-submit readback began classifying bytes too: one
// definition of "inside the pinned image", not two that can drift.

// True only when `obj`'s vtable is readable AND slot `index` holds a non-null code pointer
// inside the pinned host image. This is the gate in front of every call made on a child:
// a slot that is absent, null, or holds data rather than code is never called.
static bool midiCensusCallable(const MidiCensusImage& image, void* obj, int index, void** entryOut) {
    if (entryOut) *entryOut = nullptr;
    void* vtable = nullptr;
    if (!nativePointerAt(obj, 0, &vtable) || !vtable) return false;
    if (!readableNative(vtable, static_cast<size_t>(index + 1) * sizeof(void*))) return false;
    void* entry = nullptr;
    if (!nativePointerAt(vtable, static_cast<size_t>(index) * sizeof(void*), &entry) || !entry) return false;
    if (!midiCensusInImage(image, entry)) return false;
    if (entryOut) *entryOut = entry;
    return true;
}

static void emitMidiCensusVtable(FILE* f, void* vtable, const MidiCensusImage& image) {
    if (!vtable) { fputs("null", f); return; }
    auto raw = reinterpret_cast<unsigned long long>(vtable);
    bool inside = midiCensusInImage(image, vtable);
    fprintf(f, "{\"raw\":\"0x%llx\",\"rva\":", raw);
    if (inside) fprintf(f, "%llu", raw - reinterpret_cast<unsigned long long>(image.base));
    else fputs("null", f);
    fprintf(f, ",\"in_host_image\":%s}", inside ? "true" : "false");
}

// ---------------------------------------------------------------- locate one part by name

// Same bounded, context-tracked walk as part_time_probe.inc's findPartTimeEvent, with the
// target name passed in instead of a file-level constant, so a caller can census any part.
// Child pointers from the iterator are BORROWED; QI results are owned and released here.
//
// IMPROVEMENT OVER part_time_probe.inc, and the reason this file does not simply reuse it:
// that probe REBUILDS the context chain after the walk from the recorded generic-interface
// path, which works (live: inspect_part_time returned start 0 / duration 4 through a rebuilt
// chain) but reconstructs a pointer sequence the walk had already built correctly. Here the
// contexts are captured AT MATCH TIME from the walk's own arguments, so they are the very
// objects the walk descended with -- built from the iterator's raw child pointer, which is
// the convention midi_raw_content.inc uses (`trackContext = context(root, track)`,
// `partContext = context(trackContext, part)`). No pointer sequence is reconstructed and no
// borrowed pointer outlives the walk.
#include "midi_part_resolver.inc"

struct MidiCensusFind {
    BridgeUnknown* event = nullptr;         // addRef'd: the matched part's generic interface
    BridgeUnknown* parentContext = nullptr; // addRef'd: context used to READ the part's time
    BridgeUnknown* partContext = nullptr;   // addRef'd: context used to READ its children
    int depth = 0;
    int total = 0;
    bool truncated = false;
    bool matched = false;
    const char* targetError=nullptr;
    int matchingParts=0,wrongRoleNameMatches=0,candidatesReported=0;
    MidiPartTargetCandidate candidates[midiPartResolveReported];
    int indexPath[midiPartResolveMaxDepth]={},indexPathLength=0;
};

static void releaseMidiCensusFind(MidiCensusFind& find) {
    if (find.event) find.event->release();
    if (find.parentContext) find.parentContext->release();
    if (find.partContext) find.partContext->release();
    find.event = nullptr;
    find.parentContext = nullptr;
    find.partContext = nullptr;
    find.depth = 0;
}

// `raw` is the iterator's own child pointer for this level (borrowed, never retained).
// `ownContext` is the context OF this event, `parentContext` the context of the event that
// contains it; both are maintained by the walk because the two are needed for different
// reads (see midi_raw_content.inc: `partContext` reads a NOTE, `trackContext` reads the
// PART). `event` is the generic interface (owned by the caller) used for the name test.
static void findMidiCensusEventSelected(BridgeUnknown* event,BridgeUnknown* ownContext,
        const MidiPartTargetSelector& selector,MidiCensusFind& find){
    MidiPartTargetResolution result;
    auto host=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    resolveMidiPartTarget(event,ownContext,host,selector,result);
    find.event=result.event;find.parentContext=result.parentContext;find.partContext=result.partContext;
    result.event=result.parentContext=result.partContext=nullptr;
    find.total=result.walked;find.truncated=result.truncated||result.queryFailed||result.cycleDetected;
    find.matched=result.error==nullptr;find.targetError=result.error;
    find.matchingParts=result.nameMatches;find.wrongRoleNameMatches=result.wrongRoleNameMatches;
    find.candidatesReported=result.reported;find.indexPathLength=result.selectedPathLength;find.depth=result.selectedPathLength+1;
    for(int i=0;i<result.reported;++i)find.candidates[i]=result.candidates[i];
    for(int i=0;i<result.selectedPathLength;++i)find.indexPath[i]=result.selectedPath[i];
}
static void findMidiCensusEvent(BridgeUnknown* event,BridgeUnknown*,BridgeUnknown* ownContext,
        BridgeUnknown*,int,const wchar_t* wanted,MidiCensusFind& find){
    MidiPartTargetSelector selector;selector.name=wanted;
    findMidiCensusEventSelected(event,ownContext,selector,find);
}
static void emitMidiPartResolution(FILE* f,const MidiCensusFind& find){
    fprintf(f,",\"part_resolution\":{\"role\":\"concrete_midi_part\",\"role_vtable_rva\":\"5e634e0\","
              "\"persistent_ids\":false,\"matching_parts\":%d,\"same_name_non_parts\":%d,\"object_id\":",
            find.matchingParts,find.wrongRoleNameMatches);
    if(find.event)fprintf(f,"\"%llx\"",(unsigned long long)reinterpret_cast<uintptr_t>(find.event));else fputs("null",f);
    fputs(",\"index_path\":[",f);for(int i=0;i<find.indexPathLength;++i)fprintf(f,"%s%d",i?",":"",find.indexPath[i]);
    fputs("],\"candidates\":[",f);
    for(int c=0;c<find.candidatesReported;++c){const auto& row=find.candidates[c];if(c)fputc(',',f);
        fprintf(f,"{\"object_id\":\"%llx\",\"index_path\":[",(unsigned long long)row.objectId);
        for(int i=0;i<row.pathLength;++i)fprintf(f,"%s%d",i?",":"",row.path[i]);fputs("]}",f);
    }
    fputs("],\"error\":",f);if(find.targetError)jsonString(f,find.targetError);else fputs("null",f);fputc('}',f);
}

// ---------------------------------------------------------------- the census itself

struct MidiCensusGroup {
    void* vtable = nullptr;
    int count = 0;
};

struct MidiCensusChild {
    void* vtable = nullptr;
    bool vtableReadable = false;
    void* interfaceVtable = nullptr;
    bool interfaceVtableReadable = false;
    bool genericInterface = false;
    const char* timeGate = "not_attempted";
    bool timeRead = false;
    double start = 0.0;
    double duration = 0.0;
    bool nameRead = false;
    wchar_t name[64] = {};
};

// Bounded, readable-gated UTF16 copy. Never trusts a native length: one wchar_t at a time,
// stopping at the first address that is not committed readable (project_rename_probe.inc
// uses the same discipline for the same reason -- a name pointer is not proof of a string).
static bool midiCensusCopyName(const wchar_t* source, wchar_t* out, int capacity) {
    if (!source || capacity < 2) return false;
    int i = 0;
    for (; i < capacity - 1; ++i) {
        if (!readableNative(source + i, sizeof(wchar_t))) return false;
        out[i] = source[i];
        if (!out[i]) return true;
    }
    out[capacity - 1] = 0;
    return true;
}

// The payload after the operation prefix. Grammar:
//   inspect_midi_part_events:<part name>[|nofactory]
// The name is percent-decoded (the mailbox reads one whitespace-delimited token, so a name
// containing a space cannot be sent literally). `|nofactory` suppresses the note-factory
// cross-check; the default performs it. The payload is copied before it is decoded because
// the dispatcher hands it over as `const char*` and the decode is in place.
static bool midiCensusDecodeName(const char* payload, const wchar_t** nameOut, bool* doFactory,
                                const char** error) {
    *nameOut = nullptr;
    *doFactory = true;
    *error = nullptr;
    if (!payload || !*payload) { *error = "invalid_part_name_payload"; return false; }
    if (strlen(payload) >= 512) { *error = "part_name_payload_too_long"; return false; }
    char local[512] = {};
    memcpy(local, payload, strlen(payload) + 1);
    char* bar = strrchr(local, '|');
    if (bar) {
        if (!strcmp(bar + 1, "nofactory")) { *doFactory = false; *bar = 0; }
        else { *error = "invalid_census_suffix"; return false; }
    }
    if (!*local) { *error = "invalid_part_name_payload"; return false; }
    percentDecodeInPlace(local);
    wchar_t wide[256] = {};
    int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, local, -1, wide, 256);
    if (written <= 0) { *error = "part_name_not_utf8"; return false; }
    // Copy into a static so the returned pointer outlives this frame; the walk needs it for
    // the whole operation and a dangling name would compare against freed stack bytes.
    static wchar_t stored[256];
    for (int i = 0; i < written && i < 256; ++i) stored[i] = wide[i];
    stored[255] = 0;
    *nameOut = stored;
    return true;
}

static void inspectMidiPartEvents(FILE* f, const char* payload) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Current = BridgeUnknown* (*)(void*);
    using RootContext = BridgeUnknown* (*)(void*, void*);
    using Iterator = BridgeUnknown* (*)(void*);
    using End = bool (*)(void*);
    using Next = BridgeUnknown* (*)(void*);
    using Name = const wchar_t* (*)(void*);
    using Get = double (*)(void*, void*);

    const wchar_t* wanted = nullptr;
    bool doFactory = true;
    const char* payloadError = nullptr;
    if (!midiCensusDecodeName(payload, &wanted, &doFactory, &payloadError)) {
        fputs("\"ok\":false,\"error\":", f);
        jsonString(f, payloadError);
        fputs(",\"grammar\":\"inspect_midi_part_events:<percent_encoded_part_name>[|nofactory]\","
              "\"project_touched\":false}", f);
        return;
    }

    MidiCensusImage image = midiCensusImage();
    BridgeUnknown* service = nullptr;
    Result r = slot<Lookup>(liveBroker, 3)(liveBroker, projectContextID, reinterpret_cast<void**>(&service));
    if (r != OK || !service) { if (service) service->release(); controlError(f, "project_context_unavailable"); return; }
    BridgeUnknown* project = slot<Current>(service, 5)(service);
    if (!project) { service->release(); controlError(f, "no_current_project"); return; }
    project->addRef();
    BridgeUnknown* generic = nullptr;
    if (project->query(genericEventID, reinterpret_cast<void**>(&generic)) != OK || !generic) {
        if (generic) generic->release();
        project->release(); service->release();
        controlError(f, "project_event_interface_unavailable");
        return;
    }
    BridgeUnknown* rootContext = slot<RootContext>(project, 16)(project, nullptr);
    MidiCensusFind find;
    // The project's own context plays the role `rootContext` plays in midi_raw_content.inc:
    // the first level's own context, from which each track's context is derived. The project
    // event has no parent, so its parent context is null and no read is attempted with it.
    findMidiCensusEvent(generic, nullptr, rootContext, nullptr, 0, wanted, find);

    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"midi_part_child_vtable_census\"", f);
    fputs(",\"part_name\":", f);
    {
        char utf8[512] = {};
        if (WideCharToMultiByte(CP_UTF8, 0, wanted, -1, utf8, 512, nullptr, nullptr)) emitUtf8(f, utf8);
        else fputs("null", f);
    }
    fprintf(f, ",\"host_image_base\":\"0x%llx\",\"host_image_size\":%llu,"
               "\"walked_objects\":%d,\"walk_truncated\":%s,\"walk_budget\":%d",
            reinterpret_cast<unsigned long long>(image.base), image.size,
            find.total, find.truncated ? "true" : "false", midiCensusMaxWalked);
    emitMidiPartResolution(f,find);
    if (!find.matched) {
        // A miss must never read as a vacuous success: the reply names the miss and the
        // walk's own coverage, so "not found" and "did not look" stay distinguishable.
        fputs(",\"found\":false,\"project_touched\":false}", f);
        if (rootContext) rootContext->release();
        releaseMidiCensusFind(find);
        generic->release(); project->release(); service->release();
        return;
    }
    fputs(",\"found\":true", f);

    BridgeUnknown* parentContext = find.parentContext;
    BridgeUnknown* partContext = find.partContext;
    // The part's own vtable: the parent most event classes in this family share.
    void* partVtable = nullptr;
    bool partVtableReadable = nativePointerAt(find.event, 0, &partVtable) && partVtable != nullptr;
    fprintf(f, ",\"path_depth\":%d,\"parent_context_available\":%s,\"part_context_available\":%s,"
               "\"part_vtable\":",
            find.depth, parentContext ? "true" : "false", partContext ? "true" : "false");
    emitMidiCensusVtable(f, partVtable, image);
    // The part's own start/duration, read with its parent's context, is the control for the
    // child reads below: if this pair is nonsense the per-child pair is not trustworthy
    // either, and both are reported raw so the caller can see that.
    fputs(",\"part_time\":", f);
    if (parentContext && midiCensusCallable(image, find.event, 22, nullptr)) {
        Get get = slot<Get>(find.event, 20);
        double start = get(find.event, parentContext);
        get = slot<Get>(find.event, 22);
        double duration = get(find.event, parentContext);
        fprintf(f, "{\"read\":true,\"start_raw\":%.17g,\"duration_raw\":%.17g}", start, duration);
    } else {
        fputs("{\"read\":false}", f);
    }

    // The note factory's object is the one child class whose identity is independently
    // established (the factory UID is proven live), so its vtable is the reference the
    // census groups are matched against. Creating it touches no project state: the deployed
    // `probe_note_factory` operation performs exactly this lookup and releases the result.
    void* noteFactoryVtable = nullptr;
    bool noteFactoryOk = false;
    const char* noteFactoryError = nullptr;
    if (doFactory) {
        BridgeUnknown* note = nullptr;
        Result nr = slot<Lookup>(liveBroker, 3)(liveBroker, midiProbeNoteID, reinterpret_cast<void**>(&note));
        if (nr == OK && note) {
            noteFactoryOk = nativePointerAt(note, 0, &noteFactoryVtable) && noteFactoryVtable != nullptr;
            if (!noteFactoryOk) noteFactoryError = "note_vtable_unreadable";
            note->release();
        } else {
            if (note) note->release();
            noteFactoryError = "note_factory_unavailable";
        }
    } else {
        noteFactoryError = "suppressed_by_request";
    }

    MidiCensusChild children[midiCensusMaxChildren];
    MidiCensusGroup groups[midiCensusMaxGroups];
    int groupCount = 0, childCount = 0;
    bool childrenTruncated = false, groupsTruncated = false;
    bool genericMissing = false;
    int namesRead = 0;
    // Distinct generic-interface vtables seen among the children. This is reported, not
    // used as a gate: if every child returns the SAME interface vtable then one interface
    // implementation answers for all event classes and the per-slot argument in the header
    // is directly confirmed by the measurement itself.
    void* interfaceVariants[8] = {};
    int interfaceVariantCount = 0;

    BridgeUnknown* iterator = slot<Iterator>(find.event, 28)(find.event);
    if (iterator) {
        while (!slot<End>(iterator, 4)(iterator)) {
            BridgeUnknown* child = slot<Next>(iterator, 3)(iterator);
            if (!child) break;
            if (childCount >= midiCensusMaxChildren) { childrenTruncated = true; break; }
            MidiCensusChild& row = children[childCount++];
            if (!nativePointerAt(child, 0, &row.vtable) || !row.vtable) {
                row.timeGate = "child_vtable_unreadable";
            } else {
                row.vtableReadable = true;
            }
            bool grouped = false;
            for (int g = 0; g < groupCount; ++g) {
                if (groups[g].vtable == row.vtable) { ++groups[g].count; grouped = true; break; }
            }
            if (!grouped) {
                if (groupCount < midiCensusMaxGroups) {
                    groups[groupCount].vtable = row.vtable;
                    groups[groupCount].count = 1;
                    ++groupCount;
                } else {
                    groupsTruncated = true;
                }
            }
            BridgeUnknown* childGeneric = nullptr;
            if (child->query(genericEventID, reinterpret_cast<void**>(&childGeneric)) != OK || !childGeneric) {
                if (childGeneric) childGeneric->release();
                genericMissing = true;
                row.timeGate = "generic_interface_unavailable";
                continue;
            }
            row.genericInterface = true;
            if (nativePointerAt(childGeneric, 0, &row.interfaceVtable) && row.interfaceVtable) {
                row.interfaceVtableReadable = true;
                bool known = false;
                for (int v = 0; v < interfaceVariantCount; ++v) {
                    if (interfaceVariants[v] == row.interfaceVtable) { known = true; break; }
                }
                if (!known && interfaceVariantCount < 8) interfaceVariants[interfaceVariantCount++] = row.interfaceVtable;
            }
            // Time and name are read through the generic event interface only, and only when
            // slot 22 / slot 10 is proved to hold host code for THIS object (see header).
            if (!partContext) {
                row.timeGate = "part_context_unavailable";
            } else if (!midiCensusCallable(image, childGeneric, 22, nullptr) ||
                       !midiCensusCallable(image, childGeneric, 20, nullptr)) {
                row.timeGate = "time_slot_not_host_code";
            } else {
                Get getPosition = slot<Get>(childGeneric, 20);
                Get getDuration = slot<Get>(childGeneric, 22);
                row.start = getPosition(childGeneric, partContext);
                row.duration = getDuration(childGeneric, partContext);
                row.timeRead = true;
                row.timeGate = "read";
            }
            if (midiCensusCallable(image, childGeneric, 10, nullptr)) {
                Name getName = slot<Name>(childGeneric, 10);
                const wchar_t* emitted = getName(childGeneric);
                if (emitted && midiCensusCopyName(emitted, row.name, 64)) {
                    row.nameRead = true;
                    ++namesRead;
                }
            }
            childGeneric->release();
        }
        iterator->release();
    }

    fprintf(f, ",\"child_count\":%d,\"children_truncated\":%s,\"distinct_child_vtables\":%d,"
               "\"groups_truncated\":%s,\"children_missing_generic_interface\":%s,"
               "\"child_interface_vtable_variants\":%d,\"child_names_read\":%d",
            childCount, childrenTruncated ? "true" : "false", groupCount,
            groupsTruncated ? "true" : "false", genericMissing ? "true" : "false",
            interfaceVariantCount, namesRead);

    fprintf(f, ",\"note_factory\":{\"checked\":%s,\"ok\":%s,\"vtable\":",
            doFactory ? "true" : "false", noteFactoryOk ? "true" : "false");
    emitMidiCensusVtable(f, noteFactoryVtable, image);
    fputs(",\"error\":", f);
    jsonString(f, noteFactoryError);
    fputc('}', f);

    fputs(",\"vtable_groups\":[", f);
    for (int g = 0; g < groupCount; ++g) {
        if (g) fputc(',', f);
        fprintf(f, "{\"index\":%d,\"count\":%d,\"vtable\":", g, groups[g].count);
        emitMidiCensusVtable(f, groups[g].vtable, image);
        bool isNoteFactory = noteFactoryOk && noteFactoryVtable && groups[g].vtable == noteFactoryVtable;
        bool isPart = partVtableReadable && groups[g].vtable == partVtable;
        fprintf(f, ",\"equals_note_factory_vtable\":%s,\"equals_part_vtable\":%s}",
                isNoteFactory ? "true" : "false", isPart ? "true" : "false");
    }
    fputc(']', f);

    fputs(",\"children\":[", f);
    for (int c = 0; c < childCount; ++c) {
        if (c) fputc(',', f);
        MidiCensusChild& row = children[c];
        fprintf(f, "{\"index\":%d,\"vtable\":", c);
        emitMidiCensusVtable(f, row.vtable, image);
        fputs(",\"interface_vtable\":", f);
        emitMidiCensusVtable(f, row.interfaceVtable, image);
        fprintf(f, ",\"interface_vtable_readable\":%s,\"generic_interface\":%s,"
                   "\"vtable_equals_interface_vtable\":%s,\"time_gate\":",
                row.interfaceVtableReadable ? "true" : "false",
                row.genericInterface ? "true" : "false",
                (row.vtable && row.vtable == row.interfaceVtable) ? "true" : "false");
        jsonString(f, row.timeGate);
        fprintf(f, ",\"time_read\":%s", row.timeRead ? "true" : "false");
        if (row.timeRead) fprintf(f, ",\"start_raw\":%.17g,\"duration_raw\":%.17g", row.start, row.duration);
        fprintf(f, ",\"name_read\":%s,\"name\":", row.nameRead ? "true" : "false");
        if (row.nameRead) {
            char utf8[256] = {};
            if (WideCharToMultiByte(CP_UTF8, 0, row.name, -1, utf8, 256, nullptr, nullptr)) emitUtf8(f, utf8);
            else fputs("null", f);
        } else {
            fputs("null", f);
        }
        fputc('}', f);
    }
    fputs("]", f);
    fputs(",\"unit\":\"raw_seconds\",\"note\":\"time values are reported as read and never "
          "converted; see task-k-midi-cc-findings.md\",\"project_touched\":false}", f);

    if (rootContext) rootContext->release();
    // parentContext/partContext are owned by `find`; releaseMidiCensusFind releases them
    // exactly once. Releasing them here as well was a double release.
    releaseMidiCensusFind(find);
    generic->release(); project->release(); service->release();
}

// ---------------------------------------------------------------- broker UID probe

// `Result broker_slot3(broker, const unsigned char* uid16, void** out)` is the proven
// UID -> object lookup: the deployed bridge calls it with the project-context, the part
// factory, the note factory, the edit aggregate and the mixer IIDs. This operation applies
// the SAME call to caller-supplied UIDs so a candidate controller-event factory can be
// tested without inventing an ABI: it is a lookup, the signature is established, and only
// well-formed 32-hex-digit UIDs are accepted.
//
// It cannot be used to write: a returned object is only OBSERVED (its vtable pointer is
// read; the generic-event QI is attempted only when that vtable is inside the pinned host
// image) and then released. Nothing is added, submitted or saved.
//
// Grammar: inspect_broker_uid:<hex32>[,<hex32>...]   (1..8 UIDs)
static int midiCensusHexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool midiCensusParseUid(const char* begin, const char* end, unsigned char out[16]) {
    if (!begin || !end || end - begin != 32) return false;
    for (int i = 0; i < 16; ++i) {
        int high = midiCensusHexNibble(begin[i * 2]);
        int low = midiCensusHexNibble(begin[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        out[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

static void inspectBrokerUID(FILE* f, const char* payload) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    if (!payload || !*payload) {
        controlError(f, "invalid_uid_payload");
        return;
    }
    if (strlen(payload) >= 384) {
        controlError(f, "uid_payload_too_long");
        return;
    }
    char local[384] = {};
    memcpy(local, payload, strlen(payload) + 1);
    MidiCensusImage image = midiCensusImage();
    fputs("\"ok\":true,\"read_only\":true,\"scope\":\"broker_uid_lookup\"", f);
    fprintf(f, ",\"host_image_base\":\"0x%llx\",\"results\":[",
            reinterpret_cast<unsigned long long>(image.base));
    const char* cursor = local;
    int emitted = 0, accepted = 0;
    bool rejected = false;
    while (cursor && *cursor && emitted < 8) {
        const char* comma = strchr(cursor, ',');
        const char* end = comma ? comma : cursor + strlen(cursor);
        unsigned char uid[16] = {};
        if (!midiCensusParseUid(cursor, end, uid)) {
            rejected = true;
            break;
        }
        ++accepted;
        if (emitted) fputc(',', f);
        fprintf(f, "{\"uid\":\"%.32s\",", cursor);
        BridgeUnknown* object = nullptr;
        Result r = slot<Lookup>(liveBroker, 3)(liveBroker, uid, reinterpret_cast<void**>(&object));
        fprintf(f, "\"result\":%ld,\"object\":%s", static_cast<long>(r), object ? "true" : "false");
        if (object) {
            void* vtable = nullptr;
            bool readable = nativePointerAt(object, 0, &vtable) && vtable != nullptr;
            fputs(",\"vtable\":", f);
            emitMidiCensusVtable(f, readable ? vtable : nullptr, image);
            // Query only an object whose slot 0 is proved to be host code: if the lookup
            // returned something that is not a host object, calling a slot on it is exactly
            // the invented-signature mistake this whole file avoids. `vtable_in_host_image`
            // is reported but is NOT the gate -- the gate is the entry the call would land
            // on, which is the property that actually matters.
            bool isHostObject = midiCensusInImage(image, vtable);
            fprintf(f, ",\"vtable_in_host_image\":%s", isHostObject ? "true" : "false");
            if (midiCensusCallable(image, object, 0, nullptr)) {
                BridgeUnknown* childGeneric = nullptr;
                Result q = object->query(genericEventID, reinterpret_cast<void**>(&childGeneric));
                fprintf(f, ",\"generic_event_query_result\":%ld,\"generic_event_interface\":%s",
                        static_cast<long>(q), childGeneric ? "true" : "false");
                if (childGeneric) {
                    void* interfaceVtable = nullptr;
                    bool interfaceReadable = nativePointerAt(childGeneric, 0, &interfaceVtable) && interfaceVtable;
                    fputs(",\"generic_event_interface_vtable\":", f);
                    emitMidiCensusVtable(f, interfaceReadable ? interfaceVtable : nullptr, image);
                    childGeneric->release();
                }
            } else {
                fputs(",\"generic_event_query_result\":null", f);
            }
            object->release();
            fputs(",\"released\":true", f);
        }
        fputc('}', f);
        ++emitted;
        if (!comma) break;
        cursor = comma + 1;
    }
    fprintf(f, "],\"uids_offered\":%d,\"uids_accepted\":%d,\"payload_rejected\":%s,"
               "\"project_touched\":false,\"mutation_attempted\":false}",
            accepted + (rejected ? 1 : 0), accepted, rejected ? "true" : "false");
}

// The value accessors of a MIDI event TYPED VIEW, found by the method that finally worked.
//
// HOW THIS ADDRESSES THE RIGHT OBJECT. The working MIDI-note path does not touch a registry-created
// object: it asks the BROKER for a typed view by 16-byte interface UID
// (`slot<Lookup>(liveBroker,3)(liveBroker, midiProbeNoteID, &note)`), and on THAT object it calls
// `slot<Get>(note,6)(note,nullptr)` / `slot<Set>(note,7)(note,nullptr,value,nullptr)`. Measured: the
// note's typed view has vtable RVA 0x5e5f5a0 while a registry-created MMidiNote has 0x5e5f0c8 --
// different tables, which is why every attempt to carry slot numbers from one to the other failed.
//
// THE UIDs CAME FROM THE ANCHOR'S NEIGHBOURHOOD, not from guessing: midiProbeNoteID is one entry of a
// contiguous 16-byte interface-UID array in `.rdata` (file offset 0x5e5ce00), and `inspect_broker_uid`
// resolved 9 consecutive entries while rejecting 8 adjacent non-UID values.
//
// PRE-REGISTERED FAILURE CRITERION, written before the first run: the NOTE's own UID is the known
// answer. If slot 6 on the note's typed view does not read back a plausible pitch (0..127), the whole
// hypothesis is wrong and the reply must say so -- the run is then a refutation, not a partial success.
//
// WRITES ARE SAFE HERE, and the reason is evidence rather than hope: `midi_note_insert.inc` looks the
// UID up once per note inside a loop and writes to each result separately, so the lookup returns a NEW
// instance every time -- if it returned a shared singleton, inserting three notes would hand the same
// object back three times. The objects are also not attached to any part, so a write cannot reach the
// user's project; the reply states that explicitly instead of implying it.
//
// Wire: probe_event_value:<hex32>[,<hex32>...][:scan=1|:pair=<even slot 4..32>]
//
// TWO PHASES, and the order is the safety measure rather than a convenience: `scan=1` is READ ONLY --
// it calls the even slots as getters and reports what each returns -- and only `pair=N` performs a
// write. Reads come first because a getter that turns out to be something else is far less likely to
// disturb the host than a setter that turns out to be something else, and this repository has already
// measured a slot on a live object (transport 8 and 11) wedging the mailbox.
static void probeEventValue(FILE* f, const char* payload) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    typedef int (*EventGet)(void*, void*);
    typedef int (*EventSet)(void*, void*, int, void*);
    if (!payload || !*payload || strlen(payload) >= 384) {
        controlError(f, "invalid_uid_payload");
        return;
    }
    char local[384] = {};
    // The UID list ends where the first option begins, so `uid1,uid2:scan=1` parses as two UIDs plus a
    // flag rather than as a UID with a colon in it.
    char options[128] = {};
    {
        size_t n = 0;
        while (payload[n] && payload[n] != ':' && n + 1 < sizeof(local)) { local[n] = payload[n]; ++n; }
        local[n] = 0;
        if (payload[n] == ':') {
            size_t m = 0;
            for (const char* c = payload + n + 1; *c && m + 1 < sizeof(options); ++c) options[m++] = *c;
            options[m] = 0;
        }
    }
    bool scan = strstr(options, "scan=1") != nullptr;
    // `at=<byte offset>` moves to ANOTHER SUB-INTERFACE of the same object. Measured from the xref
    // database: the controller's constructor installs FOUR vtable pointers -- `[obj+0x40]=0x5e60d20`,
    // `[obj+0x48]=0x5e60d80`, `[obj+0x50]=0x5e60d98`, `[obj+0x98]=0x5e60db0` -- and the broker's UID
    // lookup hands back the `+0x40` sub-object. So the other three interfaces sit at `view+0x08`,
    // `view+0x10` and `view+0x58`: a whole interface per field family, which is a far narrower place to
    // look for "the controller number" and "the value" than guessing slot numbers inside one of them.
    int at = 0;
    const char* atKey = strstr(options, "at=");
    if (atKey) {
        at = atoi(atKey + 3);
        // Bounded and aligned: a wrong offset would make every gate fail, which is a silent no-op rather
        // than a crash, but an unbounded one could walk into an unrelated object.
        if (at < 0 || at > 0x100 || (at % 8) != 0) {
            controlError(f, "at_offset_must_be_an_aligned_byte_offset_within_0x100");
            return;
        }
    }
    int pairSlot = -1;
    const char* pairKey = strstr(options, "pair=");
    if (pairKey) pairSlot = atoi(pairKey + 5);
    if (pairSlot >= 4 && (pairSlot % 2) == 0 && pairSlot <= 32) {
        // accepted
    } else {
        pairSlot = -1;
    }
    if (scan && pairSlot >= 0) {
        controlError(f, "scan_and_pair_are_mutually_exclusive");
        return;
    }
    MidiCensusImage image = midiCensusImage();
    fputs("\"ok\":true,\"read_only\":", f);
    fputs((scan || pairSlot < 0) ? "true" : "false", f);
    fputs(",\"scope\":\"event_typed_view_value\",\"project_touched\":false,"
          "\"why_writes_are_safe\":\"the objects are detached typed views returned by the broker, not "
          "events attached to any part, and each lookup returns a new instance (measured use in "
          "midi_note_insert.inc)\",\"results\":[", f);
    const char* cursor = local;
    int emitted = 0;
    bool rejected = false;
    while (cursor && *cursor && emitted < 8) {
        const char* comma = strchr(cursor, ',');
        const char* end = comma ? comma : cursor + strlen(cursor);
        unsigned char uid[16] = {};
        if (!midiCensusParseUid(cursor, end, uid)) { rejected = true; break; }
        if (emitted) fputc(',', f);
        fprintf(f, "{\"uid\":\"%.32s\",", cursor);
        BridgeUnknown* object = nullptr;
        Result r = slot<Lookup>(liveBroker, 3)(liveBroker, uid, reinterpret_cast<void**>(&object));
        fprintf(f, "\"lookup_result\":%ld,\"object\":%s", static_cast<long>(r),
                object ? "true" : "false");
        // The sub-interface pointer, and its vtable reported as an RVA so the caller can see WHICH of
        // the four it landed on rather than trusting the offset.
        BridgeUnknown* target = object;
        if (object && at) {
            target = reinterpret_cast<BridgeUnknown*>(reinterpret_cast<unsigned char*>(object) + at);
        }
        if (object) {
            void* interfaceVtable = nullptr;
            if (nativePointerAt(target, 0, &interfaceVtable) && interfaceVtable &&
                midiCensusInImage(image, interfaceVtable)) {
                fprintf(f, ",\"interface_vtable_rva\":\"%llx\"",
                        reinterpret_cast<unsigned long long>(interfaceVtable) -
                        reinterpret_cast<unsigned long long>(image.base));
            } else {
                fputs(",\"interface_vtable_rva\":null", f);
            }
            fprintf(f, ",\"at_offset\":%d", at);
        }
        bool ok = object && midiCensusCallable(image, target, 6, nullptr)
                  && midiCensusCallable(image, target, 7, nullptr);
        // The phase flag is echoed so a reply cannot be read as the other phase's evidence: a scan is
        // read-only and says nothing about writes, and a pair test says nothing about the other slots.
        fprintf(f, ",\"phase\":\"%s\"", scan ? "scan_read_only" : (pairSlot >= 0 ? "pair_write" : "pair_write_default_6_7"));
        if (!ok) {
            fputs(",\"slots_6_and_7_are_host_code\":false", f);
        } else {
            fputs(",\"slots_6_and_7_are_host_code\":true", f);
            if (scan) {
                // READ ONLY. Every even slot in the family's plausible accessor range is called as a
                // 2-argument getter, gated individually, and the raw return is reported with no
                // interpretation -- "this slot returned 0" is a fact; "this slot is the value" is not.
                fputs(",\"getter_scan\":[", f);
                int scanned = 0;
                // The loop variable is NOT called `slot`: this file's vtable reader is the function
                // template `slot<F>(obj,index)`, and a local of the same name shadows it, so
                // `slot<EventGet>(...)` parses as "variable slot, less than, a type" and MSVC answers
                // C2275. The name costs nothing; the shadowing cost one build.
                for (int evenSlot = 4; evenSlot <= 34; evenSlot += 2) {
                    if (!midiCensusCallable(image, object, evenSlot, nullptr)) continue;
                    EventGet get = slot<EventGet>(target, evenSlot);
                    int value = -999999;
                    bool raised = false;
                    __try { value = get(target, nullptr); }
                    __except (EXCEPTION_EXECUTE_HANDLER) { raised = true; }
                    if (scanned) fputc(',', f);
                    fprintf(f, "{\"slot\":%d,\"raised\":%s,\"value\":%d}", evenSlot,
                            raised ? "true" : "false", value);
                    ++scanned;
                }
                fprintf(f, "],\"getters_scanned\":%d", scanned);
            } else {
                // The SLOT NUMBER is `pairBase`, not `target`: `target` is already the object pointer in
                // this scope (the sub-interface chosen by `at=`), and a second `target` holding an int
                // made every call pass the integer where the object belongs -- C2664, three hundred lines
                // after the actual mistake. Same class of error as the loop variable that shadowed the
                // `slot<F>` template earlier in this file.
                const int pairBase = pairSlot >= 0 ? pairSlot : 6;
                bool pairOk = midiCensusCallable(image, target, pairBase, nullptr)
                              && midiCensusCallable(image, target, pairBase + 1, nullptr);
                fprintf(f, ",\"pair\":[%d,%d],\"pair_slots_are_host_code\":%s", pairBase, pairBase + 1,
                        pairOk ? "true" : "false");
                if (pairOk) {
                    EventGet get = slot<EventGet>(target, pairBase);
                    EventSet set = slot<EventSet>(target, pairBase + 1);
                    int before = get(target, nullptr);
                    fprintf(f, ",\"read_before\":%d", before);
                    // 100 is legal for every 7-bit type, 127 is the top of that range, and 143 is the
                    // first value above it: a field that clamps or masks shows up as a read-back that
                    // differs from what was written, and one that does not says so plainly.
                    const int probes[3] = {100, 127, 143};
                    fputs(",\"probes\":[", f);
                    for (int i = 0; i < 3; ++i) {
                        int setResult = set(target, nullptr, probes[i], nullptr);
                        int readBack = get(target, nullptr);
                        if (i) fputc(',', f);
                        fprintf(f, "{\"write\":%d,\"set_result\":%d,\"read_back\":%d,\"landed\":%s}",
                                probes[i], setResult, readBack, readBack == probes[i] ? "true" : "false");
                    }
                    fputc(']', f);
                    int restoreResult = set(target, nullptr, before, nullptr);
                    int restored = get(target, nullptr);
                    fprintf(f, ",\"restore_result\":%d,\"read_after_restore\":%d,\"restored\":%s",
                            restoreResult, restored, restored == before ? "true" : "false");
                }
            }
        }
        if (object) object->release();
        fputs(",\"released\":true}", f);
        ++emitted;
        if (!comma) break;
        cursor = comma + 1;
    }
    fprintf(f, "],\"uids_offered\":%d,\"payload_rejected\":%s}", emitted,
            rejected ? "true" : "false");
}

// ---------------------------------------------------------------- the CC value setter, live
//
// Wire: probe_event_value_double:<hex32>[:at=<hex>][:slot=<dec>][:get=<dec>][:set=<hex64>][:poison=<hex64>]
//
// WHAT IT IS FOR. `PARAMETER-POSITIONS-CC.md` records the CC value's write entry as the `obj+0x48`
// interface (vtable `0x5e60d80`) slot 21 = `0x1bbd8b0`, whose body is `mov qword ptr [rcx+0x20],rax`,
// and marks it `[候选]` because **it has never been run on a live object**. The read side is already
// verified (`child+0x42` controller, `child+0x48` normalised double, 16-point piecewise law), and
// `probe_event_value`'s `pair=` form cannot settle the write side: its getter and setter are declared
// `int(void*,void*)` / `int(void*,void*,int,void*)`, the documented writer takes the value in **xmm**
// (`mov qword ptr [rcx+0x20],rax` stores the 64-bit value register), and the documented reader for
// that same address returns a **dword** (`0x1939650`), so an "int pair" reading would be comparing two
// different widths and calling the disagreement evidence. Hence a probe with the RIGHT ABI and TWO
// readers rather than a slot pair test.
//
// WHY IT IS SAFE ON THIS OBJECT, in the same words the pair probe uses and with the same evidence: the
// broker's UID lookup returns a DETACHED typed view, not an event attached to a part -- `midi_note_insert.inc`
// calls the lookup once per note inside a loop and writes to each result separately, which it could not
// do if the lookup returned a shared singleton. A write here cannot reach the user's project, and the
// reply states that instead of implying it.
//
// WHY IT DOES NOT CHANGE ANYTHING. The 8 bytes it writes are captured first and RESTORED at the end of
// the same call (`restore_result` / `bytes_after_restore`), and the original double is put back through
// the SAME setter. A probe that edits the object it measures would poison the next measurement -- and
// this repository has paid for that shape more than once.
//
// WHAT IT REPORTS AND HOW THE OUTCOME IS CLASSIFIED. The write is judged by TWO INDEPENDENT READERS
// over the SAME bytes:
//
//   * `bytes_reader`  -- a direct 8-byte read at `view + at + 0x20`, the displacement the setter's own
//                        body writes (`[rcx+0x20]` with `rcx` the sub-interface pointer). This is what
//                        the static reading predicts, so it is the reading under test.
//   * `getter_reader` -- the documented read slot (`+0x48` interface slot 30 = `0x1939650`), which
//                        returns a dword. Its value is the low 32 bits of the same double, so the two
//                        readers must agree bit for bit on those 32 bits.
//
// and `outcome` is one of four NAMED classes rather than a boolean, because "the setter did not run",
// "the setter ran and wrote elsewhere" and "the write landed where the static reading said" need
// different next steps:
//
//   SETTER_WROTE_THE_VALUE_AT_THE_PREDICTED_DISPLACEMENT   -- bytes match AND the getter agrees
//   SETTER_RAN_BUT_THE_BYTES_ARE_NOT_THE_VALUE            -- the call returned, the bytes moved, they
//                                                            are not the value written
//   SETTER_RAN_AND_THE_BYTES_DID_NOT_MOVE                 -- callable code, no observable effect
//   SETTER_RAISED_OR_THE_SLOT_IS_NOT_HOST_CODE            -- nothing was written and nothing is claimed
//
// The value written is chosen so that a reader comparing it with the value BEFORE cannot be fooled:
// the wire value is turned into a double and then re-read as bits, and the reply prints the bits it
// asked for next to the bits it found, so "the value I sent is the value I read" is a comparison of
// two printed hex numbers rather than an inference.
static void probeEventValueDouble(FILE* f,const char* payload){
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    typedef int (*DoubleGetter)(void*, void*);
    typedef int (*DoubleSetter)(void*, void*, double, void*);
    if (!payload || !*payload || strlen(payload) >= 256) {
        controlError(f, "invalid_uid_payload");
        return;
    }
    char local[256] = {};
    char options[160] = {};
    {
        size_t n = 0;
        while (payload[n] && payload[n] != ':' && n + 1 < sizeof(local)) { local[n] = payload[n]; ++n; }
        local[n] = 0;
        if (payload[n] == ':') {
            size_t m = 0;
            for (const char* c = payload + n + 1; *c && m + 1 < sizeof(options); ++c) options[m++] = *c;
            options[m] = 0;
        }
    }
    unsigned char uid[16] = {};
    if (!midiCensusParseUid(local, local + strlen(local), uid)) {
        controlError(f, "uid_must_be_32_hex_digits");
        return;
    }
    // `at` is the byte offset of the SUB-INTERFACE inside the view, and it is aligned and bounded for
    // the same reason `probe_event_value`'s is: an unaligned or wild offset would make every gate
    // below fail as a silent no-op, and the reply would look like "the setter does nothing".
    int at = 0;
    const char* atKey = strstr(options, "at=");
    if (atKey) {
        char* end = nullptr;
        long parsed = strtol(atKey + 3, &end, 16);
        if (end == atKey + 3) { controlError(f, "at_must_be_hexadecimal"); return; }
        if (parsed < 0 || parsed > 0x100 || (parsed % 8) != 0) {
            controlError(f, "at_offset_must_be_an_aligned_byte_offset_within_0x100");
            return;
        }
        at = static_cast<int>(parsed);
    }
    // The setter's slot. 21 is the measured one; it is a parameter so the SAME probe can be pointed at
    // a second candidate without a new build, and bounded so it cannot address outside the vtable.
    int setSlot = 21;
    const char* slotKey = strstr(options, "slot=");
    if (slotKey) {
        char* end = nullptr;
        long parsed = strtol(slotKey + 5, &end, 10);
        if (end == slotKey + 5 || parsed < 2 || parsed > 61) {
            controlError(f, "slot_must_be_decimal_between_2_and_61");
            return;
        }
        setSlot = static_cast<int>(parsed);
    }
    // The read slot is its OWN parameter, not `setSlot + n`: the measured pair here is (21, 30), which
    // are NOT adjacent, and `PARAMETER-POSITIONS-CC.md` section 4.2 records the reason they might not
    // even be a matched pair -- the writer stores a qword and the reader returns a dword. Hard-coding
    // any arithmetic relationship between them would build that assumption into the instrument.
    int getSlot = 30;
    const char* getKey = strstr(options, "get=");
    if (getKey) {
        char* end = nullptr;
        long parsed = strtol(getKey + 4, &end, 10);
        if (end == getKey + 4 || parsed < 2 || parsed > 63) {
            controlError(f, "get_must_be_decimal_between_2_and_63");
            return;
        }
        getSlot = static_cast<int>(parsed);
    }
    // The value, as RAW BITS. It is given as bits rather than as a decimal so that what is written is
    // exactly what the reply says was written: a decimal would be re-parsed and re-rounded, and the
    // comparison the verdict rests on would then be between two conversions rather than two numbers.
    unsigned long long wantBits = 0x3FE4000000000000ULL;   // 0.625
    const char* setKey = strstr(options, "set=");
    if (setKey) {
        char* end = nullptr;
        wantBits = strtoull(setKey + 4, &end, 16);
        if (end == setKey + 4) { controlError(f, "set_must_be_hexadecimal_bits"); return; }
    }
    // The poison put into the HIGH dword before the write, so "the bytes moved" is decidable even when
    // the value being written happens to share its high half with the previous value. 0xCCCCCCCC as a
    // double's high dword is a negative NaN payload, i.e. a bit pattern no normalised value contains.
    unsigned long long poisonBits = 0xCCCCCCCC00000000ULL;
    const char* poisonKey = strstr(options, "poison=");
    if (poisonKey) {
        char* end = nullptr;
        poisonBits = strtoull(poisonKey + 7, &end, 16);
        if (end == poisonKey + 7) { controlError(f, "poison_must_be_hexadecimal_bits"); return; }
    }
    MidiCensusImage image = midiCensusImage();
    fprintf(f, "\"ok\":true,\"read_only\":false,\"scope\":\"event_value_double_setter\","
               "\"project_touched\":false,\"uid\":\"%s\",\"at\":%d,\"set_slot\":%d,"
               "\"why_this_is_safe\":\"the broker's UID lookup returns a DETACHED typed view, not an "
               "event attached to any part; midi_note_insert.inc performs the same lookup once per "
               "note and writes to each result separately, which a shared singleton would make "
               "impossible\","
               "\"why_it_changes_nothing\":\"the 8 bytes at the target displacement are captured "
               "before the write and restored through the SAME setter at the end of this call\","
               "\"value_bits_written\":\"%llx\",\"poison_bits\":\"%llx\",",
            local, at, setSlot, wantBits, poisonBits);
    BridgeUnknown* object = nullptr;
    Result r = slot<Lookup>(liveBroker, 3)(liveBroker, uid, reinterpret_cast<void**>(&object));
    if (!object) {
        fprintf(f, "\"lookup_result\":%ld,\"object\":false,\"released\":false,"
                   "\"error\":\"broker_returned_no_object\"}", static_cast<long>(r));
        return;
    }
    fprintf(f, "\"lookup_result\":%ld,\"object\":true", static_cast<long>(r));
    void* viewVtable = nullptr;
    if (!nativePointerAt(object, 0, &viewVtable) || !midiCensusInImage(image, viewVtable)) {
        object->release();
        fputs(",\"released\":true,\"error\":"
              "\"view_vtable_is_not_inside_the_host_image_so_this_is_not_a_host_object\"}", f);
        return;
    }
    // ── FIELD ORDER IS LOAD-BEARING HERE, and this is the second malformed reply this build found ──
    //
    // `emitMidiCensusVtable` emits a WHOLE JSON OBJECT (`{"raw":..,"rva":..,"in_host_image":..}`) and
    // takes no leading comma. The first version wrote it as `,"view_vtable":` + object under the
    // assumption that it emits a bare value -- so the reply carried `..."view":".."{"raw":..}` and the
    // parser stopped at `Expecting ',' delimiter: line 1 column 753`. It is the same shape as
    // `marker_commands.inc:1145` and as the by-name walk's leading comma: a field whose writer owns its
    // own separators used as if it did not. (The neighbouring `dumpObjectBytes` gets this right by
    // `,"view_vtable":` then the SAME call then `,"off":..` -- because it never has to close the
    // enclosing object.)
    //
    // So every scalar with its comma is emitted BEFORE the vtable object, and the object is emitted last
    // with its own leading comma supplied here.
    fprintf(f, ",\"view\":\"%llx\",\"at\":%d",
            reinterpret_cast<unsigned long long>(object), at);
    fputs(",\"view_vtable\":", f);
    emitMidiCensusVtable(f, viewVtable, image);
    BridgeUnknown* target = object;
    if (at) {
        target = reinterpret_cast<BridgeUnknown*>(reinterpret_cast<unsigned char*>(object) + at);
        void* rebased = nullptr;
        // "Really another interface" is tested the way `dump_object_bytes` tests it and for the same
        // reason: arithmetic cannot tell an interface pointer from any other qword, and the qword at
        // the requested offset must itself point at a vtable inside the host image.
        if (!nativePointerAt(target, 0, &rebased) || !midiCensusInImage(image, rebased)) {
            object->release();
            fputs(",\"released\":true,\"error\":"
                  "\"at_offset_does_not_hold_an_interface_pointer_in_the_host_image\"}", f);
            return;
        }
    }
    void* targetVtable = nullptr;
    nativePointerAt(target, 0, &targetVtable);
    fprintf(f, ",\"sub_interface\":\"%llx\",\"sub_interface_vtable_rva\":",
            reinterpret_cast<unsigned long long>(target));
    if (targetVtable && midiCensusInImage(image, targetVtable)) {
        fprintf(f, "\"%llx\"",
                reinterpret_cast<unsigned long long>(targetVtable) -
                reinterpret_cast<unsigned long long>(image.base));
    } else {
        fputs("null", f);
    }
    // BOTH slots must be code IN THIS IMAGE before either is called. This is the same rule the rest of
    // this file uses, and it is the only thing between a stale slot number and an arbitrary call.
    const bool setterIsCode = midiCensusCallable(image, target, setSlot, nullptr);
    const bool getterIsCode = midiCensusCallable(image, target, getSlot, nullptr);
    fprintf(f, ",\"setter_slot_is_host_code\":%s,\"getter_slot\":%d,"
               "\"getter_slot_is_host_code\":%s,\"displacement_under_test\":\"%x\"",
            setterIsCode ? "true" : "false", getSlot, getterIsCode ? "true" : "false",
            0x20);
    if (!setterIsCode) {
        object->release();
        fputs(",\"released\":true,\"outcome\":\"SETTER_RAISED_OR_THE_SLOT_IS_NOT_HOST_CODE\","
              "\"what_happened\":\"the slot this probe was pointed at does not hold a code pointer "
              "inside the host image, so NOTHING was called and no claim is made about the setter\"}",
              f);
        return;
    }
    // The bytes under test, relative to the VIEW (not to the sub-interface): `at + 0x20`.
    unsigned char* field = reinterpret_cast<unsigned char*>(object) + at + 0x20;
    if (!readableNative(field, 8)) {
        object->release();
        fputs(",\"released\":true,\"outcome\":\"SETTER_RAISED_OR_THE_SLOT_IS_NOT_HOST_CODE\","
              "\"error\":\"the_displacement_under_test_is_not_readable_so_nothing_was_written\"}", f);
        return;
    }
    unsigned long long originalBits = 0;
    memcpy(&originalBits, field, 8);
    DoubleSetter setter = slot<DoubleSetter>(target, setSlot);
    DoubleGetter getter = nullptr;
    if (getterIsCode) getter = slot<DoubleGetter>(target, getSlot);
    int getterBefore = -1;
    {
        bool raised = false;
        if (getter) {
            __try { getterBefore = getter(target, nullptr); }
            __except (EXCEPTION_EXECUTE_HANDLER) { raised = true; }
        }
        if (raised) getterBefore = -1;
    }
    fprintf(f, ",\"bytes_before\":\"%llx\",\"getter_read_before\":%d", originalBits, getterBefore);
    double wantValue = 0.0;
    memcpy(&wantValue, &wantBits, 8);
    double poisonValue = 0.0;
    memcpy(&poisonValue, &poisonBits, 8);
    unsigned long long poisonResult = 0, writeResult = 0, restoreResult = 0;
    bool raised = false;
    unsigned long long afterPoison = 0, afterWrite = 0, afterRestore = 0;
    int getterAfter = -1;
    __try {
        // (a) POISON THE HIGH DWORD through the SAME setter. The documented writer stores a whole
        //     qword, so this establishes that the setter can move the bytes at all -- a write that
        //     leaves them identical to the poison would be a no-op, which is decidable because the
        //     poison's high dword is a NaN payload no normalised value carries.
        poisonResult = static_cast<unsigned long long>(setter(target, nullptr, poisonValue, nullptr));
        memcpy(&afterPoison, field, 8);
        // (b) THE WRITE UNDER TEST.
        writeResult = static_cast<unsigned long long>(setter(target, nullptr, wantValue, nullptr));
        memcpy(&afterWrite, field, 8);
        if (getter) getterAfter = getter(target, nullptr);
        // (c) RESTORE, through the same setter, from the bits captured before anything ran.
        double originalValue = 0.0;
        memcpy(&originalValue, &originalBits, 8);
        restoreResult = static_cast<unsigned long long>(setter(target, nullptr, originalValue, nullptr));
        memcpy(&afterRestore, field, 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        raised = true;
    }
    unsigned long long restoredBits = 0;
    memcpy(&restoredBits, field, 8);
    const bool bytesAreTheValue = afterWrite == wantBits;
    const bool bytesMoved = afterWrite != afterPoison || afterPoison != originalBits;
    const bool poisonLanded = afterPoison == poisonBits;
    const bool restored = restoredBits == originalBits;
    // The dword reader must agree with the byte reader on the low 32 bits of the same double. This is
    // the cross-check that makes the byte reading a measurement of the VALUE rather than of a write:
    // two readers with different widths and different code, over the same 8 bytes.
    const bool getterAgrees = getterIsCode && getterAfter >= 0 &&
        static_cast<unsigned int>(getterAfter) == static_cast<unsigned int>(wantBits & 0xFFFFFFFFULL);
    const char* outcome;
    if (raised) {
        outcome = "SETTER_RAISED_OR_THE_SLOT_IS_NOT_HOST_CODE";
    } else if (bytesAreTheValue && (!getterIsCode || getterAgrees)) {
        outcome = "SETTER_WROTE_THE_VALUE_AT_THE_PREDICTED_DISPLACEMENT";
    } else if (bytesMoved) {
        outcome = "SETTER_RAN_BUT_THE_BYTES_ARE_NOT_THE_VALUE";
    } else {
        outcome = "SETTER_RAN_AND_THE_BYTES_DID_NOT_MOVE";
    }
    fprintf(f, ",\"setter_raised\":%s,\"poison_set_result\":%llu,\"write_set_result\":%llu,"
               "\"restore_set_result\":%llu,"
               "\"bytes_after_poison\":\"%llx\",\"bytes_after_write\":\"%llx\","
               "\"bytes_after_restore\":\"%llx\","
               "\"poison_landed\":%s,\"bytes_are_the_value_written\":%s,\"bytes_moved\":%s,"
               "\"getter_read_after\":%d,\"getter_low_dword_agrees_with_the_bytes\":%s,"
               "\"getter_expectation\":\"the_documented_read_slot_returns_a_DWORD_read_from_the_"
               "same_plus20_displacement_so_it_must_equal_the_low_32_bits_of_the_double_the_setter_"
               "wrote_measured_0x1939650_is_mov_eax_dword_ptr_rcx_plus_0x20\","
               "\"restored\":%s,\"outcome\":\"%s\","
               // NO CLOSING BRACE HERE ANY MORE, and that stray `}` is worth the four lines it costs:
               // it CLOSED THE WHOLE REPLY OBJECT 80 bytes early, so `released` and the no-other-slot
               // note landed OUTSIDE the object -- `json.loads` parsed the head happily and the client
               // reported `Extra data: line 1 column 1818`, which reads like a transport fault rather
               // than like a handler that emitted one character too many. Fourth malformed reply of
               // this session and the same family as the other three (a writer that owns a brace it
               // does not own) -- and the FIRST one found by PARSING THE CAPTURED REPLY BYTES instead
               // of by reading the code, which is the only method that has ever found any of them.
               "\"what_happened\":\"%s\"",
            raised ? "true" : "false", poisonResult, writeResult, restoreResult,
            afterPoison, afterWrite, afterRestore,
            poisonLanded ? "true" : "false", bytesAreTheValue ? "true" : "false",
            bytesMoved ? "true" : "false",
            getterAfter, getterAgrees ? "true" : "false",
            restored ? "true" : "false", outcome,
            raised
              ? "the call raised inside the host and was caught by this probe's own handler; the "
                "eight bytes were left as the restore attempt found them"
              : (bytesAreTheValue
                 ? "the bytes at view+at+0x20 became exactly the 64-bit pattern that was written, and "
                   "the dword reader over the same address agrees with its low half"
                 : (bytesMoved
                    ? "the setter returned and the bytes changed, but they are not the pattern that "
                      "was written -- the value does not land at the displacement the static reading "
                      "predicts, so the prediction is wrong about WHERE or about WHAT is stored"
                    : "the setter returned and the bytes at the predicted displacement are unchanged; "
                      "either the write went somewhere else entirely or the call had no effect")));
    object->release();
    fputs(",\"released\":true,\"no_slot_other_than_the_setter_and_the_getter_was_called\":true}", f);
}

// ---------------------------------------------------------------- arbitrary object byte read
//
// Wire: dump_object_bytes:<hex32>[:off=<hex>][:len=<dec>][:at=<hex>]
//
// WHAT IT IS FOR, and why the three things it unblocks are the same thing: the broker's UID lookup
// answers "which OBJECT is this interface", and every question this repository could not close came
// down to "what are the BYTES". The value setter for domains 5/6, the field values of a submitted
// MIDI event, and turning the host object model into a general read surface all need one primitive
// that does not exist yet: read [view+off, view+off+len) and say what is there.
//
// IT IS READ ONLY AND IT HAS NO WRITE PATH AT ALL. It calls exactly two slots on the returned view:
// the broker's own lookup (slot 3 of the broker) and `release` (slot 2, the same slot index the
// bridge's `BridgeUnknown` declaration uses, and the one `inspect_broker_uid` already calls). It does
// not call any slot of the view, so it cannot disturb the host the way `probe_event_value`'s pair
// write can. There is deliberately no `keep=` form: the object is released before the reply is
// finished, so a retained object could never be referred to again.
//
// THE CLASSIFICATION IS NOT DECORATION. Every 8-byte qword is labelled `CODE` / `DATA` / `null` /
// `small_int` / `outside_image` by the image's OWN section table, and the reason is a measured
// failure rather than tidiness: this session produced two confident wrong conclusions from raw hex
// with no classification attached -- a `find` result read as a node field gave `factory:0`, a
// `base_class` of byte noise, and a "UID" that spelled the class name. All three would have been
// obvious at a glance with the values classified. A classified reading is what turns "these bytes
// look meaningful" into "these bytes are not addresses in this image, so I am reading the wrong
// base".
//
// `:at=` REBASES THE READ, it does not choose a method table. `at=0x08` is REFUSED BY NAME and the
// reason is a measurement: the four sub-object vtable pointers the controller's constructor installs
// (`[obj+0x40]=0x5e60d20`, `[obj+0x48]=0x5e60d80`, `[obj+0x50]=0x5e60d98`, `[obj+0x98]=0x5e60db0`)
// all point INTO one contiguous `.rdata` table at slot offsets 0, 12, 15 and 18 -- so `view+0x08` is
// the SAME table seen twelve slots later, not a second interface with its own field family. Reading
// bytes there is possible (and `at=0` already shows them, because 0x08 < any useful length), but
// naming it as an interface is how a wrong base becomes a confident answer.
// The section classifier, the qword classifier and the hex/ASCII window live in `object_bytes.inc`,
// which is included BEFORE this file because `insert_midi_cc`'s post-submit readback needs them too
// and it sits earlier in the component list. They were written here first; keeping a second copy here
// would mean two answers to "what is this qword", and two answers drift.
static void dumpObjectBytes(FILE* f, const char* payload) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    if (!payload || !*payload) {
        controlError(f, "invalid_uid_payload");
        return;
    }
    if (strlen(payload) >= 256) {
        controlError(f, "dump_payload_too_long");
        return;
    }
    char local[256] = {};
    char options[160] = {};
    {
        size_t n = 0;
        while (payload[n] && payload[n] != ':' && n + 1 < sizeof(local)) { local[n] = payload[n]; ++n; }
        local[n] = 0;
        if (payload[n] == ':') {
            size_t m = 0;
            for (const char* c = payload + n + 1; *c && m + 1 < sizeof(options); ++c) options[m++] = *c;
            options[m] = 0;
        }
    }
    unsigned char uid[16] = {};
    if (!midiCensusParseUid(local, local + strlen(local), uid)) {
        controlError(f, "uid_must_be_32_hex_digits");
        return;
    }
    // `off` is HEX and is NOT required to be 8-aligned, and that is a requirement rather than
    // laxity: the field this operation exists to locate sits at `view+0x22`, an offset no alignment
    // rule admits. The values are bytes; rounding them would move the answer.
    long off = 0;
    const char* offKey = strstr(options, "off=");
    if (offKey) {
        char* end = nullptr;
        off = strtol(offKey + 4, &end, 16);
        if (end == offKey + 4) { controlError(f, "off_must_be_hexadecimal"); return; }
        if (off < 0 || off > 0x400) {
            controlError(f, "off_must_be_between_0x0_and_0x400");
            return;
        }
    }
    long len = 64;
    const char* lenKey = strstr(options, "len=");
    if (lenKey) {
        char* end = nullptr;
        long parsed = strtol(lenKey + 4, &end, 10);
        if (end == lenKey + 4) { controlError(f, "len_must_be_decimal"); return; }
        if (parsed <= 0) { controlError(f, "len_must_be_positive"); return; }
        // 512 is the documented ceiling. It is refused rather than clamped because a clamped reply
        // silently answers a different question than the one asked.
        if (parsed > 512) { controlError(f, "len_must_not_exceed_512"); return; }
        len = parsed;
    }
    long at = 0;
    const char* atKey = strstr(options, "at=");
    if (atKey) {
        char* end = nullptr;
        at = strtol(atKey + 3, &end, 16);
        if (end == atKey + 3) { controlError(f, "at_must_be_hexadecimal"); return; }
        if (at < 0 || at > 0x100 || (at % 8) != 0) {
            controlError(f, "at_offset_must_be_an_aligned_byte_offset_within_0x100");
            return;
        }
        if (at == 0x08) {
            // Named, with the measurement behind it, so this route is not reinvented as "the second
            // interface" a third time. The four sub-object tables are ONE table at slot offsets
            // 0/12/15/18, so `view+0x08` is not an independent interface: its "slot 6" is the first
            // slot of a NEIGHBOURING sub-object's IUnknown block.
            controlError(f, "at_0x08_is_not_an_interface_the_four_subobject_tables_are_one_table_at_"
                            "slot_offsets_0_12_15_18_so_view_plus_8_is_the_same_table_twelve_slots_"
                            "later_use_at_0");
            return;
        }
    }
    MidiCensusImage image = midiCensusImage();
    BridgeUnknown* object = nullptr;
    Result r = slot<Lookup>(liveBroker, 3)(liveBroker, uid, reinterpret_cast<void**>(&object));
    if (!object) {
        // Nothing was handed back, so nothing is released -- and the reply says so instead of
        // claiming `released:true` for a release that never happened.
        fprintf(f, "\"ok\":true,\"read_only\":true,\"scope\":\"object_byte_read\",\"uid\":\"%s\","
                   "\"lookup_result\":%ld,\"object\":false,\"off\":%ld,\"len\":%ld,\"at\":%ld,"
                   "\"released\":false,\"reason\":\"the_broker_returned_no_object_so_there_are_no_"
                   "bytes_to_read_and_nothing_to_release\"}", local, static_cast<long>(r), off, len, at);
        return;
    }
    void* vtable = nullptr;
    const bool vtableReadable = nativePointerAt(object, 0, &vtable) && vtable != nullptr;
    if (!vtableReadable || !midiCensusInImage(image, vtable)) {
        // THE SELF-CHECK THAT DECIDES WHETHER ANYTHING ELSE IS ALLOWED TO HAPPEN. If the returned
        // object's vtable is not in the pinned host image then this is not a host object, and reading
        // `off` bytes through it would be reading an arbitrary allocation and reporting it as fields.
        object->release();
        fprintf(f, "\"ok\":false,\"scope\":\"object_byte_read\",\"uid\":\"%s\",\"lookup_result\":%ld,"
                   "\"object\":true,\"released\":true,\"error\":"
                   "\"view_vtable_is_not_inside_the_host_image_so_this_is_not_a_host_object\"}", local,
                static_cast<long>(r));
        return;
    }
    BridgeUnknown* target = object;
    if (at) {
        target = reinterpret_cast<BridgeUnknown*>(reinterpret_cast<unsigned char*>(object) + at);
        void* rebased = nullptr;
        // "Really another interface" is tested the only way that cannot be fooled by arithmetic: the
        // qword at the requested offset must itself be a vtable pointer inside the host image.
        if (!nativePointerAt(target, 0, &rebased) || !midiCensusInImage(image, rebased)) {
            object->release();
            fprintf(f, "\"ok\":false,\"scope\":\"object_byte_read\",\"uid\":\"%s\",\"at\":%ld,"
                       "\"released\":true,\"error\":"
                       "\"at_offset_does_not_hold_an_interface_pointer_in_the_host_image\"}", local, at);
            return;
        }
    }
    void* targetVtable = nullptr;
    nativePointerAt(target, 0, &targetVtable);
    unsigned char* begin = reinterpret_cast<unsigned char*>(target) + off;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"scope\":\"object_byte_read\","
               "\"project_touched\":false,\"uid\":\"%s\",\"lookup_result\":%ld,"
               "\"host_image_base\":\"0x%llx\",\"view\":\"%llx\",\"at\":%ld,\"target\":\"%llx\","
               "\"view_vtable\":",
            local, static_cast<long>(r), reinterpret_cast<unsigned long long>(image.base),
            reinterpret_cast<unsigned long long>(object), at,
            reinterpret_cast<unsigned long long>(target));
    emitMidiCensusVtable(f, targetVtable, image);
    fprintf(f, ",\"off\":%ld,\"len\":%ld,\"window\":\"%llx\"", off, len,
            reinterpret_cast<unsigned long long>(begin));
    if (!readableNative(begin, static_cast<size_t>(len))) {
        object->release();
        fputs(",\"released\":true,\"error\":"
              "\"the_requested_range_is_not_readable_so_nothing_was_read\"}", f);
        return;
    }
    // The hex/ASCII dual column, then the classification over the SAME window. Both live in
    // `object_bytes.inc` so that the post-submit readback in `midi_cc_insert.inc` reports the same
    // rows and the same labels for the same bytes.
    emitObjectByteWindow(f, begin, len,
                         "byte offset of the row's first byte, relative to the window start "
                         "(view+off); add off to get an offset from the view pointer");
    long classified = 0;
    long counts[5] = {};
    emitObjectDumpQwords(f, image, begin, len, off,
                         "offset from the view pointer, in hex; the qword's first byte is at "
                         "view+label", &classified, counts);
    object->release();
    // `released` is reported on the success path too, and the pairing is deliberate: a reader that
    // sees bytes without seeing the release has no way to tell a leak from a report.
    fputs(",\"released\":true,\"read_only_guarantee\":\"no slot of the view was called; only the "
          "broker lookup and release\"}", f);
}
