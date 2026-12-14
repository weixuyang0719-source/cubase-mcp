#pragma once

#include <windows.h>
#include <cstring>
#include <string>
#include "p0_smf.hpp"

namespace p0_smf_disk {
using p0_smf::Bytes;

static std::wstring decodePath(std::string_view hex) {
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    if (hex.empty() || hex.size() % 2) return {};
    std::string utf8;
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = digit(hex[i]), low = digit(hex[i + 1]);
        if (high < 0 || low < 0 || !(high | low)) return {};
        utf8.push_back(static_cast<char>((high << 4) | low));
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring path(size, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), path.data(), size) != size) return {};
    std::replace(path.begin(), path.end(), L'/', L'\\');
    const bool drive = path.size() >= 4 && path[1] == L':' && path[2] == L'\\' &&
        ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'));
    const bool network = path.size() >= 5 && path[0] == L'\\' && path[1] == L'\\'
        && path[2] != L'.' && path[2] != L'?' && path[2] != L'\\';
    if ((!drive && !network) || path.find(L':', drive ? 2 : 0) != path.npos ||
        path.find_first_of(L"<>\"|?*") != path.npos) return {};
    const DWORD required = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!required) return {};
    std::wstring absolute(required, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), required, absolute.data(), nullptr);
    if (!length || length >= required) return {};
    absolute.resize(length);
    const auto leaf = absolute.find_last_of(L'\\'), dot = absolute.find_last_of(L'.');
    if (leaf == absolute.npos || dot == absolute.npos || dot <= leaf + 1 ||
        (_wcsicmp(absolute.c_str() + dot, L".mid") && _wcsicmp(absolute.c_str() + dot, L".midi"))) return {};
    return drive ? L"\\\\?\\" + absolute : L"\\\\?\\UNC\\" + absolute.substr(2);
}

struct Handle {
    HANDLE file = INVALID_HANDLE_VALUE;
    ~Handle() { close(); }
    bool close() {
        if (file == INVALID_HANDLE_VALUE) return true;
        const auto held = file;
        file = INVALID_HANDLE_VALUE;
        return CloseHandle(held) != FALSE;
    }
};

static const char* read(const std::wstring& path, Bytes& bytes) {
    Handle file{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.file == INVALID_HANDLE_VALUE || GetFileType(file.file) != FILE_TYPE_DISK)
        return "readable_existing_midi_file_required";
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.file, &size) || size.QuadPart <= 0 || size.QuadPart > ULONG_MAX ||
        static_cast<uint64_t>(size.QuadPart) > bytes.max_size()) return "midi_file_size_unrepresentable";
    Bytes input(static_cast<size_t>(size.QuadPart));
    for (size_t at = 0; at < input.size();) {
        const DWORD chunk = static_cast<DWORD>((std::min)(size_t{65536}, input.size() - at));
        DWORD received = 0;
        if (!ReadFile(file.file, input.data() + at, chunk, &received, nullptr) || received != chunk)
            return "midi_source_read_failed";
        at += chunk;
    }
    bytes = std::move(input);
    return nullptr;
}

static bool verify(HANDLE file, const Bytes& bytes) {
    LARGE_INTEGER size{}, start{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
        static_cast<uint64_t>(size.QuadPart) != bytes.size() ||
        !SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) return false;
    uint8_t data[16384];
    for (size_t at = 0; at < bytes.size();) {
        const DWORD chunk = static_cast<DWORD>((std::min)(sizeof(data), bytes.size() - at));
        DWORD received = 0;
        if (!ReadFile(file, data, chunk, &received, nullptr) || received != chunk ||
             compat_pins::compare(data, bytes.data() + at, chunk)) return false;
        at += chunk;
    }
    return true;
}

static const char* publish(unsigned pid, unsigned long long request, const std::wstring& path,
                           const Bytes& bytes, bool& moved) {
    const auto stage = path.substr(0, path.find_last_of(L'\\') + 1) +
        L".codex-smf-" + std::to_wstring(pid) + L"-" + std::to_wstring(request) + L".tmp";
    Handle file{CreateFileW(stage.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.file == INVALID_HANDLE_VALUE) return "could_not_create_exclusive_midi_stage";
    struct RemoveStage {
        const std::wstring& path;
        bool active = true;
        ~RemoveStage() { if (active) DeleteFileW(path.c_str()); }
    } remove{stage};
    for (size_t at = 0; at < bytes.size();) {
        const DWORD chunk = static_cast<DWORD>((std::min)(size_t{65536}, bytes.size() - at));
        DWORD written = 0;
        if (!WriteFile(file.file, bytes.data() + at, chunk, &written, nullptr) || written != chunk) {
            file.close();
            return "midi_stage_write_failed";
        }
        at += chunk;
    }
    const bool staged = FlushFileBuffers(file.file) && verify(file.file, bytes);
    if (!file.close() || !staged) return "midi_stage_flush_or_readback_failed";
    if (!MoveFileExW(stage.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return "midi_destination_exists_or_publish_failed";
    remove.active = false;
    moved = true;
    Handle final{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    return final.file != INVALID_HANDLE_VALUE && verify(final.file, bytes) ? nullptr : "midi_published_but_readback_failed";
}

}
