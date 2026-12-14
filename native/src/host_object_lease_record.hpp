#pragma once

#include <string_view>

namespace host_object_lease_record {

class Reader {
public:
    explicit Reader(std::string_view text) : remaining(text) {}

    std::string_view label(std::size_t capacity) {
        if (!take('{') || !literal("\"label\"") || !take(':')) return {};
        std::string_view value;
        if (!string(value, false) || value.empty() || value.size() >= capacity) return {};

        // The Python writer uses a flat record, with the literal label as its first key.
        // Check the rest before trusting the label so a partial write can't claim the ring.
        while (!take('}')) {
            std::string_view key;
            if (!take(',') || !string(key, false) || key.empty() || key == "label" ||
                !take(':') || !scalar()) return {};
        }
        skipWhitespace();
        return remaining.empty() ? value : std::string_view{};
    }

private:
    std::string_view remaining;

    void skipWhitespace() {
        while (!remaining.empty() && std::string_view(" \t\r\n").find(remaining.front()) != std::string_view::npos)
            remaining.remove_prefix(1);
    }

    bool next(char expected) {
        if (remaining.empty() || remaining.front() != expected) return false;
        remaining.remove_prefix(1);
        return true;
    }

    bool take(char expected) {
        skipWhitespace();
        return next(expected);
    }

    bool literal(std::string_view expected) {
        skipWhitespace();
        if (remaining.substr(0, expected.size()) != expected) return false;
        remaining.remove_prefix(expected.size());
        return true;
    }

    static bool digit(char c) { return c >= '0' && c <= '9'; }

    bool string(std::string_view& value, bool allowEscapes) {
        if (!take('"')) return false;
        const auto contents = remaining;
        while (!remaining.empty()) {
            const auto c = static_cast<unsigned char>(remaining.front());
            if (next('"')) {
                value = contents.substr(0, contents.size() - remaining.size() - 1);
                return true;
            }
            if (c < 0x20 || c > 0x7e) return false;
            remaining.remove_prefix(1);
            if (c == '\\' && (!allowEscapes || !escape())) return false;
        }
        return false;
    }

    bool escape() {
        if (next('u')) {
            constexpr std::string_view hex = "0123456789abcdefABCDEF";
            if (remaining.size() < 4 || remaining.substr(0, 4).find_first_not_of(hex) != std::string_view::npos)
                return false;
            remaining.remove_prefix(4);
            return true;
        }
        if (remaining.empty() || std::string_view("\"\\/bfnrt").find(remaining.front()) == std::string_view::npos)
            return false;
        remaining.remove_prefix(1);
        return true;
    }

    bool digits() {
        const auto size = remaining.size();
        while (!remaining.empty() && digit(remaining.front())) remaining.remove_prefix(1);
        return size != remaining.size();
    }

    bool scalar() {
        skipWhitespace();
        if (remaining.empty()) return false;
        std::string_view ignored;
        switch (remaining.front()) {
        case '"': return string(ignored, true);
        case 't': return literal("true");
        case 'f': return literal("false");
        case 'n': return literal("null");
        default: break;
        }
        next('-');
        if (!next('0') && !digits()) return false;
        if (next('.') && !digits()) return false;
        if (next('e') || next('E')) {
            if (!next('+')) next('-');
            if (!digits()) return false;
        }
        return true;
    }
};

inline std::string_view parseLabel(std::string_view text, std::size_t capacity) {
    return Reader(text).label(capacity);
}

inline int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline std::size_t decodeNamedClaim(std::string_view argument, char* output, std::size_t capacity) {
    constexpr std::string_view prefix = "lease=";
    if (!output || capacity < 2 || argument.substr(0, prefix.size()) != prefix) return 0;
    argument.remove_prefix(prefix.size());

    std::size_t total = 0;
    for (std::size_t i = 0; i < argument.size(); ++i) {
        auto c = static_cast<unsigned char>(argument[i]);
        if (c == '%') {
            if (argument.size() - i < 3) return 0;
            const int high = hexDigit(argument[i + 1]), low = hexDigit(argument[i + 2]);
            if (high < 0 || low < 0) return 0;
            c = static_cast<unsigned char>((high << 4) | low);
            i += 2;
        } else if (c <= 0x20 || c == ':') {
            return 0;  // A literal space or mailbox delimiter must be percent-encoded.
        }
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\' || total >= capacity - 1) return 0;
        output[total++] = static_cast<char>(c);
    }
    output[total] = '\0';
    return total;
}

}  // namespace host_object_lease_record
