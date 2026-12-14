#pragma once
// Resolve the client mailbox in the running desktop user's profile, including
// non-ASCII user names. Never use a relative/CWD fallback.
namespace desktop_mailbox {
struct Directory {
    wchar_t path[512]{};
    Directory() {
        wchar_t local[512]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, _countof(local));
        if (n < 3 || n >= _countof(local) || !((local[1] == L':' && local[2] == L'\\') ||
            (local[0] == L'\\' && local[1] == L'\\'))) return;
#ifdef CUBASE_BRIDGE_TEST
        constexpr wchar_t suffix[] = L"\\Cubase MCP\\cubase-internals\\mock-mailbox\\";
#else
        constexpr wchar_t suffix[] = L"\\Cubase MCP\\cubase-internals\\";
#endif
        if (n + _countof(suffix) > _countof(path)) return;
        wcscpy_s(path, local);
        wcscat_s(path, suffix);
    }
};
inline const wchar_t* root() {
    static const Directory directory;
    return directory.path;
}
}
