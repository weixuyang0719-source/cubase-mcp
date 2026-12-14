#pragma once
#include <array>
#include <memory>
#include "riff_pcm_preflight.hpp"

namespace p0_headless_wav_import {

static bool equalPath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    explicit operator bool() const { return value != INVALID_HANDLE_VALUE; }
    void close() { if (*this) CloseHandle(value); value = INVALID_HANDLE_VALUE; }
};

static bool normalizedLocal(HANDLE h, std::wstring& out) {
    std::array<wchar_t, 4096> native{};
    const auto n = GetFinalPathNameByHandleW(h, native.data(), (DWORD)native.size(), FILE_NAME_NORMALIZED);
    if (n <= 7 || n >= native.size() || wcsncmp(native.data(), L"\\\\?\\", 4)) return false;
    out.assign(native.data() + 4, n - 4);
    return project_path_native::driveAbsolute(out) && GetDriveTypeW(out.substr(0, 3).c_str()) == DRIVE_FIXED;
}

static bool fileIdentity(HANDLE h, BY_HANDLE_FILE_INFORMATION& info) {
    return GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
}

static bool sameFile(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
        a.nFileIndexLow == b.nFileIndexLow && a.nFileIndexHigh == b.nFileIndexHigh &&
        a.nFileSizeHigh == b.nFileSizeHigh && a.nFileSizeLow == b.nFileSizeLow &&
        CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) == 0;
}

struct Input {
    Handle file;
    BY_HANDLE_FILE_INFORMATION identity{};
    neon_riff::Wave wave{};
    std::wstring path;
    uint64_t bytes() const { return (uint64_t(identity.nFileSizeHigh) << 32) | identity.nFileSizeLow; }
    bool readAt(uint64_t at, void* dst, size_t length) const {
        LARGE_INTEGER offset{};
        offset.QuadPart = (LONGLONG)at;
        DWORD actual = 0;
        return length <= MAXDWORD && SetFilePointerEx(file.value, offset, nullptr, FILE_BEGIN) &&
            ReadFile(file.value, dst, (DWORD)length, &actual, nullptr) && actual == length;
    }
    bool stable() const {
        BY_HANDLE_FILE_INFORMATION fresh{};
        return fileIdentity(file.value, fresh) && sameFile(identity, fresh);
    }
    bool open(const std::wstring& filename) {
        if (!project_path_native::driveAbsolute(filename) ||
            GetDriveTypeW(filename.substr(0, 3).c_str()) != DRIVE_FIXED) return false;
        file.value = CreateFileW(filename.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        return file && fileIdentity(file.value, identity) && normalizedLocal(file.value, path) &&
            equalPath(path, filename) && neon_riff::read_pcm(bytes(),
                [&](uint64_t at, void* dst, size_t n) { return readAt(at, dst, n); }, wave) && stable();
    }
};

static bool sameBytes(const Input& a, const Input& b) {
    if (a.bytes() != b.bytes()) return false;
    std::array<unsigned char, 65536> left{}, right{};
    for (uint64_t at = 0; at < a.bytes();) {
        const auto n = (size_t)(std::min<uint64_t>)(a.bytes() - at, left.size());
        if (!a.readAt(at, left.data(), n) || !b.readAt(at, right.data(), n) ||
             compat_pins::compare(left.data(), right.data(), n)) return false;
        at += n;
    }
    return a.stable() && b.stable();
}

// This copies only to an independently resolved existing project Audio folder.
// It cannot overwrite, convert, delete any pre-existing file, or stand in for Undo.
static std::unique_ptr<Input> copyAudio(const Input& source, std::wstring folder,
        uint64_t id, bool& created, std::wstring& createdPath, const char*& error) {
    created = false;
    createdPath.clear();
    error = nullptr;
    if (folder.size() > 2 && folder.back() == L'\\') folder.pop_back();
    Handle directory;
    if (!project_path_native::driveAbsolute(folder) ||
        GetDriveTypeW(folder.substr(0, 3).c_str()) != DRIVE_FIXED) {
        error = "qualified_existing_project_Audio_folder_required"; return {};
    }
    directory.value = CreateFileW(folder.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    FILE_ATTRIBUTE_TAG_INFO attrs{};
    std::wstring actual;
    if (!directory || !GetFileInformationByHandleEx(directory.value, FileAttributeTagInfo, &attrs, sizeof(attrs)) ||
        (attrs.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(attrs.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        !normalizedLocal(directory.value, actual) || !equalPath(folder, actual)) {
        error = "qualified_existing_project_Audio_folder_required"; return {};
    }
    const auto leaf = source.path.substr(source.path.find_last_of(L'\\') + 1);
    auto dest = folder + L"\\" + leaf;
    auto existing = std::make_unique<Input>();
    if (existing->open(dest) && sameBytes(source, *existing)) return existing;

    Handle output;
    for (unsigned collision = 0; collision < 32; ++collision) {
        if (collision) {
            dest = folder + L"\\" + leaf.substr(0, leaf.size() - 4) + L" - " +
                std::to_wstring(id) + L"_" + std::to_wstring(collision) + L".wav";
        }
        // Record the request-owned path before the exclusive create. Any
        // failure after that call can still be recovered without path guessing.
        createdPath = dest;
        output.value = CreateFileW(dest.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output) break;
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    if (!output) {
        createdPath.clear();
        error = "exclusive_project_Audio_copy_create_failed";
        return {};
    }
    created = true;
    const auto fail = [&] {
        // Only an incomplete private copy, prior to Pool insertion. Use its
        // actual creation handle, not a path that could now name another file.
        FILE_DISPOSITION_INFO discard{TRUE};
        if (SetFileInformationByHandle(output.value, FileDispositionInfo, &discard, sizeof(discard))) {
            created = false;
            createdPath.clear();
        }
        error = "byte_preserving_project_Audio_copy_failed";
    };
    if (!normalizedLocal(output.value, actual) || !equalPath(dest, actual)) { fail(); return {}; }
    std::array<unsigned char, 65536> buf{};
    for (uint64_t at = 0; at < source.bytes();) {
        const auto n = (DWORD)(std::min<uint64_t>)(source.bytes() - at, buf.size());
        DWORD put = 0;
        if (!source.readAt(at, buf.data(), n) || !WriteFile(output.value, buf.data(), n, &put, nullptr) || put != n) {
            fail(); return {};
        }
        at += n;
    }
    BY_HANDLE_FILE_INFORMATION written{};
    if (!source.stable() || !FlushFileBuffers(output.value) || !fileIdentity(output.value, written)) {
        fail(); return {};
    }
    // GetFileInformationByHandle can report last-write only once its writing
    // handle closes. Check the exact file ID and bytes once re-opened.
    output.close();
    auto copy = std::make_unique<Input>();
    if (!copy->open(dest) || copy->identity.dwVolumeSerialNumber != written.dwVolumeSerialNumber ||
        copy->identity.nFileIndexHigh != written.nFileIndexHigh || copy->identity.nFileIndexLow != written.nFileIndexLow ||
        !sameBytes(source, *copy)) {
        error = "project_Audio_copy_closed_but_readback_unverified"; return {};
    }
    return copy;
}
}

