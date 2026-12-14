#include "riff_pcm_preflight.hpp"

namespace p0_ticket0_wav {
// The bridge only exposes read-only metadata for an existing, local ordinary,
// non-reparse WAV in the current user's profile. No Pool or document changes.
struct WavFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~WavFile() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
static int hexDigit(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static bool sourcePath(const char* arg, std::wstring& path) {
    static constexpr char key[] = "source_path_utf8_hex=";
    if (!arg || strncmp(arg, key, sizeof(key) - 1)) return false;
    arg += sizeof(key) - 1;
    const auto n = strlen(arg);
    if (n < 12 || n > 8192 || (n & 1)) return false;
    std::string bytes;
    bytes.reserve(n/2);
    for (size_t i = 0; i < n; i += 2) {
        const int hi = hexDigit(static_cast<unsigned char>(arg[i]));
        const int lo = hexDigit(static_cast<unsigned char>(arg[i+1]));
        if (hi < 0 || lo < 0 || !(hi || lo)) return false;
        bytes.push_back(static_cast<char>((hi << 4) | lo));
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), nullptr, 0);
    if (size < 7) return false;
    path.resize((size_t)size);
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)bytes.size(), &path[0], size) != size)
        return false;
    const wchar_t drive = path[0];
    if ((!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z'))) ||
        path[1] != L':' || path[2] != L'\\' || _wcsicmp(path.c_str() + size - 4, L".wav")) return false;
    wchar_t invalid[] = L"/:*?\"<>|";
    if (path.find_first_of(invalid, 3) != std::wstring::npos) return false;
    for (size_t pos = 3; pos < path.size();) {
        auto next = path.find(L'\\', pos);
        if (next == std::wstring::npos) next = path.size();
        if (next == pos || path[next - 1] == L'.' || path[next - 1] == L' ' ||
            path.find_first_of(L"\r\n\t", pos) < next) return false;
        pos = next + 1;
    }
    return true;
}
static bool inProfile(const wchar_t* path, const wchar_t* profile, size_t n) {
    return n > 3 && path && _wcsnicmp(path, profile, n) == 0 && path[n] == L'\\';
}
static void inspect(FILE* f, const char* arg) {
    std::wstring path;
    wchar_t profile[4096]{};
    auto profileLen = GetEnvironmentVariableW(L"USERPROFILE", profile, (DWORD)_countof(profile));
    while (profileLen && profileLen < _countof(profile) && profile[profileLen-1] == L'\\')
        profile[--profileLen] = L'\0';
    if (profileLen >= _countof(profile) || !sourcePath(arg, path) || path.size() <= profileLen ||
        !inProfile(path.c_str(), profile, profileLen)) {
        controlError(f, "literal_profile_WAV_source_required");
        return;
    }
    WavFile file;
    file.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    LARGE_INTEGER size{};
    FILE_ATTRIBUTE_TAG_INFO attrs{};
    wchar_t finalPath[4608]{};
    if (file.handle == INVALID_HANDLE_VALUE || GetFileType(file.handle) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(file.handle, FileAttributeTagInfo, &attrs, sizeof(attrs)) ||
        (attrs.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        !GetFileSizeEx(file.handle, &size) || size.QuadPart <= 0) {
        controlError(f, "WAV_source_unavailable");
        return;
    }
    const auto finalLen = GetFinalPathNameByHandleW(file.handle, finalPath, (DWORD)_countof(finalPath), FILE_NAME_NORMALIZED);
    if (finalLen <= profileLen + 4 || finalLen >= _countof(finalPath) ||
        wcsncmp(finalPath, L"\\\\?\\", 4) || !inProfile(finalPath + 4, profile, profileLen)) {
        controlError(f, "WAV_source_outside_user_profile");
        return;
    }
    neon_riff::Wave result{};
    const auto read = [&](uint64_t at, void* bytes, size_t count) {
        LARGE_INTEGER offset{};
        offset.QuadPart = (LONGLONG)at;
        DWORD actual = 0;
        return SetFilePointerEx(file.handle, offset, nullptr, FILE_BEGIN) &&
               ReadFile(file.handle, bytes, (DWORD)count, &actual, nullptr) && actual == count;
    };
    if (!neon_riff::read_pcm((uint64_t)size.QuadPart, read, result)) {
        controlError(f, "ordinary_PCM16_or_PCM24_WAV_required");
        return;
    }
    fprintf(f, "\"ok\":true,\"read_only\":true,\"sample_rate\":%u,\"channels\":%u,\"bits\":%u,"
               "\"frames\":%llu,\"data_offset\":%llu,\"data_size\":%llu}",
        (unsigned)result.sample_rate, (unsigned)result.channels, (unsigned)result.bits,
        (unsigned long long)result.frames, (unsigned long long)result.data_offset,
        (unsigned long long)result.data_size);
}
}
