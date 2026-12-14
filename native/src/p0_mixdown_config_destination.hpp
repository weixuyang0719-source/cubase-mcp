#pragma once

#include "p0_mixdown_config_native.hpp"
#include "p0_mixdown_config_destination_profiles.hpp"

namespace p0_mixdown_destination {
using p0_mixdown_config::WaveConfig;
using p0_mixdown_config::pointerMatches;

static bool destinationPath(const WaveConfig& configuration, std::wstring& path) {
    if (!p0_mixdown_config::validPath(configuration)) return false;   // build 45: depth is not a path property (64f)
    const auto& stem = configuration.fileStem;
    if (stem.back() == L'.' || stem.back() == L' ' || std::any_of(stem.begin(), stem.end(), [](wchar_t c) { return c < 32; })) {
        return false;
    }
    path = configuration.directory;
    if (path.back() != L'\\') path += L'\\';
    path += stem;
    path += L".wav";
    return true;
}

static bool profile(const unsigned char* image) {
    if (!image || !p0_mixdown_config::profile(image)) return false;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (const auto& pin : destinationPins) {
        const auto data = image + pin.rva;
        const auto size = compat_pins::length(pin.hex);
        if (!readableNative(data, size)) return false;
        if (!size || compat_pins::compare(data, pin.hex, size)) return false;
    }
    for (const auto& pin : destinationSlots) {
        if (!pointerMatches((void*)(image + pin.table), pin.index * sizeof(void*), image + pin.target)) return false;
    }
    return true;
}

static bool fileRole(const unsigned char* image, void* file) {
    return pointerMatches(file, 0, image + 0x65a17b8)
        && pointerMatches(file, 0x10, image + 0x65a1960)
        && pointerMatches(file, 0x30, image + 0x65a0308);
}

static bool literalFilePath(const std::wstring& path) {
    if (path.empty() || path.size() > 32767 || path.find(L'\0') != path.npos) return false;
    const auto slash = path.find_last_of(L'\\');
    if (slash == path.npos || slash + 1 == path.size()) return false;
    const auto leaf = path.substr(slash + 1);
    if (leaf == L"." || leaf == L".." || leaf.back() == L' ' || leaf.back() == L'.'
            || leaf.find_first_of(L"/:*?\"<>|") != leaf.npos
            || std::any_of(leaf.begin(), leaf.end(), [](wchar_t c) { return c < 32; })) return false;
    const bool drive = path.size() >= 3 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))
        && path[1] == L':' && path[2] == L'\\';
    if (drive) return true;
    if (path.size() < 6 || path[0] != L'\\' || path[1] != L'\\' || path[2] == L'.' || path[2] == L'?') return false;
    const auto serverEnd = path.find(L'\\', 2);
    return serverEnd != path.npos && serverEnd > 2 && slash > serverEnd + 1;
}

static bool platformPathRole(const unsigned char* image) {
    void* source = nullptr;
    return nativePointerAt((void*)(image + 0x760f5c8), 0, &source)
        && pointerMatches(source, 0, image + 0x65a0fe0);
}

static bool registryRole(const unsigned char* image) {
    return pointerMatches((void*)(image + 0x77bb4b0), 0, image + 0x65a0708);
}

static bool readWideString(const unsigned char* image, void* native, std::wstring& value, size_t limit) {
    if (!pointerMatches(native, 0, image + 0x5ec8c78)) return false;
    using Wide = const wchar_t*(*)(void*);
    auto* text = ((Wide)(image + 0x192e480))(native);
    value.clear();
    for (size_t i = 0; text && i < limit && readableNative(text + i, sizeof(wchar_t)); ++i) {
        if (!text[i]) return true;
        value.push_back(text[i]);
    }
    return false;
}

static bool readExtension(const unsigned char* image, void* type, std::wstring& extension) {
    if (!pointerMatches(type, 0, image + 0x65a0308)) return false;
    using Extension = void*(*)(void*);
    auto str = ((Extension)(image + 0x45bb860))(type);
    return str == (unsigned char*)type + 0x18 && readWideString(image, str, extension, 32);
}

static bool readPath(const unsigned char* image, void* file, std::wstring& path) {
    if (!fileRole(image, file)) return false;
    using Create = void*(*)(void*);
    using FullPath = bool(*)(void*, void*);
    p0_mixdown_config::TempString buffer{image};
    if (((Create)(image + 0x39cc120))(buffer.bytes) != buffer.bytes) return false;
    buffer.owned = true;
    const auto stringTable = image + 0x5ec8c78;
    memcpy(buffer.bytes, &stringTable, sizeof(stringTable));
    return ((FullPath)(image + 0x45bd740))(file, buffer.bytes) && readWideString(image, buffer.bytes, path, 32768);
}

struct ReleaseFile { void operator()(BridgeUnknown* file) const { file->release(); } };
using FileRef = std::unique_ptr<BridgeUnknown, ReleaseFile>;

struct Destination {
    FileRef file;
    std::wstring fullPath;
};

// Reusable file seed. It round-trips the complete path and leaves the file
// untouched. The result owns one native reference and has no encoder policy.
static Destination prepareLiteralFile(const unsigned char* image, const std::wstring& requested, const char*& error) {
    if (!literalFilePath(requested)) { error = "literal_native_file_path_is_invalid"; return {}; }
    if (!profile(image)) { error = "unsupported_native_mixdown_destination_profile"; return {}; }
    if (!platformPathRole(image)) { error = "verified_native_platform_path_service_required"; return {}; }

    using Allocate = void*(*)(size_t);
    using Create = BridgeUnknown*(*)(void*, const wchar_t*, int);
    auto storage = ((Allocate)(image + 0x4ccb324))(0xe8);
    if (!storage) { error = "detached_native_FFile_allocation_failed"; return {}; }
    auto file = ((Create)(image + 0x45ca920))(storage, requested.c_str(), 0);
    if (file != storage || !fileRole(image, file)) { error = "detached_native_FFile_role_mismatch"; return {}; }
    Destination out;
    out.file.reset(file);

    uint16_t kind = 1;
    auto pointer = (const unsigned char*)file + 0xc2;
    if (!readableNative(pointer, sizeof(kind))) { error = "native_FFile_kind_unreadable"; return {}; }
    memcpy(&kind, pointer, sizeof(kind));
    if (kind || !readPath(image, file, out.fullPath) || out.fullPath != requested) {
        error = "native_FFile_literal_destination_readback_mismatch";
        return {};
    }
    error = nullptr;
    return out;
}

static Destination prepareWaveDestination(const unsigned char* image, const WaveConfig& configuration, const char*& error) {
    std::wstring requested;
    if (!destinationPath(configuration, requested)) {
        error = "literal_WAV_destination_path_is_invalid";
        return {};
    }
    if (!profile(image)) { error = "unsupported_native_mixdown_destination_profile"; return {}; }
    if (!registryRole(image)) { error = "initialized_native_file_type_registry_required"; return {}; }
    if (!platformPathRole(image)) { error = "verified_native_platform_path_service_required"; return {}; }

    using Resolve = void*(*)(const wchar_t*);
    auto waveType = ((Resolve)(image + 0x45bc030))(L"wav");
    std::wstring extension;
    if (!readExtension(image, waveType, extension) || _wcsicmp(extension.c_str(), L"wav")) {
        error = "registered_native_WAV_file_type_required";
        return {};
    }
    auto out = prepareLiteralFile(image, requested, error);
    if (!out.file) return {};

    using CopyType = void(*)(void*, void*);
    ((CopyType)(image + 0x45bcf60))(out.file.get(), waveType);
    auto fileType = (unsigned char*)out.file.get() + 0x30;
    if (!readPath(image, out.file.get(), out.fullPath) || out.fullPath != requested
            || !readExtension(image, fileType, extension) || _wcsicmp(extension.c_str(), L"wav")) {
        error = "native_FFile_destination_or_type_readback_mismatch";
        return {};
    }
    error = nullptr;
    return out;
}
}
