// Object byte reading, shared by every operation that reports raw memory instead of a field value.
//
// WHY THIS IS ITS OWN COMPONENT AND IS INCLUDED FIRST. Two operations need it and they sit at
// opposite ends of the component list: `dump_object_bytes` (midi_cc_census.inc) reads a view the
// broker hands out, and the post-submit readback inside `insert_midi_cc` (midi_cc_insert.inc) reads
// the REAL child objects of a MIDI part -- which is the only way to prove that a MIDI edit landed,
// because the broker's UID lookup returns a NEW instance on every call and therefore can never show
// a committed value (measured: `read_before` was 0/0 after a successful insert). Duplicating the
// classifier into the second file would give two answers to "what is this qword" and they would
// drift; putting it where only the later file can see it means the earlier one cannot use it at all.
//
// THE CLASSIFICATION IS THE POINT, and it is a response to a measured failure rather than tidiness:
// this session produced two confident wrong conclusions from raw hex with no classification attached
// -- a map-lookup result read as a node field gave a `factory` of 0, a `base_class` of byte noise,
// and a "UID" that spelled the class name. Every one of those is visible at a glance once the value
// is labelled against the image's own section table: a qword that should be a vtable pointer and
// comes back `small_int` or `outside_image` says "wrong base address" without anyone having to
// recognise the bytes.
//
// Depends on nothing but <winnt.h> and the C runtime: no bridge state, no host call.
//
// The image range itself lives here rather than in midi_cc_census.inc, where it was written: the
// classifier needs it, and the classifier has to be visible to `insert_midi_cc` as well. Same reason
// as the classifier -- one definition, two users at opposite ends of the include order.
struct MidiCensusImage {
    unsigned char* base = nullptr;
    unsigned long long size = 0;
};

// The vtable-pointer and code-pointer checks below compare against the pinned host image.
// GetModuleHandleW(nullptr) inside this DLL returns Cubase15.exe, which is the image every
// RVA in this repository is relative to (project_history.inc already relies on that).
static MidiCensusImage midiCensusImage() {
    MidiCensusImage image;
    image.base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (!image.base) return image;
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image.base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return image;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image.base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return image;
    image.size = nt->OptionalHeader.SizeOfImage;
    return image;
}

static bool midiCensusInImage(const MidiCensusImage& image, const void* pointer) {
    if (!image.base || !image.size || !pointer) return false;
    auto value = reinterpret_cast<unsigned long long>(pointer);
    auto start = reinterpret_cast<unsigned long long>(image.base);
    return value >= start && value < start + image.size;
}

static bool objectDumpSectionOf(const MidiCensusImage& image, unsigned long long address,
                                char nameOut[9], bool* executableOut, unsigned long long* beginOut,
                                unsigned long long* spanOut) {
    if (executableOut) *executableOut = false;
    if (beginOut) *beginOut = 0;
    if (spanOut) *spanOut = 0;
    if (nameOut) nameOut[0] = 0;
    if (!image.base || !image.size) return false;
    if (address < reinterpret_cast<unsigned long long>(image.base)
        || address >= reinterpret_cast<unsigned long long>(image.base) + image.size) {
        return false;
    }
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image.base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(image.base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const unsigned long long rva = address - reinterpret_cast<unsigned long long>(image.base);
    auto section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        unsigned long long span = section->Misc.VirtualSize;
        if (section->SizeOfRawData > span) span = section->SizeOfRawData;
        if (rva < section->VirtualAddress || rva >= section->VirtualAddress + span) continue;
        // Section names are NOT NUL-terminated in the header: an 8-character name would run straight
        // into the next field entry, so the copy stops at the first NUL rather than trusting one.
        if (nameOut) {
            for (int c = 0; c < 8; ++c) {
                const char ch = reinterpret_cast<const char*>(section->Name)[c];
                nameOut[c] = ch;
                if (!ch) break;
            }
            nameOut[8] = 0;
        }
        if (executableOut) {
            *executableOut = (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
        }
        if (beginOut) *beginOut = reinterpret_cast<unsigned long long>(image.base) + section->VirtualAddress;
        if (spanOut) *spanOut = span;
        return true;
    }
    return false;
}

// `meaning` is "code" for an executable section, "data" otherwise; NULL classifies nothing and is
// used by callers that only want the boolean.
static const char* objectDumpSectionClass(const MidiCensusImage& image, unsigned long long address,
                                          char nameOut[9], unsigned long long* rvaOut) {
    char name[9] = {};
    bool executable = false;
    if (!objectDumpSectionOf(image, address, name, &executable, nullptr, nullptr)) return nullptr;
    if (nameOut) {
        for (int i = 0; i < 9; ++i) nameOut[i] = name[i];
    }
    if (rvaOut) *rvaOut = address - reinterpret_cast<unsigned long long>(image.base);
    return executable ? "CODE" : "DATA";
}

// One qword's classification. `label` is printed verbatim and what it MEANS is stated by the caller
// in the same reply (`qword_label_means` / `window_label_means`): in a `qwords` array it is the
// offset from the object the caller named, in a diagnostic window it is an absolute address. Making
// the caller say which is deliberate -- a reader must never have to guess what an offset is relative
// to, because guessing that is how the object-relative `off=0x58` in `dump_object_bytes`'s own
// specification turned out to be 0x40 away from the field it was supposed to show.
static void emitObjectDumpQword(FILE* f, const MidiCensusImage& image, unsigned long long label,
                                unsigned long long value) {
    fprintf(f, "{\"label\":\"%llx\",\"value\":\"%llx\",\"class\":", label, value);
    if (!value) {
        fputs("\"null\",\"why\":\"all eight bytes are zero\"}", f);
        return;
    }
    if (value < 0x10000ULL) {
        fprintf(f, "\"small_int\",\"as_int\":%llu,"
                   "\"why\":\"below 0x10000, so it cannot be an address in this image\"}", value);
        return;
    }
    char name[9] = {};
    unsigned long long rva = 0;
    const char* kind = objectDumpSectionClass(image, value, name, &rva);
    if (kind) {
        fprintf(f, "\"%s\",\"rva\":\"%llx\",\"section\":\"%s\"}", kind, rva, name);
        return;
    }
    fputs("\"outside_image\",\"why\":\"not inside the pinned host image, so it is a heap or foreign "
          "pointer and any field read through it is not a field of this object\"}", f);
}

// The hex + ASCII dual column over [begin, begin+len). `labelMeans` is emitted once as a sibling of
// the array (`rows_label_means`) and never as an element inside it: an array of row objects with one
// documentation object mixed in breaks every consumer that iterates it, which is the same class of
// mistake as the reply field that held a whole sentence in the evidence slot.
static void emitObjectByteWindow(FILE* f, const unsigned char* begin, long len,
                                 const char* labelMeans) {
    static const char* hexDigits = "0123456789abcdef";
    fputs(",\"rows_label_means\":", f);
    jsonString(f, labelMeans);
    fputs(",\"rows\":[", f);
    long emitted = 0;
    for (long row = 0; row < len; row += 16) {
        const long span = (len - row) < 16 ? (len - row) : 16;
        if (emitted) fputc(',', f);
        fprintf(f, "{\"at\":%ld,\"hex\":\"", row);
        for (long i = 0; i < span; ++i) {
            const unsigned char byte = begin[row + i];
            fputc(hexDigits[(byte >> 4) & 0xF], f);
            fputc(hexDigits[byte & 0xF], f);
        }
        fputs("\",\"ascii\":\"", f);
        for (long i = 0; i < span; ++i) {
            const unsigned char byte = begin[row + i];
            if (byte >= 0x20 && byte < 0x7F && byte != '"' && byte != '\\') fputc(byte, f);
            else fprintf(f, "\\u%04x", static_cast<unsigned>(byte));
        }
        fputs("\"}", f);
        ++emitted;
    }
    fprintf(f, "],\"rows_emitted\":%ld", emitted);
}

// The classified qword array over the same window, stepped by 8 from `begin`. Only qwords that lie
// ENTIRELY inside the window are classified: a partial qword at the end would be half of one field
// and half of the next, and a label on it would be a label on nothing.
// `labelBase` is added to each step to produce the printed label, so a caller can express the offsets
// relative to whatever object it named.
static void emitObjectDumpQwords(FILE* f, const MidiCensusImage& image, const unsigned char* begin,
                                 long len, long labelBase, const char* labelMeans,
                                 long* classifiedOut, long counts[5]) {
    if (counts) {
        for (int i = 0; i < 5; ++i) counts[i] = 0;
    }
    fputs(",\"qword_label_means\":", f);
    jsonString(f, labelMeans);
    fputs(",\"qwords\":[", f);
    long classified = 0;
    for (long step = 0; step + 8 <= len; step += 8) {
        unsigned long long value = 0;
        memcpy(&value, begin + step, 8);
        if (classified) fputc(',', f);
        emitObjectDumpQword(f, image, static_cast<unsigned long long>(labelBase + step), value);
        ++classified;
        if (counts) {
            if (!value) ++counts[2];
            else if (value < 0x10000ULL) ++counts[3];
            else {
                char name[9] = {};
                unsigned long long rva = 0;
                const char* kind = objectDumpSectionClass(image, value, name, &rva);
                if (!kind) ++counts[4];
                else if (kind[0] == 'C') ++counts[0];
                else ++counts[1];
            }
        }
    }
    fprintf(f, "],\"qwords_classified\":%ld", classified);
    if (counts) {
        fprintf(f, ",\"class_counts\":{\"CODE\":%ld,\"DATA\":%ld,\"null\":%ld,\"small_int\":%ld,"
                   "\"outside_image\":%ld}", counts[0], counts[1], counts[2], counts[3], counts[4]);
    }
    if (classifiedOut) *classifiedOut = classified;
}

// Where an expected 16-bit value sits inside a window: every offset at which a little-endian uint16
// equals `wanted`. This turns "the field should be here" into a SEARCH whose result is data -- and it
// is robust to the one thing that is genuinely ambiguous about a part's child objects, namely whether
// the iterator hands back the object base or the `+0x40` sub-object. A known value therefore proves
// the edit landed AND locates the field, without anyone having to assume a base.
static int objectDumpFindU16(const unsigned char* begin, long len, unsigned wanted, long* offsets,
                             int capacity) {
    int found = 0;
    for (long i = 0; i + 2 <= len; ++i) {
        const unsigned value = static_cast<unsigned>(begin[i]) |
                               (static_cast<unsigned>(begin[i + 1]) << 8);
        if (value != wanted) continue;
        if (found < capacity) offsets[found] = i;
        ++found;
    }
    return found;
}

// The same for a 32-bit value, because the value field of a MIDI event is read through a conversion
// that returns an `int` (`slot 8` is `add rcx,0x28 ; call 0x1429d200 ; movzx eax,al`), so the stored
// width and the read width are not obviously the same and both are searched rather than assumed.
static int objectDumpFindU32(const unsigned char* begin, long len, unsigned wanted, long* offsets,
                             int capacity) {
    int found = 0;
    for (long i = 0; i + 4 <= len; ++i) {
        const unsigned value = static_cast<unsigned>(begin[i]) |
                               (static_cast<unsigned>(begin[i + 1]) << 8) |
                               (static_cast<unsigned>(begin[i + 2]) << 16) |
                               (static_cast<unsigned>(begin[i + 3]) << 24);
        if (value != wanted) continue;
        if (found < capacity) offsets[found] = i;
        ++found;
    }
    return found;
}
