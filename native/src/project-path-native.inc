#pragma once

#include <charconv>
#include <string>
#include <string_view>
#include <vector>

namespace project_path_native {

// Cubase 15.0.30, x64 image SHA-256 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763.
constexpr uintptr_t projectVtable = 0x61d8c80;
constexpr uintptr_t arrangementVtable = 0x60f1288;
constexpr uintptr_t stringVtable = 0x5ec8c78;
constexpr uintptr_t pathGetter = 0x45bd740;
constexpr uintptr_t stringCtor = 0x39cc120;
constexpr uintptr_t stringDtor = 0x39cc940;
constexpr uint32_t lengthMask = 0x3fffffff;
constexpr uint32_t wideStorage = 0x40000000;
constexpr size_t maxPathUnits = 32767;

template<size_t Size>
static bool matchBytes(uintptr_t image, uintptr_t rva, const unsigned char (&expected)[Size]) {
    unsigned char observed[Size]{};
    return nativeWindowContextRead(image + rva, observed, Size) && ! compat_pins::compare(observed, expected, Size);
}

static bool pointerAt(uintptr_t object, uintptr_t offset, uintptr_t& value) {
    return object && object <= UINTPTR_MAX - offset &&
           nativeWindowContextRead(object + offset, &value, sizeof(value));
}

static bool matchesPointer(uintptr_t object, uintptr_t offset, uintptr_t expected) {
    uintptr_t observed = 0;
    return pointerAt(object, offset, observed) && observed == expected;
}

static bool profile(uintptr_t image) {
    // MProject construction installs its primary and Broker-root tables, then stores the PArrangement.
    static constexpr const auto& projectTypes = ::compat_pins::tokens.k1109;
    static constexpr const auto& arrangementLink = ::compat_pins::tokens.k1110;
    static constexpr const auto& arrangementType = ::compat_pins::tokens.k1111;
    static constexpr const auto& projectLink = ::compat_pins::tokens.k1112;
    static constexpr const auto& arrangementFileGetter = ::compat_pins::tokens.k23;
    static constexpr const auto& filePathGetter = ::compat_pins::tokens.k1113;
    static constexpr const auto& stringConstructor = ::compat_pins::tokens.k1114;
    static constexpr const auto& stringDestructor = ::compat_pins::tokens.k1115;
    return image &&
           matchBytes(image, 0x31bec0f, projectTypes) &&
           matchBytes(image, 0x31bed54, arrangementLink) &&
           matchBytes(image, 0x28d3841, arrangementType) &&
           matchBytes(image, 0x28d3ab9, projectLink) &&
           matchBytes(image, 0x48f5c20, arrangementFileGetter) &&
           matchBytes(image, pathGetter, filePathGetter) &&
           matchBytes(image, stringCtor, stringConstructor) &&
           matchBytes(image, stringDtor, stringDestructor) &&
           matchesPointer(image + arrangementVtable, 0xe0, image + 0x48f5c20) &&
           matchesPointer(image + stringVtable, 0x08, image + 0x192e400) &&
           matchesPointer(image + stringVtable, 0x18, image + 0x192e480) &&
           matchesPointer(image + stringVtable, 0x30, image + 0x192e4d0) &&
           matchesPointer(image + stringVtable, 0x38, image + 0x192e540);
}

struct StringStorage {
    uintptr_t table = 0;
    uintptr_t data = 0;
    uint32_t flags = 0;
};

static bool readString(uintptr_t image, uintptr_t string, StringStorage& out) {
    constexpr size_t headerSize = 2 * sizeof(uintptr_t) + sizeof(uint32_t);
    return nativeWindowContextRead(string, &out, headerSize) && out.table == image + stringVtable &&
           (out.flags & lengthMask) <= maxPathUnits && (!(out.flags & lengthMask) || out.data);
}

static bool readableComponent(uintptr_t image, uintptr_t string) {
    StringStorage storage;
    if (!readString(image, string, storage)) return false;
    const size_t count = storage.flags & lengthMask;
    if (!count) return false;
    // Confirm the complete source including its terminator before using the typed decoder.
    if (storage.flags & wideStorage) {
        std::vector<wchar_t> value(count + 1);
        return nativeWindowContextRead(storage.data, value.data(), value.size() * sizeof(wchar_t)) &&
               !value.back() && std::wmemchr(value.data(), L'\0', count) == nullptr;
    }
    std::vector<char> value(count + 1);
    return nativeWindowContextRead(storage.data, value.data(), value.size()) &&
           !value.back() && memchr(value.data(), '\0', count) == nullptr;
}

static bool readFullPath(uintptr_t image, uintptr_t file, std::wstring& path) {
    uintptr_t table = 0;
    if (!pointerAt(file, 0, table) ||
        (table != image + 0x65a17b8 && table != image + 0x65a03d0) ||
        !matchesPointer(table, 0x170, image + pathGetter) || file > UINTPTR_MAX - 0xc8 ||
        !readableComponent(image, file + 0x18) || !readableComponent(image, file + 0xc8)) {
        return false;
    }

    // The same FFile path getter used by mixdown copies leaf and directory into a caller-owned
    // CmString. Cubase handles its narrow and wide source encodings. No document setter is called.
    alignas(8) unsigned char buffer[24]{};
    reinterpret_cast<void* (*)(void*)>(image + stringCtor)(buffer);
    const uintptr_t tableAddress = image + stringVtable;
    memcpy(buffer, &tableAddress, sizeof(tableAddress));
    bool copied = reinterpret_cast<bool (*)(const void*, void*)>(image + pathGetter)(
        reinterpret_cast<const void*>(file), buffer);
    StringStorage out;
    copied = copied && readString(image, reinterpret_cast<uintptr_t>(buffer), out) &&
             (out.flags & wideStorage) != 0 && (out.flags & lengthMask) > 0;
    if (copied) {
        const size_t count = out.flags & lengthMask;
        path.resize(count);
        copied = nativeWindowContextRead(out.data, path.data(), path.size() * sizeof(wchar_t));
    }
    reinterpret_cast<void (*)(void*)>(image + stringDtor)(buffer);
    return copied;
}

struct Observation {
    uintptr_t arrangement = 0;
    uintptr_t file = 0;
    std::wstring path;
};

static bool readDocument(uintptr_t image, uintptr_t project, Observation& result) {
    return matchesPointer(project, 0, image + projectVtable) &&
           pointerAt(project, 0x180, result.arrangement) &&
           matchesPointer(result.arrangement, 0, image + arrangementVtable) &&
           matchesPointer(result.arrangement, 0x108, project) &&
           pointerAt(result.arrangement, 0x30, result.file) &&
           (!result.file || readFullPath(image, result.file, result.path));
}

static bool driveAbsolute(std::wstring_view path) {
    if (path.size() < 4) return false;
    return ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
           path[1] == L':' && path[2] == L'\\';
}

static bool uncAbsolute(std::wstring_view path) {
    const auto serverEnd = path.find(L'\\');
    if (serverEnd == 0 || serverEnd == path.npos) return false;
    const auto shareEnd = path.find(L'\\', serverEnd + 1);
    return shareEnd != path.npos && shareEnd > serverEnd + 1 && shareEnd + 1 < path.size();
}

static bool isProjectPath(std::wstring_view path) {
    if (path.size() < 8 || path.find(L'\0') != path.npos) return false;
    const auto suffix = path.substr(path.size() - 4);
    if (suffix[0] != L'.' || (suffix[1] != L'c' && suffix[1] != L'C') ||
        (suffix[2] != L'p' && suffix[2] != L'P') || (suffix[3] != L'r' && suffix[3] != L'R')) {
        return false;
    }
    if (path.substr(0, 8) == L"\\\\?\\UNC\\") return uncAbsolute(path.substr(8));
    if (path.substr(0, 4) == L"\\\\?\\") return driveAbsolute(path.substr(4));
    if (path.substr(0, 4) == L"\\\\.\\") return false;
    if (path.substr(0, 2) == L"\\\\") return uncAbsolute(path.substr(2));
    return driveAbsolute(path);
}

static bool parse(std::string_view arg, uint32_t& pid, uintptr_t& root) {
    constexpr std::string_view pidKey = "expected_pid=";
    constexpr std::string_view rootKey = ":expected_root=";
    if (arg.substr(0, pidKey.size()) != pidKey) return false;
    const auto at = arg.find(rootKey, pidKey.size());
    if (at == arg.npos) return false;
    const auto process = arg.substr(pidKey.size(), at - pidKey.size());
    const auto project = arg.substr(at + rootKey.size());
    if (process.empty() || process.size() > 10 || project.empty() || project.size() > 16) return false;
    const auto parsedPid = std::from_chars(process.data(), process.data() + process.size(), pid, 10);
    return parsedPid.ec == std::errc{} && parsedPid.ptr == process.data() + process.size() && pid &&
           nativeActivationHex(project.data(), project.data() + project.size(), root);
}

static bool readActive(NativeProjectActivationRuntime& runtime, uintptr_t root,
                       project_activation_candidate::Snapshot& state) {
    state = runtime.snapshot();
    return state.available && !state.busy && !state.blocked && state.activeRoot == root &&
           runtime.brokerRoot() == root && runtime.brokerAvailable();
}

static void inspect(FILE* f, const char* arg) {
    uint32_t pid = 0;
    uintptr_t root = 0;
    if (!arg || !parse(arg, pid, root)) {
        controlError(f, "invalid_native_project_path_wire");
        return;
    }
    if (pid != GetCurrentProcessId() || bridgeThread != GetCurrentThreadId()) {
        controlError(f, "project_path_pid_or_thread_mismatch");
        return;
    }
    NativeProjectActivationRuntime runtime;
    if (!profile(runtime.image)) {
        controlError(f, "unsupported_native_project_path_profile");
        return;
    }
    project_activation_candidate::Snapshot before, after;
    Observation initial, observed;
    if (!readActive(runtime, root, before)) {
        controlError(f, "active_project_path_identity_mismatch");
        return;
    }
    if (!readDocument(runtime.image, before.activeObject, initial)) {
        controlError(f, "native_project_file_unreadable");
        return;
    }
    if (!readActive(runtime, root, after) || !nativeActivationSameRegistry(before, after) ||
        !readDocument(runtime.image, after.activeObject, observed) ||
        initial.arrangement != observed.arrangement || initial.file != observed.file ||
        initial.path != observed.path) {
        controlError(f, "project_file_changed_during_path_read");
        return;
    }

    std::string path;
    if (observed.file) {
        if (!isProjectPath(observed.path)) {
            controlError(f, "native_project_file_is_not_an_absolute_cpr");
            return;
        }
        const int length = static_cast<int>(observed.path.size());
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, observed.path.data(),
                                               length, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) {
            controlError(f, "native_project_path_unicode_invalid");
            return;
        }
        path.resize(static_cast<size_t>(bytes));
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, observed.path.data(), length,
                                path.data(), bytes, nullptr, nullptr) != bytes) {
            controlError(f, "native_project_path_unicode_invalid");
            return;
        }
    }
    fprintf(f, "\"ok\":true,\"project_root\":\"%llx\",\"path_state\":\"%s\","
               "\"native_path_verified\":true,\"path\":",
            static_cast<unsigned long long>(root), observed.file ? "saved" : "unsaved");
    automationKeyUtf8Json(f, observed.file ? path.c_str() : nullptr);
    fputc('}', f);
}

}
