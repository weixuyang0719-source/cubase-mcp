// READ-ONLY MIDI note inspection:
// inspect_midi_notes[:part=<pct>][:limit=1..512][:pitch=0..127]
// Production classification uses the concrete stored-note (iterator) vtable RVA 0x5f3bcc8 only
// after exact binary signatures prove its QI pointer adjustment and typed field getters.
// CODEX_RAW_UNIT_PART is an optional cross-check, never a project requirement.
// The typed view/factory vtable 0x5f3bdd0 is distinct from the stored child, and 0x5f3b8f8 is the
// registry-created MMidiNote main vtable (block offset 0x720) -- neither one is the stored child.
// Pitch and normalized velocity are bounded raw reads with exact layout gates; no
// typed getter is called on a submitted note. Generic event readers supply start/duration.
// Pitch filters apply only when all note values are readable; otherwise unfiltered
// rows and a reason are returned. Unsupported binary identities refuse explicitly.
// Original measurement history is preserved in the audit backup and evidence document.
// Dependencies: midi_cc_census.inc, project_history.inc, genericEventID, midiProbeNoteID.
#include "midi_raw_fields.inc"
#include "midi_controller_raw_fields.inc"
#include "bridge-grow-array.hpp"

static const int midiNoteReadCap = bridge_ceiling::kMidiEventsPerPart;   // build 45: was 512 (fixed arrays); now the named memory-safety ceiling
static const int midiNoteReadDefaultLimit = 64;
static const double midiNoteEpsilon = 1e-9;

// The retained part that carries the positive control: one part, one note, created by this
// repository's own verified probe and deliberately kept.
static const wchar_t* const midiNoteControlPartW = L"CODEX_RAW_UNIT_PART";

// The optional `:keep` tail of a note-insert payload, split off IN PLACE.
//
// WHY THIS EXISTS. `insert_midi_notes` undoes its own edit when it succeeds -- which is the right
// default and is why its tracks never accumulate -- but it means the part it created cannot be
// READ after the call returns, so the note CLASS could never be measured against known content.
// The measured consequence is recorded in `note-class-control.json`: the census of
// `CODEX_MIDI_NOTES_PART` came back with `child_count: null` and `found:false`, because the part
// was already gone.
//
// The keep form is a separate wire shape rather than a flag hidden inside the existing one, and it
// is spelled with its own colon (`insert_midi_notes:keep:<count>|...`) so no prefix can swallow the
// other and `test_dispatch_offsets.py` can check both mechanically. A caller that asks for it is
// asking for a track that STAYS, and the reply says so in `kept_for_review`.
static bool midiNoteInsertSplitKeep(const char* payload, bool* keep, const char** rest) {
    static const char* const marker = "keep:";
    *keep = false;
    *rest = payload;
    if (!payload) return true;
    if (strncmp(payload, marker, strlen(marker))) return true;
    *keep = true;
    *rest = payload + strlen(marker);
    return *rest && **rest;
}

#include "midi-note-read-types.hpp"   // build 46a: MidiNoteRow / MidiNoteRead (R46)

// The two reads this file uses, declared HERE rather than next to the constants because they name
// `MidiNoteRead` and C++ needs the type first. `MidiNoteRead` is ~20 KB, so both are kept out of the
// handler's frame: these operations run on a thread this bridge created, where a 20 KB local in a
// handler is a real cost (see the stack budget note in `logical_quantize.inc`, which records the
// measurement that made it worth removing).
static MidiNoteRead midiNoteControlRead;
static MidiNoteRead midiNoteReadScratch;

// How the reference note class was obtained, and whether it was obtained at all. A caller must be
// able to tell "the reference is a part this repository created with one note" from "no reference",
// because only the first one licenses a note count.
struct MidiNoteClass {
    void* vtable = nullptr;
    unsigned long long rva = 0;
    int controlChildren = 0;
    const char* controlStatus = "not_checked";
    bool confirmed = false;
    const char* error = "not_attempted";
};

// The payload. Each section is independently optional and may appear in any order; an UNKNOWN
// section is refused rather than ignored, on the same reasoning as the preset census: this wire
// has nothing further down that would reject it later, so `limitt=5` would silently take the
// default and the caller would read a filtered listing as a complete one.
struct MidiNoteReadArgument {
    bool ok = false;
    const char* error = nullptr;
    char part[3072] = {};
    bool hasPart = false;
    uintptr_t partId=0;bool hasPartId=false,hasPartPath=false;
    int partPath[midiPartResolveMaxDepth]={},partPathLength=0;
    int limit = midiNoteReadDefaultLimit;
    int pitchFilter = 0;                 // MIDI pitch 0..127
    bool hasPitchFilter = false;
};

static bool midiNoteReadArgument(const char* argument, MidiNoteReadArgument* out) {
    if (!argument || !*argument) { out->ok = true; return true; }
    const char* cursor = argument;
    for (;;) {
        const char* colon = strchr(cursor, ':');
        const size_t length = colon ? static_cast<size_t>(colon - cursor) : strlen(cursor);
        if (length == 0) { out->error = "empty_argument_section"; return false; }
        if (length >= 5 && !strncmp(cursor, "part=", 5)) {
            if (out->hasPart) { out->error = "repeated_part_section"; return false; }
            if (length - 5 >= sizeof(out->part)) { out->error = "part_name_too_long"; return false; }
            memcpy(out->part, cursor + 5, length - 5);
            out->part[length - 5] = 0;
            percentDecodeInPlace(out->part);
            if (!out->part[0]) { out->error = "part_name_empty_after_decode"; return false; }
            out->hasPart = true;
        } else if(length>=8&&!strncmp(cursor,"part_id=",8)){
            if(out->hasPartId){out->error="repeated_part_id";return false;}
            size_t n=length-8;if(!n||n>16){out->error="invalid_part_id";return false;}
            uintptr_t value=0;for(size_t i=0;i<n;++i){int h=cursor[8+i]>='0'&&cursor[8+i]<='9'?cursor[8+i]-'0':
                cursor[8+i]>='a'&&cursor[8+i]<='f'?cursor[8+i]-'a'+10:cursor[8+i]>='A'&&cursor[8+i]<='F'?cursor[8+i]-'A'+10:-1;
                if(h<0){out->error="invalid_part_id";return false;}value=(value<<4)|(uintptr_t)h;}
            if(!value){out->error="invalid_part_id";return false;}out->partId=value;out->hasPartId=true;
        } else if(length>=10&&!strncmp(cursor,"part_path=",10)){
            if(out->hasPartPath){out->error="repeated_part_path";return false;}size_t pos=10;
            while(pos<length){int value=0,digits=0;
                while(pos<length&&cursor[pos]>='0'&&cursor[pos]<='9'){value=value*10+cursor[pos++]-'0';if(++digits>7||(size_t)value>=bridge_ceiling::kChildrenPerNode){out->error="invalid_part_path";return false;}}
                if(!digits||out->partPathLength>=midiPartResolveMaxDepth){out->error="invalid_part_path";return false;}
                out->partPath[out->partPathLength++]=value;
                if(pos<length){if(cursor[pos++]!='.'||pos==length){out->error="invalid_part_path";return false;}}
            }
            if(!out->partPathLength){out->error="invalid_part_path";return false;}out->hasPartPath=true;
        } else if (length >= 6 && !strncmp(cursor, "limit=", 6)) {
            char text[16] = {};
            int value = 0, consumed = 0;
            if (length - 6 == 0 || length - 6 > 15) { out->error = "limit_not_a_number"; return false; }
            memcpy(text, cursor + 6, length - 6);
            if (sscanf_s(text, "%d%n", &value, &consumed) != 1 || text[consumed] != 0 ||
                value < 1 || value > midiNoteReadCap) {
                out->error = "limit_out_of_range";
                return false;
            }
            out->limit = value;
        } else if (length >= 6 && !strncmp(cursor, "pitch=", 6)) {
            if (out->hasPitchFilter) { out->error = "repeated_pitch_section"; return false; }
            char text[16] = {};
            int value = 0, consumed = 0;
            if (length - 6 == 0 || length - 6 > 15) { out->error = "pitch_not_a_number"; return false; }
            memcpy(text, cursor + 6, length - 6);
            if (sscanf_s(text, "%d%n", &value, &consumed) != 1 || text[consumed] != 0 ||
                value < 0 || value > 127) {
                out->error = "pitch_filter_out_of_range";
                return false;
            }
            out->pitchFilter = value;
            out->hasPitchFilter = true;
        } else {
            out->error = "unknown_argument_section";
            return false;
        }
        if (!colon) break;
        cursor = colon + 1;
    }
    out->ok = true;
    return true;
}

// Walk one part's children and classify each by vtable. The vtable pointer is read with
// `nativePointerAt` (a pure memory read) and the time pair is read through the generic event
// interface ONLY after `midiCensusCallable` proves slots 20 and 22 hold host code for THIS
// object -- the same gate the deployed census uses, for the same reason: a slot that is absent,
// null, or holds data is never called.
//
// `noteClass` is the CONFIRMED note class vtable, not the note factory's: see the file header for
// the measurement that separated the two. `noteFactoryVtable` is passed only so the reply can
// report whether the two differ, which is the control that keeps this classifier honest.
// One decoder for the bounded public read and complete transactional capture.
// Build 51 (per-event cost): a Note's stored native ticks are memory reads under the pinned layout, and its seconds come
// from the Part context's origin + verified tempo map (1 host call each) instead of QueryInterface + release + two
// host getters (each a context QueryInterface, a type test, the event getter and the tempo conversion). The first Note
// of every walk goes the host way AND the fast way; only a bit-exact match arms the fast path for the rest of the walk.
// Defined in midi-part-tick.inc (included later).
static bool midiNoteFastTimeBegin(BridgeUnknown* partContext,const unsigned char* host,double& origin,uintptr_t& map);
static double midiNoteFastSeconds(const unsigned char* host,uintptr_t map,double absoluteTick);
static bool midiNoteNativeLayout(const unsigned char* host);
struct MidiNoteFastTime{bool armed=false,ready=false;double origin=0;uintptr_t map=0;const unsigned char* host=nullptr;long long fastRows=0,hostRows=0;};
static MidiNoteFastTime*& midiNoteFastActive(){static MidiNoteFastTime* p=nullptr;return p;}
static bool midiNoteReadNative(BridgeUnknown* child,const unsigned char* host,MidiNoteRow& row){
 const uintptr_t a=reinterpret_cast<uintptr_t>(child);if(a<0x20||a>UINTPTR_MAX-0x100||!midiNoteNativeLayout(host))return false;
 const auto* main=reinterpret_cast<const unsigned char*>(a-0x20);if(!readableNative(main+0x58,0x68))return false;
 memcpy(&row.nativeStart,main+0x58,8);memcpy(&row.nativeLength,main+0xb8,8);row.nativeRead=std::isfinite(row.nativeStart)&&std::isfinite(row.nativeLength);return row.nativeRead;
}
template<class Read> static void midiNoteDecodeChild(BridgeUnknown* partContext, BridgeUnknown* child,
 BridgeUnknown* generic,const MidiCensusImage& image,void* noteClass,void* noteFactoryVtable,
 bool rawLayoutConfirmed,bool controllerLayoutConfirmed,Read* out,MidiNoteRow& row){
 using Get=double(*)(void*,void*);const auto host=reinterpret_cast<const unsigned char*>(image.base);
        row.eventId=reinterpret_cast<uintptr_t>(child);
        void* vtable = nullptr;
        if (nativePointerAt(child, 0, &vtable) && vtable) {
            row.vtableRaw = vtable;
            row.vtableInHostImage = midiCensusInImage(image, vtable);
            if (row.vtableInHostImage) {
                row.vtableRva = reinterpret_cast<unsigned long long>(vtable) -
                                reinterpret_cast<unsigned long long>(image.base);
            }
            row.vtableMatchesNoteClass = (noteClass != nullptr && vtable == noteClass);
            row.vtableMatchesNoteFactory = (noteFactoryVtable != nullptr && vtable == noteFactoryVtable);
            if (!out->firstChildVtable && row.vtableInHostImage) out->firstChildVtable = row.vtableRva;
        }
        if (row.vtableMatchesNoteClass) {
            ++out->notes;
            row.valuesRead = midiNoteRawFields(child,host,rawLayoutConfirmed,
                &row.pitch,&row.velocity,&row.velocityNormalized,&row.valuesError);
        } else {
            ++out->otherChildren;row.isController=vtable==host+0x5f3d448;
            if (!out->firstOtherVtable && row.vtableRva) out->firstOtherVtable = row.vtableRva;
            if(row.isController)row.controllerValuesRead=midiControllerRawFields(child,host,controllerLayoutConfirmed,
                &row.controller,&row.controllerValue,&row.controllerNormalized,&row.controllerError);
        }
        if (row.vtableMatchesNoteFactory) ++out->factoryMatches;
        if (row.vtableMatchesNoteClass) midiNoteReadNative(child,host,row);
        MidiNoteFastTime* fast=midiNoteFastActive();
        if (fast && fast->ready && row.vtableMatchesNoteClass && row.nativeRead) {
            const double abs=fast->origin+row.nativeStart;const double start=midiNoteFastSeconds(host,fast->map,abs);
            const double duration=midiNoteFastSeconds(host,fast->map,abs+row.nativeLength)-start;
            if (std::isfinite(start) && std::isfinite(duration)) { row.start=start; row.duration=duration; row.timeRead=true; ++fast->fastRows; }
        } else if (generic && partContext && midiCensusCallable(image, generic, 20, nullptr) &&
            midiCensusCallable(image, generic, 22, nullptr)) {
            Get getPosition = slot<Get>(generic, 20);
            Get getDuration = slot<Get>(generic, 22);
            const double start = getPosition(generic, partContext);
            const double duration = getDuration(generic, partContext);
            if (std::isfinite(start) && std::isfinite(duration)) {
                row.start = start;
                row.duration = duration;
                row.timeRead = true;
            }
            if (fast) ++fast->hostRows;
            if (fast && fast->armed && !fast->ready && row.vtableMatchesNoteClass && row.nativeRead && row.timeRead) {
                const double abs=fast->origin+row.nativeStart;const double s=midiNoteFastSeconds(host,fast->map,abs);
                const double d=midiNoteFastSeconds(host,fast->map,abs+row.nativeLength)-s;
                fast->ready=! compat_pins::compare(&s,&row.start,8)&&! compat_pins::compare(&d,&row.duration,8);if(!fast->ready)fast->armed=false;
            }
        } else {
            out->timeUnreadable = true;
        }
}
static void midiNoteReadChildren(BridgeUnknown* partContext, BridgeUnknown* partEvent,
                                 const MidiCensusImage& image, void* noteClass,
                                 void* noteFactoryVtable, MidiNoteRead* out) {
    using Iterator = BridgeUnknown* (*)(void*);
    using End = bool (*)(void*);
    using Next = BridgeUnknown* (*)(void*);
    using Get = double (*)(void*, void*);
    const auto host = reinterpret_cast<const unsigned char*>(image.base);
    const bool rawLayoutConfirmed = midiNoteRawLayout(host);
    const bool controllerLayoutConfirmed=midiControllerRawLayout(host);
    BridgeUnknown* iterator = slot<Iterator>(partEvent, 28)(partEvent);
    if (!iterator) return;
    MidiNoteFastTime fast;fast.host=host;fast.armed=partContext&&noteClass&&midiNoteFastTimeBegin(partContext,host,fast.origin,fast.map);
    struct FastScope{MidiNoteFastTime* prev;FastScope(MidiNoteFastTime* f):prev(midiNoteFastActive()){midiNoteFastActive()=f;}~FastScope(){midiNoteFastActive()=prev;}}fastScope(&fast);
    while (!slot<End>(iterator, 4)(iterator)) {
        BridgeUnknown* child = slot<Next>(iterator, 3)(iterator);
        if (!child) break;
        if (out->count >= midiNoteReadCap) { out->truncated = true; break; }
        void* childVt = nullptr;
        if (fast.ready && nativePointerAt(child, 0, &childVt) && childVt == noteClass) {   // build 51: no QueryInterface/getters
            MidiNoteRow& row = out->rows[out->count++];
            midiNoteDecodeChild(partContext,child,nullptr,image,noteClass,noteFactoryVtable,
                rawLayoutConfirmed,controllerLayoutConfirmed,out,row);
            if (!row.timeRead) out->timeUnreadable = true;
            continue;
        }
        BridgeUnknown* generic = nullptr;
        if (child->query(genericEventID, reinterpret_cast<void**>(&generic)) != OK || !generic) {
            if (generic) generic->release();
            continue;
        }
        MidiNoteRow& row = out->rows[out->count++];
        midiNoteDecodeChild(partContext,child,generic,image,noteClass,noteFactoryVtable,
            rawLayoutConfirmed,controllerLayoutConfirmed,out,row);
        generic->release();
    }
    iterator->release();
}

// Pin concrete note identity from exact binary signatures. The production identity has
// no project fixture dependency. The retained control part, when present, is only an
// optional cross-check; it cannot replace the pinned identity or authorize an unknown class.
// Quantize and the public note reader share this classifier.
static void midiNoteClassConfirm(BridgeUnknown* generic, BridgeUnknown* rootContext,
                                 const MidiCensusImage& image, MidiNoteClass* out) {
    *out = MidiNoteClass();
    const auto host=reinterpret_cast<const unsigned char*>(image.base);
    out->vtable=midiNoteRawIdentity(host);
    if (!out->vtable) { out->error="unsupported_note_binary_layout"; return; }
    out->rva=0x5f3bcc8;
    out->confirmed=true;
    out->error="";
    // Optional live cross-check; ordinary user projects need no probe fixture.
    if (!generic || !rootContext) { out->controlStatus="root_context_unavailable"; return; }
    MidiCensusFind control;
    findMidiCensusEvent(generic,nullptr,rootContext,nullptr,0,midiNoteControlPartW,control);
    if (!control.matched) {
        out->controlStatus="control_part_absent_optional";
        releaseMidiCensusFind(control); return;
    }
    MidiNoteRead& probe=midiNoteControlRead;
    probe=MidiNoteRead();
    midiNoteReadChildren(control.partContext,control.event,image,out->vtable,nullptr,&probe);
    out->controlChildren=probe.count;
    out->controlStatus=probe.count==1 && probe.rows[0].vtableRaw==out->vtable
        ? "control_agrees" : "control_does_not_match_pinned_note";
    releaseMidiCensusFind(control);
}

static void inspectMidiNotes(FILE* f, const char* argument) {
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Current = BridgeUnknown* (*)(void*);
    using RootContext = BridgeUnknown* (*)(void*, void*);

    MidiNoteReadArgument options;
    if (!midiNoteReadArgument(argument, &options)) {
        fputs("\"ok\":false,\"error\":", f);
        jsonString(f, options.error ? options.error : "invalid_argument");
        fputs(",\"grammar\":\"inspect_midi_notes[:part=<pct>][:limit=1..1048576][:pitch=0..127]\","
              "\"project_touched\":false}", f);
        return;
    }
    MidiCensusImage image = midiCensusImage();
    if (!image.base || !image.size) { controlError(f, "host_image_unavailable"); return; }
    BridgeUnknown* service = nullptr;
    Result r = slot<Lookup>(liveBroker, 3)(liveBroker, projectContextID,
                                          reinterpret_cast<void**>(&service));
    if (r != OK || !service) {
        if (service) service->release();
        controlError(f, "project_context_unavailable");
        return;
    }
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

    // The note factory, through the SAME broker lookup `insert_midi_notes` uses. Its vtable is
    // read, never called, and the object is released immediately: nothing is created or added.
    //
    // IT IS NOT THE CLASSIFIER. Measured: the factory's vtable is RVA 98956704 while the objects a
    // part actually HOLDS carry RVA 98956440, so comparing against the factory answered
    // `note_children: 0` for a part holding five notes. It is kept here because the reply reports
    // whether the two ever coincide, which is the control that keeps this honest.
    void* noteFactoryVtable = nullptr;
    const char* noteFactoryError = nullptr;
    BridgeUnknown* note = nullptr;
    Result nr = slot<Lookup>(liveBroker, 3)(liveBroker, midiProbeNoteID, reinterpret_cast<void**>(&note));
    if (nr == OK && note) {
        if (!nativePointerAt(note, 0, &noteFactoryVtable) || !noteFactoryVtable) {
            noteFactoryError = "note_factory_vtable_unreadable";
        }
        note->release();
    } else {
        if (note) note->release();
        noteFactoryError = "note_factory_unavailable";
    }

    // Binary-proven identity; the retained fixture is an optional cross-check.
    MidiNoteClass noteClass;
    midiNoteClassConfirm(generic, rootContext, image, &noteClass);

    MidiCensusFind find;
    if (options.hasPart) {
        wchar_t wide[256] = {};
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, options.part, -1, wide, 256) <= 0) {
            if (rootContext) rootContext->release();
            generic->release(); project->release(); service->release();
            controlError(f, "part_name_not_utf8");
            return;
        }
        MidiPartTargetSelector selector;selector.name=wide;selector.objectId=options.partId;
        selector.pathLength=options.partPathLength;for(int i=0;i<selector.pathLength;++i)selector.path[i]=options.partPath[i];
        findMidiCensusEventSelected(generic,rootContext,selector,find);
    }

    if(!options.hasPart&&(options.hasPartId||options.hasPartPath)){
        MidiPartTargetSelector selector;selector.objectId=options.partId;selector.pathLength=options.partPathLength;
        for(int i=0;i<selector.pathLength;++i)selector.path[i]=options.partPath[i];
        findMidiCensusEventSelected(generic,rootContext,selector,find);
    }
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,"
          "\"scope\":\"midi_part_children_classified_by_vtable\","
          "\"method\":\"each child's offset-0 vtable pointer is READ and compared with the CONFIRMED "
          "NOTE CLASS -- the pinned stored-note (iterator) vtable 0x5f3bcc8; the optional control part "
          "CODEX_RAW_UNIT_PART cross-checks this identity when present; the time pair "
          "is read through the generic event interface after slots 20 and 22 are proved to hold host "
          "code for that object\","
          "\"classifier\":{\"reference\":\"pinned_binary_note_identity\","
          "\"control_part\":\"CODEX_RAW_UNIT_PART\",\"confirmed\":", f);
    fputs(noteClass.confirmed ? "true" : "false", f);
    fprintf(f, ",\"control_children\":%d,\"vtable_rva\":", noteClass.controlChildren);
    if (noteClass.confirmed) fprintf(f, "%llu", noteClass.rva); else fputs("null", f);
    fputs(",\"control_status\":",f);
    jsonString(f,noteClass.controlStatus);
    fputs(",\"error\":", f);
    if (noteClass.error && *noteClass.error) jsonString(f, noteClass.error); else fputs("\"\"", f);
    fputs(",\"why_it_is_not_the_note_factory\":\"MEASURED: the factory's vtable and the vtable of "
          "the objects a part HOLDS are different values (factory 98956704, stored note 98956440 on "
          "the 2026-10-13 host). An earlier version of this reader compared against the factory and "
          "answered note_children:0 for a part holding five notes.\"},"
          "\"note_factory\":{\"checked\":true,\"vtable\":", f);
    emitMidiCensusVtable(f, noteFactoryVtable, image);
    fputs(",\"error\":", f);
    jsonString(f, noteFactoryError);
    fputc('}', f);
    fprintf(f, ",\"walk_budget\":%d,\"arguments\":{\"part\":", midiCensusMaxWalked);
    if (options.hasPart) jsonString(f, options.part); else fputs("null", f);
    fprintf(f, ",\"limit\":%d,\"pitch_filter\":%d}", options.limit, options.pitchFilter);

    // THE GATE. Without a confirmed reference class there is no note count to report, and an empty
    // list would be read as "this part has no notes" -- a claim this reader would have no basis for.
    // It refuses BY NAME and says how to make the reference available.
    if (!noteClass.confirmed) {
        fputs(",\"found\":false,\"error\":\"unsupported_note_binary_layout\",\"detail\":",f);
        jsonString(f,noteClass.error);
        fputs(",\"project_touched\":false}",f);
        if (rootContext) rootContext->release();
        releaseMidiCensusFind(find);
        generic->release(); project->release(); service->release();
        return;
    }

    emitMidiPartResolution(f,find);
    if ((options.hasPart||options.hasPartId||options.hasPartPath) && !find.matched) {
        // A miss is named, with the walk's own coverage, so "this part is not here" cannot be
        // read as "this part has no notes". `found:false` is written here and this is the ONLY
        // place it appears on the success path: the string "found":true is emitted below only
        // after `find.matched` has been established.
        fprintf(f, ",\"found\":false,\"walked_objects\":%d,\"walk_truncated\":%s,"
                   "\"note_rows\":[],\"note_children\":0,\"part_name_not_found\":%s,"
                   "\"project_touched\":false}",
                find.total, find.truncated ? "true" : "false",
                options.hasPart && find.targetError && !strcmp(find.targetError,"no_concrete_midi_part_matches") ? "true" : "false");
        if (rootContext) rootContext->release();
        releaseMidiCensusFind(find);
        generic->release(); project->release(); service->release();
        return;
    }
    if (!options.hasPart&&!options.hasPartId&&!options.hasPartPath) {
        // No part named is a refusal, not a default: the previous operation in this family
        // (`inspect_part_time`) is hard-wired to one compiled-in part name, and that is exactly
        // what made it useless to a caller who wants to measure a different part. Rather than
        // repeat that, this form reports the parts it DID find so the caller can name one.
        fputs(",\"found\":false,\"error\":\"part_name_required\",\"parts_visible\":[", f);
        int emitted = 0;
        if (rootContext) {
            using Iterator = BridgeUnknown* (*)(void*);
            using End = bool (*)(void*);
            using Next = BridgeUnknown* (*)(void*);
            using ChildContext = BridgeUnknown* (*)(void*, void*);
            BridgeUnknown* it = slot<Iterator>(generic, 28)(generic);
            if (it) {
                int guard = 0;
                while (!slot<End>(it, 4)(it) && guard++ < (int)bridge_ceiling::kChildrenPerNode) {
                    BridgeUnknown* child = slot<Next>(it, 3)(it);
                    if (!child) break;
                    BridgeUnknown* childGeneric = nullptr;
                    if (child->query(genericEventID, reinterpret_cast<void**>(&childGeneric)) == OK &&
                        childGeneric) {
                        BridgeUnknown* childContext = slot<ChildContext>(rootContext, 3)(rootContext, child);
                        // One level down is where PARTS live: a track's children are its parts.
                        BridgeUnknown* it2 = slot<Iterator>(childGeneric, 28)(childGeneric);
                        if (it2) {
                            int guard2 = 0;
                            while (!slot<End>(it2, 4)(it2) && guard2++ < (int)bridge_ceiling::kChildrenPerNode) {
                                BridgeUnknown* part = slot<Next>(it2, 3)(it2);
                                if (!part) break;
                                BridgeUnknown* partGeneric = nullptr;
                                if (part->query(genericEventID, reinterpret_cast<void**>(&partGeneric)) == OK &&
                                    partGeneric) {
                                    wchar_t name[256] = {};
                                    if (midiCensusCopyName(slot<const wchar_t* (*)(void*)>(partGeneric, 10)(partGeneric),
                                                           name, 256)) {
                                        char utf8[512] = {};
                                        if (WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, 512,
                                                                nullptr, nullptr)) {
                                            if (emitted) fputc(',', f);
                                            emitUtf8(f, utf8);
                                            ++emitted;
                                        }
                                    }
                                    partGeneric->release();
                                }
                            }
                            it2->release();
                        }
                        if (childContext) childContext->release();
                        childGeneric->release();
                    }
                }
                it->release();
            }
        }
        fputs("],\"how_to_fix\":\"name one of these with part=<pct-encoded name>\"}", f);
        if (rootContext) rootContext->release();
        generic->release(); project->release(); service->release();
        return;
    }

    // The part's own span, used as the control that the child times are comparable with it.
    double partStart = 0.0, partDuration = 0.0;
    bool partTimeRead = false;
    if (find.parentContext && midiCensusCallable(image, find.event, 22, nullptr) &&
        midiCensusCallable(image, find.event, 20, nullptr)) {
        using Get = double (*)(void*, void*);
        partStart = slot<Get>(find.event, 20)(find.event, find.parentContext);
        partDuration = slot<Get>(find.event, 22)(find.event, find.parentContext);
        partTimeRead = std::isfinite(partStart) && std::isfinite(partDuration);
    }
    MidiNoteRead& read = midiNoteReadScratch;
    read = MidiNoteRead();
    midiNoteReadChildren(find.partContext, find.event, image, noteClass.vtable, noteFactoryVtable,
                         &read);

    fprintf(f, ",\"found\":true,\"part_depth\":%d,\"walked_objects\":%d,\"walk_truncated\":%s,"
               "\"part_time\":{\"read\":%s,\"start_raw\":%.17g,\"duration_raw\":%.17g}",
            find.depth, find.total, find.truncated ? "true" : "false",
            partTimeRead ? "true" : "false", partStart, partDuration);
    // TWO DIFFERENT FIELDS, and they must not share a name: `note_children` is a COUNT and
    // `note_rows` is the ARRAY. An earlier draft emitted two keys called `notes`, which is
    // valid to many parsers and therefore silently loses one of them -- the count would
    // override the array or the reverse, and either way a reader would see a number where the
    // listing was expected.
    fprintf(f, ",\"children_walked\":%d,\"children_truncated\":%s,\"note_children\":%d,"
               "\"other_children\":%d,\"children_matching_the_note_FACTORY_instead\":%d,"
               "\"first_child_vtable_rva\":%llu,\"first_other_vtable_rva\":%llu,"
               "\"any_child_time_unreadable\":%s,",
            read.count, read.truncated ? "true" : "false", read.notes, read.otherChildren,
            read.factoryMatches,
            (unsigned long long)read.firstChildVtable, (unsigned long long)read.firstOtherVtable,
            read.timeUnreadable ? "true" : "false");
    // The discriminating-power control, stated as numbers so a reader does not have to infer it.
    // `children_matching_the_note_FACTORY_instead` is the measured correction: on the 2026-10-13
    // host it is 0 for a part full of notes while `note_children` is 5, which is what proves the two
    // vtables are different values and that this classifier is not the earlier, wrong one.
    fputs("\"discriminating_power\":\"note_children and other_children are counted separately, and "
          "the number of children matching the note FACTORY's vtable is reported as a THIRD number; "
          "a classifier that matched every child would report other_children:0, and the earlier "
          "factory-based classifier reports note_children:0 with this third number equal to the "
          "child count\","
          "\"pitch_and_velocity_method\":\"bounded raw reads, three exact object vtables, "
          "verified QI thunks and typed getter bytes; velocity follows native conversion\","
          "\"note_rows\":[", f);
    bool pitchFilterApplied = options.hasPitchFilter;
    for (int i=0;i<read.count;++i)
        if (read.rows[i].vtableMatchesNoteClass && !read.rows[i].valuesRead) pitchFilterApplied=false;
    int emitted = 0, outsideSpan = 0, negativeStart = 0;
    for (int i = 0; i < read.count; ++i) {
        const MidiNoteRow& row = read.rows[i];
        if (!row.vtableMatchesNoteClass) continue;
        if (pitchFilterApplied && row.pitch != options.pitchFilter) continue;
        if (emitted >= options.limit) break;
        if (row.timeRead && partTimeRead && partDuration > 0.0 &&
            (row.start < partStart - 1e-6 || row.start > partStart + partDuration + 1e-6)) {
            ++outsideSpan;
        }
        if (row.timeRead && row.start < -midiNoteEpsilon) ++negativeStart;
        if (emitted) fputc(',', f);
        fputs("{\"index\":", f);
        fprintf(f, "%d,\"event_id\":\"%llx\",\"kind\":\"note\",\"vtable_rva\":", i,(unsigned long long)row.eventId);
        if (row.vtableInHostImage) fprintf(f, "%llu", row.vtableRva); else fputs("null", f);
        fprintf(f, ",\"vtable_in_host_image\":%s,\"is_note\":%s,"
                   "\"matches_note_factory_instead\":%s,\"time_read\":%s",
                row.vtableInHostImage ? "true" : "false",
                row.vtableMatchesNoteClass ? "true" : "false",
                row.vtableMatchesNoteFactory ? "true" : "false",
                row.timeRead ? "true" : "false");
        if (row.timeRead) fprintf(f, ",\"start_raw\":%.17g,\"duration_raw\":%.17g", row.start, row.duration);
        else fputs(",\"start_raw\":null,\"duration_raw\":null", f);
        fprintf(f, ",\"values_read\":%s,\"pitch\":",row.valuesRead?"true":"false");
        if (row.valuesRead) fprintf(f,"%d,\"velocity\":%d,\"velocity_normalized\":%.17g",
            row.pitch,row.velocity,row.velocityNormalized);
        else fputs("null,\"velocity\":null,\"velocity_normalized\":null",f);
        fputs(",\"values_error\":",f);
        jsonString(f,row.valuesError);
        fputc('}', f);
        ++emitted;
    }
    fprintf(f, "],\"notes_reported\":%d,\"limit\":%d,", emitted, options.limit);
    fprintf(f, "\"notes_outside_the_part_span\":%d,\"notes_with_negative_start\":%d,", outsideSpan,
            negativeStart);
    fprintf(f,"\"pitch_filter_applied\":%s,",pitchFilterApplied?"true":"false");
    if (options.hasPitchFilter && !pitchFilterApplied)
        fputs("\"pitch_filter_reason\":\"some note values are unreadable; returning unfiltered note rows\",",f);
    fputs("\"controller_rows\":[",f);int controllersEmitted=0;
    for(int i=0;i<read.count&&controllersEmitted<options.limit;++i){const auto& row=read.rows[i];if(!row.isController)continue;
        if(controllersEmitted++)fputc(',',f);
        fprintf(f,"{\"index\":%d,\"event_id\":\"%llx\",\"kind\":\"controller\",\"values_read\":%s,\"controller\":",
                i,(unsigned long long)row.eventId,row.controllerValuesRead?"true":"false");
        if(row.controllerValuesRead)fprintf(f,"%d,\"value\":%d,\"normalized_value\":%.17g",row.controller,row.controllerValue,row.controllerNormalized);
        else fputs("null,\"value\":null,\"normalized_value\":null",f);
        fprintf(f,",\"time_read\":%s",row.timeRead?"true":"false");
        if(row.timeRead)fprintf(f,",\"start_raw\":%.17g",row.start);
        else fputs(",\"start_raw\":null",f);
        // A controller is a point event. Its generic length can be a sentinel,
        // as observed on the imported CC fixture; it is not a musical duration.
        fputs(",\"duration_raw\":null,\"duration_semantics\":\"point_event\"",f);
        fputs(",\"values_error\":",f);jsonString(f,row.controllerError);fputc('}',f);
    }
    fprintf(f,"],\"controllers_reported\":%d,",controllersEmitted);
    fputs("\"unit\":\"raw_seconds\",\"project_touched\":false}", f);

    if (rootContext) rootContext->release();
    releaseMidiCensusFind(find);
    generic->release(); project->release(); service->release();
}
