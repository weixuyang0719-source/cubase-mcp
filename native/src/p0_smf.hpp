#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace p0_smf {
using Bytes = std::vector<uint8_t>;
using Tick = uint64_t;
constexpr uint32_t maxVlq = 0x0fffffff;

struct Event {
    Tick tick = 0;
    uint8_t status = 0;
    uint8_t meta = 0;
    Bytes data;

    bool operator==(const Event& other) const {
        return tick == other.tick && status == other.status && meta == other.meta && data == other.data;
    }
};

struct Track {
    Tick end = 0;
    std::vector<Event> events;
    bool operator==(const Track& other) const { return end == other.end && events == other.events; }
};

struct File {
    uint16_t format = 1;
    uint16_t division = 480;
    std::vector<Track> tracks;
    bool operator==(const File& other) const {
        return format == other.format && division == other.division && tracks == other.tracks;
    }
};

class Reader {
    std::string_view bytes;
public:
    explicit Reader(std::string_view data) : bytes(data) {}
    bool empty() const { return bytes.empty(); }

    bool take(size_t count, std::string_view& out) {
        if (count > bytes.size()) return false;
        out = bytes.substr(0, count);
        bytes.remove_prefix(count);
        return true;
    }

    bool number(unsigned width, uint32_t& out) {
        std::string_view value;
        if (!take(width, value)) return false;
        out = 0;
        for (unsigned char byte : value) out = (out << 8) | byte;
        return true;
    }

    bool octet(uint8_t& out) {
        uint32_t value = 0;
        if (!number(1, value)) return false;
        out = static_cast<uint8_t>(value);
        return true;
    }

    bool variable(uint32_t& out) {
        out = 0;
        for (unsigned i = 0; i < 4; ++i) {
            uint8_t byte = 0;
            if (!octet(byte)) return false;
            out = (out << 7) | (byte & 0x7f);
            if (!(byte & 0x80)) return true;
        }
        return false;
    }

    bool chunk(std::string_view& id, std::string_view& contents) {
        uint32_t size = 0;
        return take(4, id) && number(4, size) && take(size, contents);
    }

    bool payload(uint32_t size, Bytes& out) {
        std::string_view data;
        if (!take(size, data)) return false;
        out.assign(data.begin(), data.end());
        return true;
    }
};

static unsigned channelWidth(uint8_t status) {
    if (status < 0x80 || status >= 0xf0) return 0;
    const auto family = status & 0xf0;
    return family == 0xc0 || family == 0xd0 ? 1 : 2;
}

static bool validHeader(uint32_t format, uint32_t count, uint32_t division) {
    if (format > 2 || !count || count > 65535 || (format == 0 && count != 1)) return false;
    if (!(division & 0x8000)) return division != 0;
    // SMPTE frame-rate byte is negative; -29 denotes 29.97 drop frame.
    const auto rate = division >> 8;
    return (division & 0xff) != 0 && (rate == 232 || rate == 231 || rate == 227 || rate == 226);
}

static bool readTrack(std::string_view contents, Track& out) {
    Reader input(contents);
    Track track;
    Tick tick = 0;
    uint8_t running = 0;
    while (!input.empty()) {
        uint32_t delta = 0;
        uint8_t first = 0;
        if (!input.variable(delta) || !input.octet(first) || tick > UINT64_MAX - delta) return false;
        tick += delta;
        Event event;
        event.tick = tick;
        if (first < 0x80) {
            if (!running) return false;
            event.status = running;
            event.data.push_back(first);
        } else {
            event.status = first;
        }
        const auto width = channelWidth(event.status);
        if (width) {
            running = event.status;
            while (event.data.size() < width) {
                uint8_t byte = 0;
                if (!input.octet(byte) || byte >= 0x80) return false;
                event.data.push_back(byte);
            }
        } else {
            running = 0;
            if (event.status != 0xff && event.status != 0xf0 && event.status != 0xf7) return false;
            if (event.status == 0xff && (!input.octet(event.meta) || event.meta >= 0x80)) return false;
            uint32_t size = 0;
            if (!input.variable(size) || !input.payload(size, event.data)) return false;
            if (event.status == 0xff && event.meta == 0x2f) {
                if (size || !input.empty()) return false;
                track.end = tick;
                out = std::move(track);
                return true;
            }
        }
        track.events.push_back(std::move(event));
    }
    return false;
}

static bool read(std::string_view bytes, File& out) {
    Reader input(bytes);
    std::string_view id, contents;
    if (!input.chunk(id, contents) || id != "MThd") return false;
    Reader header(contents);
    uint32_t format = 0, count = 0, division = 0;
    if (!header.number(2, format) || !header.number(2, count) || !header.number(2, division)
        || !validHeader(format, count, division)) return false;
    File file;
    file.format = static_cast<uint16_t>(format);
    file.division = static_cast<uint16_t>(division);
    while (!input.empty()) {
        if (!input.chunk(id, contents) || id == "MThd") return false;
        if (id != "MTrk") continue;
        if (file.tracks.size() == count) return false;
        Track track;
        if (!readTrack(contents, track)) return false;
        file.tracks.push_back(std::move(track));
    }
    if (file.tracks.size() != count) return false;
    out = std::move(file);
    return true;
}

static std::string_view view(const Bytes& bytes) {
    return bytes.empty() ? std::string_view{} :
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

static void number(Bytes& out, uint32_t value, unsigned width) {
    for (unsigned i = width; i != 0; --i) out.push_back(static_cast<uint8_t>(value >> (8 * (i - 1))));
}

static bool variable(Bytes& out, Tick value) {
    if (value > maxVlq) return false;
    uint8_t encoded[4]{};
    unsigned count = 1;
    encoded[3] = static_cast<uint8_t>(value & 0x7f);
    for (value >>= 7; value; value >>= 7) encoded[3 - count++] = static_cast<uint8_t>(0x80 | (value & 0x7f));
    out.insert(out.end(), encoded + 4 - count, encoded + 4);
    return true;
}

static bool writeTrack(const Track& track, Bytes& out) {
    Tick cursor = 0;
    for (const auto& event : track.events) {
        if (event.tick < cursor || !variable(out, event.tick - cursor)) return false;
        cursor = event.tick;
        const auto width = channelWidth(event.status);
        out.push_back(event.status);
        if (width) {
            if (event.meta || event.data.size() != width ||
                std::any_of(event.data.begin(), event.data.end(), [](uint8_t byte) { return byte >= 0x80; })) return false;
        } else {
            if (event.status == 0xff) {
                if (event.meta >= 0x80 || event.meta == 0x2f) return false;
                out.push_back(event.meta);
            } else if ((event.status != 0xf0 && event.status != 0xf7) || event.meta) {
                return false;
            }
            if (!variable(out, event.data.size())) return false;
        }
        out.insert(out.end(), event.data.begin(), event.data.end());
    }
    if (track.end < cursor || !variable(out, track.end - cursor)) return false;
    out.insert(out.end(), {0xff, 0x2f, 0x00});
    return true;
}

static bool write(const File& file, Bytes& out) {
    if (file.tracks.size() > 65535 ||
        !validHeader(file.format, static_cast<uint32_t>(file.tracks.size()), file.division)) return false;
    Bytes bytes{'M','T','h','d',0,0,0,6};
    number(bytes, file.format, 2);
    number(bytes, static_cast<uint32_t>(file.tracks.size()), 2);
    number(bytes, file.division, 2);
    for (const auto& track : file.tracks) {
        Bytes encoded;
        if (!writeTrack(track, encoded) || encoded.size() > UINT32_MAX) return false;
        bytes.insert(bytes.end(), {'M','T','r','k'});
        number(bytes, static_cast<uint32_t>(encoded.size()), 4);
        bytes.insert(bytes.end(), encoded.begin(), encoded.end());
    }
    out = std::move(bytes);
    return true;
}
}
