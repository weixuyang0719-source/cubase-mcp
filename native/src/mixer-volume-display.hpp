#pragma once
#include <cmath>
#include <charconv>

namespace mixer_volume_display {
struct Reading { double db = 0; double step = 0; bool known = false; };

inline Reading read(const wchar_t* text) {
    // Match the host fader text accepted by core/mixer.py, independently of
    // the DAW process's current locale. Keep significant trailing zeros.
    if (!text) return {};
    auto space = [](wchar_t c) { return c == L' ' || (c >= 9 && c <= 13) ||
        c == 0xa0 || c == 0x202f || c == 0x3000 || (c >= 0x2000 && c <= 0x200a); };
    auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    while (space(*text)) ++text;
    const bool negative = *text == L'-' || *text == 0x2212;
    if (negative || *text == L'+') ++text;
    char buf[256]{};
    unsigned n = 0, decimals = 0;
    if (!digit(*text)) return {};
    while (digit(*text)) {
        if (n >= 256) return {};
        buf[n++] = char(*text++);
    }
    if (*text == L'.' || *text == L',') {
        ++text;
        if (!digit(*text) || n >= 256) return {};
        buf[n++] = '.';
        while (digit(*text)) {
            if (n >= 256) return {};
            buf[n++] = char(*text++);
            ++decimals;
        }
    }
    while (space(*text)) ++text;
    if ((*text == L'd' || *text == L'D') && (text[1] == L'b' || text[1] == L'B')) {
        text += 2;
        while (space(*text)) ++text;
    }
    if (*text) return {};
    double db = 0;
    auto parsed = std::from_chars(buf, buf + n, db, std::chars_format::fixed);
    if (parsed.ec != std::errc{} || parsed.ptr != buf + n || !std::isfinite(db)) return {};
    if (negative) db = -db;
    const double step = std::pow(10.0, -double(decimals));
    return {db, step, true};
}

inline bool matches(const Reading& reading, double requested) {
    return reading.known && std::abs(reading.db - requested) <= reading.step / 2 + 1e-13;
}
} // namespace mixer_volume_display
