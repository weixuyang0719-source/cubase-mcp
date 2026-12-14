#pragma once
// RE-P0-09.2/.3 headless project lifecycle: wire grammar and pure validation.
// No host calls live here, so the standalone contract test compiles this file unchanged.
#include <stdint.h>
#include <string.h>
#include <string>
#include <string_view>

namespace p0_project_lifecycle_wire {

enum class Action { Save, SaveCopy, Open };

struct Request {
    Action action = Action::Save;
    uint32_t pid = 0;
    uintptr_t root = 0;          // expected_root (Save, SaveCopy) or expected_active_root (Open)
    bool rootNone = false;       // Open only: expected_active_root=none (no project active)
    std::string pathUtf8;        // SaveCopy target / Open source, decoded from *_path_hex
};

inline int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// UTF-8 hex: even length, no embedded NUL, bounded. Encoding validity is checked by the caller's
// strict UTF-8 -> UTF-16 conversion (MB_ERR_INVALID_CHARS), not here.
inline bool hexDecode(std::string_view hex, std::string& out) {
    out.clear();
    if (hex.empty() || (hex.size() & 1) || hex.size() > 2 * 32767) return false;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]), lo = hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        const char c = static_cast<char>((hi << 4) | lo);
        if (!c) return false;
        out.push_back(c);
    }
    return true;
}

inline bool parseRoot(std::string_view v, uintptr_t& root) {
    if (v.empty() || v.size() > 16) return false;
    uintptr_t r = 0;
    for (char c : v) {
        const int x = hexNibble(c);
        if (x < 0) return false;
        r = (r << 4) | static_cast<uintptr_t>(x);
    }
    root = r;
    return r != 0;
}

inline bool parsePid(std::string_view v, uint32_t& pid) {
    if (v.empty() || v.size() > 10) return false;
    uint64_t p = 0;
    for (char c : v) {
        if (c < '0' || c > '9') return false;
        p = p * 10 + static_cast<uint64_t>(c - '0');
    }
    if (!p || p > 0xffffffffull) return false;
    pid = static_cast<uint32_t>(p);
    return true;
}

// Grammar (every key exactly once, no unknown keys, ':'-separated, '=' inside):
//   save_native_project:expected_pid=<dec>:expected_root=<hex>
//   save_project_copy:expected_pid=<dec>:expected_root=<hex>:target_path_hex=<utf8 hex>[:overwrite=refuse]
//   open_native_project:expected_pid=<dec>:expected_active_root=<hex|none>:path_hex=<utf8 hex>:activation=activate
// Returns nullptr on success or a stable error token.
inline const char* parse(Action action, const char* arg, Request& out) {
    out = Request{};
    out.action = action;
    if (!arg || !*arg || strlen(arg) > 4 * 32767) return "invalid_project_lifecycle_wire";
    unsigned seen = 0;
    std::string_view rest(arg);
    while (!rest.empty()) {
        const size_t end = rest.find(':');
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (end != std::string_view::npos && rest.empty()) return "invalid_project_lifecycle_wire";
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == item.size()) return "invalid_project_lifecycle_wire";
        const std::string_view key = item.substr(0, eq), value = item.substr(eq + 1);
        unsigned bit = 0;
        if (key == "expected_pid") {
            bit = 1;
            if (!parsePid(value, out.pid)) return "invalid_expected_pid";
        } else if (key == "expected_root" && action != Action::Open) {
            bit = 2;
            if (!parseRoot(value, out.root)) return "invalid_expected_root";
        } else if (key == "expected_active_root" && action == Action::Open) {
            bit = 2;
            if (value == "none") out.rootNone = true;
            else if (!parseRoot(value, out.root)) return "invalid_expected_active_root";
        } else if (key == "target_path_hex" && action == Action::SaveCopy) {
            bit = 4;
            if (!hexDecode(value, out.pathUtf8)) return "invalid_target_path_hex";
        } else if (key == "path_hex" && action == Action::Open) {
            bit = 4;
            if (!hexDecode(value, out.pathUtf8)) return "invalid_path_hex";
        } else if (key == "overwrite" && action == Action::SaveCopy) {
            bit = 8;
            if (value != "refuse") return "overwrite_policy_only_refuse_supported";
        } else if (key == "activation" && action == Action::Open) {
            bit = 8;
            // The located stock open path (0x292af90, r8=1) activates without the
            // "Do you want to activate the project?" alert. Not activating would reach that alert.
            if (value != "activate") return "activation_must_be_activate_no_dialog_path";
        } else {
            return "unknown_project_lifecycle_key";
        }
        if (seen & bit) return "duplicate_project_lifecycle_key";
        seen |= bit;
    }
    const unsigned required = action == Action::Save ? 3u : action == Action::SaveCopy ? 7u : 15u;
    if ((seen & required) != required) return "missing_project_lifecycle_key";
    return nullptr;
}

inline bool driveAbsolute(std::wstring_view p) {
    return p.size() >= 4 && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) &&
           p[1] == L':' && p[2] == L'\\';
}

inline bool uncAbsolute(std::wstring_view p) {
    if (p.size() < 6 || p[0] != L'\\' || p[1] != L'\\' || p[2] == L'.' || p[2] == L'?') return false;
    const size_t server = p.find(L'\\', 2);
    if (server == std::wstring_view::npos || server == 2) return false;
    const size_t share = p.find(L'\\', server + 1);
    return share != std::wstring_view::npos && share > server + 1 && share + 1 < p.size();
}

// Literal absolute .cpr path. No device/extended prefixes, no relative segments, no wildcard or
// stream characters in any component, leaf not ending in ' ' or '.' before the extension.
inline bool absoluteCprPath(std::wstring_view p) {
    if (p.size() < 8 || p.size() > 32767 || p.find(L'\0') != std::wstring_view::npos) return false;
    if (p.substr(0, 4) == L"\\\\?\\" || p.substr(0, 4) == L"\\\\.\\") return false;
    if (!driveAbsolute(p) && !uncAbsolute(p)) return false;
    if (p.find(L'/') != std::wstring_view::npos) return false;
    const auto tail = p.substr(p.size() - 4);
    if (tail[0] != L'.' || (tail[1] != L'c' && tail[1] != L'C') || (tail[2] != L'p' && tail[2] != L'P') ||
        (tail[3] != L'r' && tail[3] != L'R')) return false;
    size_t start = driveAbsolute(p) ? 3 : 2;
    while (start < p.size()) {
        size_t end = p.find(L'\\', start);
        if (end == std::wstring_view::npos) end = p.size();
        const auto part = p.substr(start, end - start);
        if (part.empty() || part == L"." || part == L"..") return false;
        for (wchar_t c : part) {
            if (c < 32 || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|' || c == L':')
                return false;
        }
        if (part.back() == L' ' || part.back() == L'.') return false;
        start = end + 1;
    }
    const size_t slash = p.find_last_of(L'\\');
    return slash != std::wstring_view::npos && p.size() - slash - 1 > 4;
}

inline wchar_t foldAscii(wchar_t c) { return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c; }

inline bool samePathInsensitive(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (foldAscii(a[i]) != foldAscii(b[i])) return false;
    return true;
}

// Cubase CPR container, measured on both Cubase 15 stock-written projects ("RIF2" + 4 zero bytes +
// BE32(fileSize - 16) + "NUND") and official Steinberg Cubase 15 Project Templates / classic CPRs
// ("RIFF" + BE32(fileSize - 12) + "NUND"). Rejects WAV ("RIFF"..."WAVE") and arbitrary files.
inline bool cprContainer(const unsigned char* head, size_t count, uint64_t fileSize) {
    if (!head || count < 12 || fileSize < 12) return false;
    if (count >= 16 && fileSize >= 16 && fileSize - 16 <= 0xffffffffull &&
        ! compat_pins::compare(head, "RIF2", 4) && !head[4] && !head[5] && !head[6] && !head[7] && ! compat_pins::compare(head + 12, "NUND", 4)) {
        const uint64_t body = (uint64_t(head[8]) << 24) | (uint64_t(head[9]) << 16) | (uint64_t(head[10]) << 8) | head[11];
        return body == fileSize - 16;
    }
    if (fileSize - 12 <= 0xffffffffull && ! compat_pins::compare(head, "RIFF", 4) && ! compat_pins::compare(head + 8, "NUND", 4)) {
        const uint64_t body = (uint64_t(head[4]) << 24) | (uint64_t(head[5]) << 16) | (uint64_t(head[6]) << 8) | head[7];
        return body == fileSize - 12;
    }
    return false;
}

}  // namespace p0_project_lifecycle_wire
