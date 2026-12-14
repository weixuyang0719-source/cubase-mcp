#pragma once
// Deploy 26: deliver a file to a plug-in editor the way an Explorer drag does, from inside the process.
//
// What Explorer does: OLE's DoDragDrop follows the real mouse, finds the window under it, walks up to the
// nearest window registered with RegisterDragDrop, and calls that window's IDropTarget
// DragEnter -> DragOver... -> Drop with an IDataObject holding CF_HDROP. RegisterDragDrop (ole32) stores the
// target on the window as the property "OleDropTargetInterface" (string present in this machine's ole32.dll;
// the contract test checks, on this Windows build, that the property holds the registered pointer).
// Here the same three calls are made directly, on the window's own (UI, STA) thread, with no mouse input,
// no foreground or focus change and no cross-process message. WM_DROPFILES is NOT used: none of the five
// checked plug-ins imports DragAcceptFiles (all import RegisterDragDrop + DragQueryFileW).
//
// Header only, no host types: the contract test exercises it against a real RegisterDragDrop target.
#include "bridge-trivial-bytes.hpp"   // build 46a (R46)
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <new>
#include <string>
#include <string_view>
#include <vector>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace plugin_file_drop {

constexpr const wchar_t* targetProperty = L"OleDropTargetInterface";
constexpr unsigned long long maxFileBytes = 4ull << 30;  // a Kontakt .nkx can be large; only hashed, never read whole
// Deploy 28: offer what an Explorer drag offers (COPY|MOVE|LINK) with "Preferred DropEffect" = COPY. This side never
// acts on a MOVE result (nothing is deleted or renamed); the operation re-checks the source file after the gesture.
constexpr DWORD offeredEffect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;

// ---- wire -------------------------------------------------------------------------------------------------
struct DropWire {
    uint32_t pid = 0;
    uint64_t root = 0, track = 0, receipt = 0, window = 0;
    int x = -1, y = -1;
    std::string extension, sha256;
    std::wstring path;
    bool stateless = false;    // receipt=0 + ":state=none": no Instrument state receipt, restore unavailable
    bool alignCursor = false;  // ":align=cursor": the editor is moved (no activation, z-order kept) for the gesture
                               // so the point lies under the real cursor, then moved back
    bool onscreen = false;     // ":place=onscreen" (deploy 29): a parked editor goes back to its on-screen rect for the
                               // gesture only (no activation), then is parked again
    bool scan = false;         // ":scan=candidates" (deploy 29): x,y first, then the editor's candidate points; DragEnter
                               // at each until one accepts, Drop only there (one queued gesture instead of N round trips)
};
struct ObserveWire { uint32_t pid = 0; uint64_t root = 0, track = 0, receipt = 0; bool acceptUnchanged = false; };

inline bool take(std::string_view& text, std::string_view key, std::string_view& value) {
    if (text.size() <= key.size() || text.substr(0, key.size()) != key) return false;
    const size_t end = text.find(':', key.size());
    value = text.substr(key.size(), end == text.npos ? text.npos : end - key.size());
    text = end == text.npos ? std::string_view{} : text.substr(end + 1);
    return !value.empty();
}
inline bool hexNumber(std::string_view s, uint64_t& out, bool allowZero = false) {
    if (s.empty() || s.size() > 16 || (s.size() > 1 && s[0] == '0')) return false;
    out = 0;
    for (char c : s) {
        const int n = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (n < 0) return false;
        out = out * 16 + unsigned(n);
    }
    return allowZero || out != 0;
}
inline bool decNumber(std::string_view s, uint64_t& out, uint64_t max) {
    if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) return false;
    out = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const uint64_t next = out * 10 + unsigned(c - '0');
        if (next < out) return false;
        out = next;
    }
    return out <= max;
}
// UTF-16 code units, 4 lowercase hex digits each (same convention as instrument_preset_state paths).
inline bool utf16Hex(std::string_view s, std::wstring& out) {
    out.clear();
    if (s.empty() || s.size() % 4 || s.size() > 4 * 1024) return false;
    for (size_t i = 0; i < s.size(); i += 4) {
        unsigned v = 0;
        for (size_t k = 0; k < 4; ++k) {
            const char c = s[i + k];
            const int n = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (n < 0) return false;
            v = v * 16 + unsigned(n);
        }
        if (!v) return false;
        out.push_back(wchar_t(v));
    }
    return true;
}
// Local absolute drive path only: no UNC, no \\?\ prefix, no "." / ".." segments, no ':' after the drive.
inline bool localAbsolutePath(const std::wstring& p) {
    if (p.size() < 4 || p.size() > 1024 || !iswalpha(p[0]) || p[1] != L':' || (p[2] != L'\\' && p[2] != L'/')) return false;
    if (p.find(L':', 2) != p.npos || p.back() == L'\\' || p.back() == L'/') return false;
    size_t start = 3;
    while (start <= p.size()) {
        size_t end = p.find_first_of(L"\\/", start);
        if (end == p.npos) end = p.size();
        const std::wstring_view segment(p.data() + start, end - start);
        if (segment.empty() || segment == L"." || segment == L"..") return false;
        start = end + 1;
    }
    return true;
}
inline bool extensionMatches(const std::wstring& path, std::string_view extension) {
    if (extension.empty() || extension.size() > 15) return false;
    for (char c : extension) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot == path.npos || (slash != path.npos && dot < slash) || path.size() - dot - 1 != extension.size()) return false;
    for (size_t i = 0; i < extension.size(); ++i) {
        const wchar_t c = path[dot + 1 + i];
        if (c > 0x7f || char(towlower(c)) != extension[i]) return false;
    }
    return true;
}
inline bool sha256Text(std::string_view s) {
    if (s.size() != 64) return false;
    for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// drop_file_on_plugin_editor:expected_pid=P:expected_root=R:track_ref=T:receipt=N:window=H:x=X:y=Y:
//                            extension=E:path_hex=UTF16HEX:file_sha256=SHA   (closed order, nothing extra)
inline bool parseDrop(std::string_view text, DropWire& w) {
    w = DropWire{};
    std::string_view v;
    uint64_t n = 0;
    if (!take(text, "expected_pid=", v) || !decNumber(v, n, 0xffffffffull) || !n) return false;
    w.pid = uint32_t(n);
    if (!take(text, "expected_root=", v) || !hexNumber(v, w.root)) return false;
    if (!take(text, "track_ref=", v) || !hexNumber(v, w.track)) return false;
    if (!take(text, "receipt=", v) || !decNumber(v, w.receipt, ~0ull)) return false;
    if (!take(text, "window=", v) || !hexNumber(v, w.window)) return false;
    if (!take(text, "x=", v) || !decNumber(v, n, 16384)) return false;
    w.x = int(n);
    if (!take(text, "y=", v) || !decNumber(v, n, 16384)) return false;
    w.y = int(n);
    if (!take(text, "extension=", v)) return false;
    w.extension.assign(v);
    if (!take(text, "path_hex=", v) || !utf16Hex(v, w.path) || !localAbsolutePath(w.path)) return false;
    if (!take(text, "file_sha256=", v) || !sha256Text(v)) return false;
    w.sha256.assign(v);
    // Deploy 28 optional suffix, fixed order: [:state=none][:align=cursor]. receipt=0 <=> state=none.
    // Deploy 29 adds, still in fixed order: [:state=none][:align=cursor|:place=onscreen][:scan=candidates]
    std::string_view rest = text;
    auto option = [&](std::string_view word) {
        if (rest == word) { rest = {}; return true; }
        if (rest.size() > word.size() && rest.substr(0, word.size()) == word && rest[word.size()] == ':') { rest = rest.substr(word.size() + 1); return true; }
        return false;
    };
    w.stateless = option("state=none");
    w.alignCursor = option("align=cursor");
    if (!w.alignCursor) w.onscreen = option("place=onscreen");
    w.scan = option("scan=candidates");
    if (!rest.empty()) return false;
    if (w.stateless != (w.receipt == 0)) return false;
    return extensionMatches(w.path, w.extension);
}
// observe_plugin_file_drop:expected_pid=P:expected_root=R:track_ref=T:receipt=N[:accept_unchanged=1]
inline bool parseObserve(std::string_view text, ObserveWire& w) {
    w = ObserveWire{};
    std::string_view v;
    uint64_t n = 0;
    if (!take(text, "expected_pid=", v) || !decNumber(v, n, 0xffffffffull) || !n) return false;
    w.pid = uint32_t(n);
    if (!take(text, "expected_root=", v) || !hexNumber(v, w.root)) return false;
    if (!take(text, "track_ref=", v) || !hexNumber(v, w.track)) return false;
    // receipt=0: the stateless drop (state=none); accept_unchanged has no meaning there.
    if (!take(text, "receipt=", v) || !decNumber(v, w.receipt, ~0ull)) return false;
    if (text.empty()) return true;
    if (!w.receipt || !take(text, "accept_unchanged=", v) || v != "1" || !text.empty()) return false;
    w.acceptUnchanged = true;
    return true;
}

// ---- file identity (streamed; never loads the file into memory) --------------------------------------------
struct FileIdentity { bool ok = false; unsigned long long bytes = 0; std::string sha256; const char* error = nullptr; };
inline FileIdentity identify(const std::wstring& path) {
    FileIdentity id;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE))) {
        id.error = "existing_plain_local_file_required"; return id;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) { id.error = "drop_file_open_failed"; return id; }
    LARGE_INTEGER size{};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) || size.QuadPart <= 0 || (unsigned long long)size.QuadPart > maxFileBytes) {
        CloseHandle(file); id.error = "bounded_nonempty_disk_file_required"; return id;
    }
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
    bool good = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
                BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::vector<unsigned char> buffer(1 << 20);
    unsigned long long total = 0;
    while (good) {
        DWORD got = 0;
        if (!ReadFile(file, buffer.data(), DWORD(buffer.size()), &got, nullptr)) { good = false; break; }
        if (!got) break;
        total += got;
        good = BCryptHashData(hash, buffer.data(), got, 0) >= 0;
    }
    unsigned char digest[32]{};
    good = good && total == (unsigned long long)size.QuadPart && BCryptFinishHash(hash, digest, 32, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    if (!good) { id.error = "complete_drop_file_hash_failed"; return id; }
    static const char digits[] = "0123456789abcdef";
    for (unsigned char b : digest) { id.sha256.push_back(digits[b >> 4]); id.sha256.push_back(digits[b & 15]); }
    id.bytes = total; id.ok = true;
    return id;
}

// ---- CF_HDROP payload, exactly what Explorer's DROPFILES carries for one file -----------------------------
// Same layout as shlobj_core.h DROPFILES (not included here to keep the bridge's header set unchanged).
struct DropFilesHeader { DWORD pFiles; POINT pt; BOOL fNC; BOOL fWide; };
static_assert(sizeof(DropFilesHeader) == 20, "DROPFILES layout");
inline std::vector<unsigned char> hdropBytes(const std::wstring& path) {
    DropFilesHeader header{};
    header.pFiles = sizeof(DropFilesHeader);
    header.fWide = TRUE;
    std::vector<unsigned char> bytes(sizeof(DropFilesHeader) + (path.size() + 2) * sizeof(wchar_t), 0);
    memcpy(bytes.data(), bridgeTrivialBytes(&header), sizeof(header));
    memcpy(bytes.data() + sizeof(DropFilesHeader), path.c_str(), path.size() * sizeof(wchar_t));
    return bytes;  // path + L'\0' + L'\0' (zero-filled)
}

// ---- IDataObject with what an Explorer file drag carries (deploy 28) ------------------------------------------
// CF_HDROP, "Shell IDList Array" (CIDA: desktop parent + absolute item PIDL), "FileNameW", "FileName" (ANSI short
// path, omitted if not representable), "Preferred DropEffect" (DWORD COPY). TYMED_HGLOBAL only; every GetData hands
// out a fresh HGLOBAL. Which formats the target asked for (and any format it asked for that is not offered) is
// recorded so a refusal can be diagnosed.
inline std::vector<unsigned char> wideBytes(const std::wstring& s) {
    std::vector<unsigned char> b((s.size() + 1) * sizeof(wchar_t), 0);
    memcpy(b.data(), s.c_str(), s.size() * sizeof(wchar_t));
    return b;
}
inline std::vector<unsigned char> ansiShortPathBytes(const std::wstring& path) {
    wchar_t shortPath[1024]{};
    const DWORD n = GetShortPathNameW(path.c_str(), shortPath, 1024);
    const std::wstring source = n && n < 1024 ? std::wstring(shortPath) : path;
    BOOL lossy = FALSE;
    const int size = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, source.c_str(), -1, nullptr, 0, nullptr, &lossy);
    if (size <= 1 || lossy) return {};
    std::vector<unsigned char> b(size_t(size), 0);
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, source.c_str(), -1, reinterpret_cast<char*>(b.data()), size, nullptr, &lossy);
    return lossy ? std::vector<unsigned char>{} : b;
}
// PIDL from shell32's exported ILCreateFromPathW (looked up at run time: no shlobj in the bridge's header set).
inline std::vector<unsigned char> shellIdListBytes(const std::wstring& path) {
    using Create = void*(WINAPI*)(const wchar_t*);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    auto create = shell ? reinterpret_cast<Create>(GetProcAddress(shell, "ILCreateFromPathW")) : nullptr;
    void* pidl = create ? create(path.c_str()) : nullptr;
    if (!pidl) return {};
    size_t size = 0;  // walk SHITEMIDs (USHORT cb, ...) to the 2-byte terminator
    for (const unsigned char* at = static_cast<const unsigned char*>(pidl);;) {
        USHORT cb = 0; memcpy(&cb, at, 2);
        if (!cb) { size += 2; break; }
        size += cb; at += cb;
        if (size > 64 * 1024) { size = 0; break; }
    }
    std::vector<unsigned char> b;
    if (size) {
        const UINT header[3] = {1u, 12u, 14u};                 // cidl=1, offset parent, offset item
        b.resize(12 + 2 + size, 0);
        memcpy(b.data(), header, 12);                          // parent at 12 = empty PIDL (desktop): 2 zero bytes
        memcpy(b.data() + 14, pidl, size);
    }
    CoTaskMemFree(pidl);
    return b;
}
struct OfferedFormat { CLIPFORMAT format = 0; const char* name = ""; std::vector<unsigned char> bytes; unsigned gets = 0, queries = 0; };
class FileDataObject final : public IDataObject {
    class Formats final : public IEnumFORMATETC {
        LONG refs = 1; ULONG index = 0; FileDataObject* owner;
    public:
        Formats(FileDataObject* o, ULONG start) : index(start), owner(o) { owner->AddRef(); }
        ~Formats() { owner->Release(); }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
            if (!out) return E_POINTER;
            if (iid == IID_IUnknown || iid == IID_IEnumFORMATETC) { *out = static_cast<IEnumFORMATETC*>(this); AddRef(); return S_OK; }
            *out = nullptr; return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
        ULONG STDMETHODCALLTYPE Release() override { const LONG n = InterlockedDecrement(&refs); if (!n) delete this; return ULONG(n); }
        HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC* out, ULONG* fetched) override {
            if (!out || (count != 1 && !fetched)) return E_POINTER;
            ULONG done = 0;
            while (done < count && index < owner->offered.size()) out[done++] = FileDataObject::etc(owner->offered[index++].format);
            if (fetched) *fetched = done;
            return done == count ? S_OK : S_FALSE;
        }
        HRESULT STDMETHODCALLTYPE Skip(ULONG count) override { index += count; return index <= owner->offered.size() ? S_OK : S_FALSE; }
        HRESULT STDMETHODCALLTYPE Reset() override { index = 0; return S_OK; }
        HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override {
            if (!out) return E_POINTER;
            *out = new (std::nothrow) Formats(owner, index);
            return *out ? S_OK : E_OUTOFMEMORY;
        }
    };
    LONG refs = 1;
public:
    std::vector<OfferedFormat> offered;
    unsigned getDataCalls = 0, queryCalls = 0, enumCalls = 0, setDataCalls = 0, otherCalls = 0;
    CLIPFORMAT unofferedAsked[8]{}; unsigned unofferedCount = 0;
    explicit FileDataObject(const std::wstring& path, bool explorerFormats = true) {
        offered.push_back({CF_HDROP, "CF_HDROP", hdropBytes(path)});
        if (!explorerFormats) return;
        auto add = [&](const wchar_t* registered, const char* name, std::vector<unsigned char> bytes) {
            const UINT id = RegisterClipboardFormatW(registered);
            if (id && !bytes.empty()) offered.push_back({CLIPFORMAT(id), name, std::move(bytes)});
        };
        add(L"Shell IDList Array", "Shell IDList Array", shellIdListBytes(path));
        add(L"FileNameW", "FileNameW", wideBytes(path));
        add(L"FileName", "FileName", ansiShortPathBytes(path));
        const DWORD preferred = DROPEFFECT_COPY;
        std::vector<unsigned char> effect(sizeof(DWORD));
        memcpy(effect.data(), &preferred, sizeof(DWORD));
        add(L"Preferred DropEffect", "Preferred DropEffect", effect);
    }
    static FORMATETC etc(CLIPFORMAT f) { return FORMATETC{f, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
    static FORMATETC format() { return etc(CF_HDROP); }
    OfferedFormat* find(const FORMATETC* f) {
        if (!f) return nullptr;
        for (auto& o : offered) if (o.format == f->cfFormat) {
            if ((f->tymed & TYMED_HGLOBAL) && f->dwAspect == DVASPECT_CONTENT && !f->ptd) return &o;
            return nullptr;
        }
        bool known = false;
        for (unsigned i = 0; i < unofferedCount; ++i) known |= unofferedAsked[i] == f->cfFormat;
        if (!known && unofferedCount < 8) unofferedAsked[unofferedCount++] = f->cfFormat;
        return nullptr;
    }
    static bool matches(const FORMATETC* f) {
        return f && f->cfFormat == CF_HDROP && (f->tymed & TYMED_HGLOBAL) && f->dwAspect == DVASPECT_CONTENT && !f->ptd;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDataObject) { *out = static_cast<IDataObject*>(this); AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override { const LONG n = InterlockedDecrement(&refs); if (!n) delete this; return ULONG(n); }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* medium) override {
        ++getDataCalls;
        if (!medium) return E_POINTER;
        OfferedFormat* o = find(f);
        if (!o) return DV_E_FORMATETC;
        ++o->gets;
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, o->bytes.size());
        if (!memory) return E_OUTOFMEMORY;
        void* p = GlobalLock(memory);
        if (!p) { GlobalFree(memory); return E_OUTOFMEMORY; }
        memcpy(p, o->bytes.data(), o->bytes.size());
        GlobalUnlock(memory);
        medium->tymed = TYMED_HGLOBAL; medium->hGlobal = memory; medium->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { ++otherCalls; return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override {
        ++queryCalls;
        OfferedFormat* o = find(f);
        if (!o) return DV_E_FORMATETC;
        ++o->queries;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        ++otherCalls; if (out) out->ptd = nullptr; return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { ++setDataCalls; return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        ++enumCalls;
        if (!out) return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        *out = new (std::nothrow) Formats(this, 0);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { ++otherCalls; return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { ++otherCalls; return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { ++otherCalls; return OLE_E_ADVISENOTSUPPORTED; }
};
// Name of a clipboard format a target asked for (registered names, or CF_ number).
inline std::string formatName(CLIPFORMAT f) {
    wchar_t name[128]{};
    if (f >= 0xC000 && GetClipboardFormatNameW(f, name, 128) > 0) {
        std::string out;
        for (int i = 0; name[i] && i < 127; ++i) out.push_back(name[i] < 0x7f && name[i] >= 0x20 ? char(name[i]) : '?');
        return out;
    }
    return "CF_" + std::to_string(unsigned(f));
}

// ---- locating a registered target without calling into it ------------------------------------------------
inline int accessViolationOnly(unsigned long code) {
    return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
// Copies the object's vtable pointer and its first 7 entries (IUnknown 3 + IDropTarget 4). Memory reads only.
inline bool readVtable(const void* object, uintptr_t* vtable, uintptr_t* entries) {
    __try {
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(object);
        for (int i = 0; i < 7; ++i) entries[i] = reinterpret_cast<const uintptr_t*>(vt)[i];
        *vtable = vt;
        return true;
    } __except (accessViolationOnly(GetExceptionCode())) {
        return false;
    }
}
inline HMODULE moduleOf(uintptr_t address) {
    HMODULE holder = nullptr;
    if (!address || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        reinterpret_cast<LPCWSTR>(address), &holder)) return nullptr;
    return holder;
}
struct Target {
    HWND window = nullptr;
    IDropTarget* object = nullptr;
    uintptr_t vtable = 0;
    HMODULE module = nullptr;   // module holding the vtable AND all 7 entries; nullptr if they disagree
    bool readable = false;
};
inline Target targetOf(HWND window) {
    Target t;
    t.window = window;
    t.object = static_cast<IDropTarget*>(GetPropW(window, targetProperty));
    if (!t.object) return t;
    uintptr_t entries[7]{};
    t.readable = readVtable(t.object, &t.vtable, entries);
    if (!t.readable) return t;
    HMODULE m = moduleOf(t.vtable);
    for (uintptr_t e : entries) if (!m || moduleOf(e) != m) { m = nullptr; break; }
    t.module = m;
    return t;
}
inline bool sameTarget(const Target& a, const Target& b) {
    return a.window == b.window && a.object == b.object && a.vtable == b.vtable && a.module == b.module && a.readable && b.readable;
}

// OLE's own hit rule: deepest visible enabled child under the point, then up the parent chain to the first
// window carrying a registered target. `root` = top-level window, (x, y) = its client coordinates.
struct Hit { HWND deepest = nullptr; Target target; POINT screen{}; int depth = 0; bool inside = false; };
inline Hit hitTest(HWND root, int x, int y) {
    Hit h;
    RECT client{};
    if (!GetClientRect(root, &client) || x < 0 || y < 0 || x >= client.right || y >= client.bottom) return h;
    h.inside = true;
    POINT p{x, y};
    h.screen = p;
    ClientToScreen(root, &h.screen);
    HWND at = root;
    for (int depth = 0; depth < 32; ++depth) {
        HWND child = ChildWindowFromPointEx(at, p, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!child || child == at) break;
        MapWindowPoints(at, child, &p, 1);
        at = child;
        h.depth = depth + 1;
    }
    h.deepest = at;
    for (HWND w = at; w; w = (w == root ? nullptr : GetParent(w))) {
        if (GetPropW(w, targetProperty)) { h.target = targetOf(w); break; }
    }
    return h;
}

// Deploy 28 (drop option align=cursor): some frameworks (VSTGUI's Win32 drop target reads the mouse position
// itself) ignore the POINTL and hit-test GetCursorPos(). Moving the editor -- size, z-order and activation
// unchanged -- so the chosen client point lies under the real cursor makes both views agree. The cursor is never
// moved. The window is moved back right after the gesture (it may be visible there for the gesture's duration).
constexpr UINT alignFlags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
inline bool alignPointToCursor(HWND root, int x, int y, RECT& saved, POINT& cursor) {
    if (!GetCursorPos(&cursor) || !GetWindowRect(root, &saved)) return false;
    POINT origin{0, 0};
    if (!ClientToScreen(root, &origin)) return false;
    const int dx = cursor.x - (origin.x + x), dy = cursor.y - (origin.y + y);
    if (!dx && !dy) return true;
    return SetWindowPos(root, nullptr, saved.left + dx, saved.top + dy, 0, 0, alignFlags) != FALSE;
}
inline bool restoreWindowPosition(HWND root, const RECT& saved) {
    return SetWindowPos(root, nullptr, saved.left, saved.top, 0, 0, alignFlags) != FALSE;
}

// ---- the gesture: DragEnter -> DragOver -> Drop, each AV-guarded, stopping at the first refusal -----------
struct PointAttempt {
    POINT client{}; POINT screen{}; HWND targetWindow = nullptr;
    HRESULT enterResult = E_FAIL, overResult = E_FAIL; DWORD enterEffect = 0, overEffect = 0;
    bool overCalled = false, accepted = false;
};
struct Gesture {
    std::vector<PointAttempt> attempts;   // deploy 29: one entry per point tried (scan); the accepted one is last
    bool enterCalled = false, overCalled = false, dropCalled = false, leaveCalled = false, faulted = false;
    HRESULT enterResult = E_FAIL, overResult = E_FAIL, dropResult = E_FAIL;
    DWORD enterEffect = 0, overEffect = 0, dropEffect = 0;
    DWORD offered = 0;
    const char* stage = "not_started";
    bool accepted() const { return dropCalled && !faulted && SUCCEEDED(dropResult); }
    bool anyCall() const { return enterCalled || overCalled || dropCalled || leaveCalled; }
};
inline HRESULT guardedEnter(IDropTarget* t, IDataObject* d, POINTL p, DWORD* e, bool* faulted) {
    __try { return t->DragEnter(d, MK_LBUTTON, p, e); }
    __except (accessViolationOnly(GetExceptionCode())) { *faulted = true; return E_UNEXPECTED; }
}
inline HRESULT guardedOver(IDropTarget* t, POINTL p, DWORD* e, bool* faulted) {
    __try { return t->DragOver(MK_LBUTTON, p, e); }
    __except (accessViolationOnly(GetExceptionCode())) { *faulted = true; return E_UNEXPECTED; }
}
inline HRESULT guardedLeave(IDropTarget* t, bool* faulted) {
    __try { return t->DragLeave(); }
    __except (accessViolationOnly(GetExceptionCode())) { *faulted = true; return E_UNEXPECTED; }
}
inline HRESULT guardedDrop(IDropTarget* t, IDataObject* d, POINTL p, DWORD* e, bool* faulted) {
    // Key state at Drop = buttons released, as when the user lets go of the mouse.
    __try { return t->Drop(d, 0, p, e); }
    __except (accessViolationOnly(GetExceptionCode())) { *faulted = true; return E_UNEXPECTED; }
}
inline Gesture deliver(IDropTarget* target, IDataObject* data, POINT screen) {
    Gesture g;
    const POINTL p{screen.x, screen.y};
    DWORD effect = offeredEffect;
    g.offered = offeredEffect;
    g.enterCalled = true; g.stage = "DragEnter";
    g.enterResult = guardedEnter(target, data, p, &effect, &g.faulted);
    g.enterEffect = effect;
    if (g.faulted) return g;
    if (FAILED(g.enterResult) || !(effect & offeredEffect)) {
        g.stage = "refused_at_DragEnter"; g.leaveCalled = true; guardedLeave(target, &g.faulted); return g;
    }
    // Two DragOver calls at the same point, as a real drag sends several before the button is released.
    for (int i = 0; i < 2; ++i) {
        effect = offeredEffect;
        g.overCalled = true; g.stage = "DragOver";
        g.overResult = guardedOver(target, p, &effect, &g.faulted);
        g.overEffect = effect;
        if (g.faulted) return g;
        if (FAILED(g.overResult) || !(effect & offeredEffect)) break;
    }
    if (FAILED(g.overResult) || !(effect & offeredEffect)) {
        g.stage = "refused_at_DragOver"; g.leaveCalled = true; guardedLeave(target, &g.faulted); return g;
    }
    effect = offeredEffect;
    g.dropCalled = true; g.stage = "Drop";
    g.dropResult = guardedDrop(target, data, p, &effect, &g.faulted);
    g.dropEffect = effect;
    g.stage = g.faulted ? "Drop_faulted" : "Drop_returned";
    return g;
}

// Deploy 29: several points, one gesture. DragEnter (+2 DragOver) at each point until the target accepts; refused
// points get DragLeave. Drop only at the first accepting point. `g` is written as the gesture goes, so a reader on
// the same thread (a mailbox request answered from inside a plug-in modal loop opened by Drop) sees the live stage.
// Number of gestures currently inside a plug-in's drop target (nested requests see > 0 during a plug-in modal loop).
inline LONG& gestureDepth() { static LONG depth = 0; return depth; }
struct ScanPoint { IDropTarget* target = nullptr; HWND targetWindow = nullptr; POINT client{}; POINT screen{}; };
inline void deliverScan(const std::vector<ScanPoint>& points, IDataObject* data, Gesture& g) {
    g.offered = offeredEffect;
    for (const auto& sp : points) {
        if (g.attempts.size() >= 12) break;
        PointAttempt a; a.client = sp.client; a.screen = sp.screen; a.targetWindow = sp.targetWindow;
        const POINTL p{sp.screen.x, sp.screen.y};
        DWORD effect = offeredEffect;
        g.enterCalled = true; g.stage = "DragEnter";
        g.attempts.push_back(a);
        auto& cur = g.attempts.back();
        cur.enterResult = guardedEnter(sp.target, data, p, &effect, &g.faulted);
        cur.enterEffect = effect; g.enterResult = cur.enterResult; g.enterEffect = effect;
        if (g.faulted) { g.stage = "DragEnter_faulted"; return; }
        bool ok = SUCCEEDED(cur.enterResult) && (effect & offeredEffect);
        for (int i = 0; ok && i < 2; ++i) {
            effect = offeredEffect;
            g.overCalled = true; cur.overCalled = true; g.stage = "DragOver";
            cur.overResult = guardedOver(sp.target, p, &effect, &g.faulted);
            cur.overEffect = effect; g.overResult = cur.overResult; g.overEffect = effect;
            if (g.faulted) { g.stage = "DragOver_faulted"; return; }
            ok = SUCCEEDED(cur.overResult) && (effect & offeredEffect);
        }
        if (!ok) {
            g.leaveCalled = true; g.stage = "DragLeave";
            guardedLeave(sp.target, &g.faulted);
            if (g.faulted) { g.stage = "DragLeave_faulted"; return; }
            continue;
        }
        cur.accepted = true;
        effect = offeredEffect;
        g.dropCalled = true; g.stage = "Drop_running";
        g.dropResult = guardedDrop(sp.target, data, p, &effect, &g.faulted);
        g.dropEffect = effect;
        g.stage = g.faulted ? "Drop_faulted" : "Drop_returned";
        return;
    }
    g.stage = g.attempts.empty() ? "no_point" : "refused_at_every_point";
}

// ---- census (this process only; memory/Win32 reads, never a call into a target) -----------------------
inline bool ownVisibleTopLevel(HWND h) {
    DWORD pid = 0;
    return h && IsWindow(h) && GetWindowThreadProcessId(h, &pid) && pid == GetCurrentProcessId() &&
           GetAncestor(h, GA_ROOT) == h && IsWindowVisible(h);
}

// ---- census ----------------------------------------------------------------------------------------------
struct Census { HWND roots[64]; int rootCount = 0; bool truncated = false; HWND only = nullptr; };
inline BOOL CALLBACK collectRoot(HWND h, LPARAM l) {
    auto* c = reinterpret_cast<Census*>(l);
    if (!ownVisibleTopLevel(h) || (c->only && h != c->only)) return TRUE;
    if (c->rootCount < 64) c->roots[c->rootCount++] = h; else c->truncated = true;
    return TRUE;
}
struct Targets { std::vector<Target> list; bool truncated = false; };
inline BOOL CALLBACK collectTarget(HWND h, LPARAM l) {
    auto* t = reinterpret_cast<Targets*>(l);
    if (GetPropW(h, targetProperty)) { if (t->list.size() < 128) t->list.push_back(targetOf(h)); else t->truncated = true; }
    return TRUE;
}
inline Targets targetsUnder(HWND root) {
    Targets t;
    collectTarget(root, LPARAM(&t));
    EnumChildWindows(root, collectTarget, LPARAM(&t));
    return t;
}
inline int disabledVisibleRoots() {
    Census c;
    EnumWindows(collectRoot, LPARAM(&c));
    int n = 0;
    for (int i = 0; i < c.rootCount; ++i) if (!IsWindowEnabled(c.roots[i])) ++n;
    return n;
}
// Roots (visible top-level windows of this process) that contain a drop target whose code lives in `module`.
inline int rootsWithModule(HMODULE code, HWND* first) {
    Census c;
    EnumWindows(collectRoot, LPARAM(&c));
    int n = 0;
    for (int i = 0; i < c.rootCount; ++i) {
        for (auto& t : targetsUnder(c.roots[i]).list) {
            if (t.module == code) { if (!n && first) *first = c.roots[i]; ++n; break; }
        }
    }
    return n;
}


// Visible top-level windows of this process that were NOT visible in `before` (new or newly shown).
inline std::vector<HWND> newlyVisible(const std::vector<HWND>& before) {
    Census c;
    EnumWindows(collectRoot, LPARAM(&c));
    std::vector<HWND> out;
    for (int i = 0; i < c.rootCount; ++i) {
        bool seen = false;
        for (HWND b : before) seen |= b == c.roots[i];
        if (!seen) out.push_back(c.roots[i]);
    }
    return out;
}
inline std::vector<HWND> visibleRoots() {
    Census c;
    EnumWindows(collectRoot, LPARAM(&c));
    return std::vector<HWND>(c.roots, c.roots + c.rootCount);
}

// ---- plug-in owned windows (deploy 29) ----------------------------------------------------------------------
// Visible top-level windows of this process that are NEW since `baseline` or OWNED (owner chain, 8 levels) by
// `editor`. Texts: window title + up to 16 non-empty child window texts (GetWindowTextW on this process's own
// windows, UI thread). Frameworks that draw their own controls (Qt, JUCE) expose no child texts: text_complete=false.
struct PluginWindow {
    HWND window = nullptr, owner = nullptr; std::wstring cls, title; std::vector<std::wstring> texts;
    std::vector<std::wstring> childClasses; bool enabled = true, ownerEnabled = true, ownedByEditor = false, isNew = false;
    RECT rect{};
};
inline bool ownedBy(HWND w, HWND editor) {
    if (!editor) return false;
    HWND o = GetWindow(w, GW_OWNER);
    for (int i = 0; o && i < 8; ++i, o = GetWindow(o, GW_OWNER)) if (o == editor) return true;
    return false;
}
struct ChildTexts { std::vector<std::wstring>* texts; std::vector<std::wstring>* classes; };
inline BOOL CALLBACK collectChildText(HWND h, LPARAM l) {
    auto* c = reinterpret_cast<ChildTexts*>(l);
    wchar_t buffer[256]{};
    if (c->classes->size() < 16) { GetClassNameW(h, buffer, 256); c->classes->push_back(buffer); }
    buffer[0] = 0;
    if (IsWindowVisible(h) && GetWindowTextW(h, buffer, 256) > 0 && c->texts->size() < 16) c->texts->push_back(buffer);
    return TRUE;
}
inline PluginWindow describeWindow(HWND h, HWND editor, bool isNew) {
    PluginWindow w; w.window = h; w.owner = GetWindow(h, GW_OWNER); w.isNew = isNew;
    wchar_t buffer[512]{};
    GetClassNameW(h, buffer, 512); w.cls = buffer; buffer[0] = 0;
    GetWindowTextW(h, buffer, 512); w.title = buffer;
    w.enabled = IsWindowEnabled(h) != FALSE;
    w.ownerEnabled = !w.owner || IsWindowEnabled(w.owner);
    w.ownedByEditor = ownedBy(h, editor);
    GetWindowRect(h, &w.rect);
    ChildTexts c{&w.texts, &w.childClasses};
    EnumChildWindows(h, collectChildText, LPARAM(&c));
    return w;
}
inline std::vector<PluginWindow> pluginWindows(const std::vector<HWND>& baseline, HWND editor) {
    std::vector<PluginWindow> out;
    for (HWND h : visibleRoots()) {
        bool seen = false;
        for (HWND b : baseline) seen |= b == h;
        const bool owned = ownedBy(h, editor);
        if ((!seen || owned) && h != editor && out.size() < 16) out.push_back(describeWindow(h, editor, !seen));
    }
    return out;
}

// ---- dismissing a plug-in dialog (deploy 29) -----------------------------------------------------------------
// Only "go away / ignore" semantics: Escape key, WM_CLOSE, IDCANCEL (dialog class only), or a click on a child
// control whose own text is an Ignore/Cancel/Close-type label. Never Enter (the default button is unknown).
// Messages are POSTED to this process's own windows on the UI thread; the plug-in's modal loop dispatches them.
enum class DismissMethod { None, Escape, Close, CancelCommand, Click };
inline DismissMethod parseDismissMethod(std::string_view s) {
    return s == "escape" ? DismissMethod::Escape : s == "close" ? DismissMethod::Close : s == "cancel_command" ? DismissMethod::CancelCommand :
           s == "click" ? DismissMethod::Click : DismissMethod::None;
}
inline bool safeDismissLabel(const std::wstring& label) {
    std::wstring l;
    for (wchar_t c : label) if (c != L'&') l.push_back(wchar_t(towlower(c)));
    while (!l.empty() && iswspace(l.back())) l.pop_back();
    static const wchar_t* const safe[] = {L"ignore", L"ignore this time", L"ignore all", L"cancel", L"close", L"skip", L"skip all",
                                          L"dismiss", L"not now", L"later", L"remind me later", L"continue without"};
    for (auto* s : safe) if (l == s) return true;
    return false;
}
struct DismissResult { bool posted = false; HWND receiver = nullptr; std::wstring label; const char* error = nullptr; };
inline DismissResult dismiss(HWND dialog, DismissMethod m, int x, int y) {
    DismissResult r;
    auto post = [&](HWND h, UINT msg, WPARAM w, LPARAM l) { r.posted = PostMessageW(h, msg, w, l) != FALSE && (r.receiver = h, true); return r.posted; };
    switch (m) {
    case DismissMethod::Escape: {
        HWND focus = GetFocus();   // UI thread = the dialog's thread: its focus window
        HWND to = focus && (focus == dialog || IsChild(dialog, focus)) ? focus : dialog;
        const LPARAM down = 1 | (LPARAM(0x01) << 16), up = down | (LPARAM(1) << 30) | (LPARAM(1) << 31);
        if (post(to, WM_KEYDOWN, VK_ESCAPE, down)) post(to, WM_KEYUP, VK_ESCAPE, up);
        if (!r.posted) r.error = "post_failed";
        return r;
    }
    case DismissMethod::Close: if (!post(dialog, WM_CLOSE, 0, 0)) r.error = "post_failed"; return r;
    case DismissMethod::CancelCommand: {
        wchar_t cls[64]{}; GetClassNameW(dialog, cls, 64);
        if (wcscmp(cls, L"#32770")) { r.error = "cancel_command_only_for_dialog_class_32770"; return r; }
        if (!post(dialog, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0)) r.error = "post_failed";
        return r;
    }
    case DismissMethod::Click: {
        RECT c{}; GetClientRect(dialog, &c);
        if (x < 0 || y < 0 || x >= c.right || y >= c.bottom) { r.error = "point_outside_dialog_client_area"; return r; }
        POINT p{x, y}; HWND at = dialog;
        for (int d = 0; d < 16; ++d) {
            HWND child = ChildWindowFromPointEx(at, p, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
            if (!child || child == at) break;
            MapWindowPoints(at, child, &p, 1); at = child;
        }
        wchar_t label[128]{}; GetWindowTextW(at, label, 128); r.label = label;
        if (at == dialog || !safeDismissLabel(r.label)) { r.error = "control_under_point_has_no_ignore_cancel_close_label"; return r; }
        const LPARAM where = MAKELPARAM(p.x, p.y);
        post(at, WM_MOUSEMOVE, 0, where);
        post(at, WM_MOUSEMOVE, 0, where);
        post(at, WM_LBUTTONDOWN, MK_LBUTTON, where);
        post(at, WM_LBUTTONUP, 0, where);
        if (!r.posted) r.error = "post_failed";
        return r;
    }
    default: r.error = "unknown_dismiss_method"; return r;
    }
}

// Drop point without vision: the largest registered target of `code` inside `root` (its rect clipped to the
// root's client area), centre first, then a 3x3 grid at 25/50/75 %. Only points whose OLE-style hit test
// resolves to a target of `code` are returned. Coordinates: root client.
struct Candidates { RECT rect{}; HWND targetWindow = nullptr; std::vector<POINT> points; };
inline Candidates candidatePoints(HWND root, HMODULE code) {
    Candidates out;
    RECT client{};
    if (!code || !GetClientRect(root, &client)) return out;
    long best = -1;
    for (auto& t : targetsUnder(root).list) {
        if (t.module != code || !IsWindowVisible(t.window)) continue;
        RECT r{};
        GetWindowRect(t.window, &r);
        POINT a{r.left, r.top}, b{r.right, r.bottom};
        ScreenToClient(root, &a); ScreenToClient(root, &b);
        RECT c{a.x, a.y, b.x, b.y}, clipped{};
        if (!IntersectRect(&clipped, &c, &client)) continue;
        const long area = (clipped.right - clipped.left) * (clipped.bottom - clipped.top);
        if (area > best) { best = area; out.rect = clipped; out.targetWindow = t.window; }
    }
    if (best <= 0) return out;
    const long w = out.rect.right - out.rect.left, h = out.rect.bottom - out.rect.top;
    const int fractions[] = {50, 25, 75};
    std::vector<POINT> raw{{out.rect.left + w / 2, out.rect.top + h / 2}};
    for (int fy : fractions) for (int fx : fractions) {
        POINT p{out.rect.left + w * fx / 100, out.rect.top + h * fy / 100};
        if (p.x != raw[0].x || p.y != raw[0].y) raw.push_back(p);
    }
    for (auto p : raw) {
        const Hit hit = hitTest(root, int(p.x), int(p.y));
        if (hit.inside && hit.target.object && hit.target.module == code) out.points.push_back(p);
    }
    return out;
}

}  // namespace plugin_file_drop
