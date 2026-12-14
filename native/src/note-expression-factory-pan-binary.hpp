#pragma once

// Resolve the single factory preset only from the directory of this Cubase
// installation. The preset and its binary data are not distributed.
namespace note_fixture_local {
inline int nibble(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
inline bool load(unsigned char (&payload)[409]) {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, _countof(path));
    if (!n || n >= _countof(path)) return false;
    wchar_t* tail = wcsrchr(path, L'\\');
    constexpr wchar_t suffix[] = L"\\Presets\\Logical Edit\\Note Expression\\Create Pan One Shot.xml";
    if (!tail || tail - path + _countof(suffix) > _countof(path)) return false;
    *tail = 0;
    wcscat_s(path, suffix);
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"rb") != 0 || !file) return false;
    char xml[3584]{};
    const auto length = fread(xml, 1, sizeof(xml), file);
    const bool normal_end = feof(file) != 0 && ferror(file) == 0;
    fclose(file);
    if (!normal_end || length != sizeof(xml) - 1 || !compat_pins::matches(xml, length,
        "70ab05edf48d16f88210c78225a734c22d3d47ecf11ac878759d21bb5f720edb")) return false;
    constexpr char tag[] = "<bin name=\"Preset\">";
    const char* begin = strstr(xml, tag);
    if (!begin) return false;
    begin += sizeof(tag) - 1;
    const char* end = strstr(begin, "</bin>");
    if (!end) return false;
    size_t count = 0;
    int high = -1;
    for (auto p = begin; p < end; ++p) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        const int v = nibble(*p);
        if (v < 0) return false;
        if (high < 0) high = v;
        else {
            if (count >= sizeof(payload)) return false;
            payload[count++] = static_cast<unsigned char>((high << 4) | v);
            high = -1;
        }
    }
    return high == -1 && count == sizeof(payload) && compat_pins::matches(payload, count,
        "cbf848cbf1c0688ecc9d708e77981fa0fb7398b952b1e9df766f3b7c29e56dcd");
}
}
