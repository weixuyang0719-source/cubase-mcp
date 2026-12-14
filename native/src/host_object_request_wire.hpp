#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace host_object_request_wire {

inline size_t buildCommand(char* buffer, size_t capacity, const char* payload, size_t length,
                           unsigned long long request) {
    constexpr size_t headerSize = 4;
    if (!buffer || capacity <= headerSize || !payload || !length) return 0;
    const char* separator = payload[length - 1] == ',' ? "" : ",";
    const int size = std::snprintf(buffer + headerSize, capacity - headerSize, "%s%s\"id\":\"%llu\"}",
                                   payload, separator, request);
    if (size <= 0 || static_cast<size_t>(size) >= capacity - headerSize) return 0;
    buffer[0] = static_cast<char>(0xf0);
    buffer[1] = 0x7d;
    buffer[2] = 0x43;
    buffer[3] = 0x42;
    buffer[headerSize + size] = static_cast<char>(0xf7);
    return headerSize + size + 1;
}

// Codex_Probe appends its echoed request as the final field before JSON.stringify.
// Keep the mailbox's numeric reply field after the opaque decimal-string JS hop.
inline size_t restoreNumericRequest(char* frame, size_t length) {
    constexpr char field[] = ",\"request\":\"";
    constexpr size_t fieldLength = sizeof(field) - 1;
    if (!frame || length < fieldLength + 4 || frame[0] != '{' ||
        frame[length - 1] != '}' || frame[length - 2] != '"') return length;
    const char* const end = frame + length - 2;
    const char* start = end;
    while (start > frame && start[-1] >= '0' && start[-1] <= '9') --start;
    if (start == end || (end - start > 1 && *start == '0') ||
        static_cast<size_t>(start - frame) <= fieldLength ||
         compat_pins::compare(start - fieldLength, field, fieldLength)) return length;
    uint64_t request = 0;
    const auto parsed = std::from_chars(start, end, request);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return length;
    auto* const openingQuote = frame + (start - frame) - 1;
    std::memmove(openingQuote, start, static_cast<size_t>(end - start));
    frame[length - 3] = '}';
    frame[length - 2] = '\0';
    return length - 2;
}

}  // namespace host_object_request_wire
