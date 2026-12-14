#pragma once

#include "p0_smf.hpp"
#include <deque>
#include <unordered_map>

namespace p0_smf_import {
enum class Kind { Note, Control, Program, Pressure, Bend, PolyPressure, SysEx };

struct Item {
    Kind kind;
    p0_smf::Tick start;
    p0_smf::Tick end;
    unsigned channel;
    unsigned key;
    unsigned value;
    int release = -1;
    p0_smf::Bytes sysex;
};

struct Content {
    std::vector<Item> items;
    size_t ignoredMetaEvents = 0;
};

static const char* projectTrack(const p0_smf::Track& track, size_t capacity, Content& out) {
    Content projected;
    std::unordered_map<unsigned, std::deque<size_t>> active;
    for (const auto& event : track.events) {
        if (event.status == 0xff) {
            ++projected.ignoredMetaEvents;
            continue;
        }
        const auto family = event.status & 0xf0;
        const unsigned channel = event.status & 0x0f;
        const auto width = p0_smf::channelWidth(event.status);
        if (width && event.data.size() != width) return "invalid_channel_event";
        const unsigned a = width ? event.data[0] : 0;
        const unsigned b = width == 2 ? event.data[1] : 0;
        const unsigned key = channel * 128 + a;
        if (family == 0x80 || (family == 0x90 && b == 0)) {
            const auto owner = active.find(key);
            if (owner == active.end()) return "note_off_without_matching_note_on";
            auto& note = projected.items[owner->second.front()];
            if (event.tick <= note.start) return "nonpositive_midi_note_length";
            note.end = event.tick;
            note.release = static_cast<int>(b);
            owner->second.pop_front();
            if (owner->second.empty()) active.erase(owner);
            continue;
        }
        if (projected.items.size() == capacity) return "file_track_exceeds_native_single_insert_transaction_capacity";
        Item item{Kind::Note, event.tick, event.tick, channel, a, b, -1, {}};
        if (family == 0x90) {
            active[key].push_back(projected.items.size());
        } else if (family == 0xa0) {
            item.kind = Kind::PolyPressure;
        } else if (family == 0xb0) {
            item.kind = Kind::Control;
        } else if (family == 0xc0) {
            item.kind = Kind::Program;
            item.value = a;
        } else if (family == 0xd0) {
            item.kind = Kind::Pressure;
            item.value = a;
        } else if (family == 0xe0) {
            item.kind = Kind::Bend;
            item.value = a | (b << 7);
        } else if (event.status == 0xf0 && !event.data.empty() && event.data.back() == 0xf7) {
            item.kind = Kind::SysEx;
            item.sysex.push_back(0xf0);
            item.sysex.insert(item.sysex.end(), event.data.begin(), event.data.end());
        } else {
            return "midi_file_escape_or_split_sysex_cannot_be_stored_losslessly";
        }
        projected.items.push_back(std::move(item));
    }
    if (!active.empty()) return "unterminated_midi_note";
    if (projected.items.empty()) return "selected_file_track_has_no_storable_midi_events";
    out = std::move(projected);
    return nullptr;
}
}
