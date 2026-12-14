// Compiled and run by native/build.py in its isolated build directory.
#define NOMINMAX
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "compat-pins.hpp"

static void jsonString(FILE*, const char*) { std::abort(); }
#include "p0_audio_event_duplicate_core.hpp"

namespace {
using namespace p0_audio_event_duplicate;

std::string wire(const std::string& positions) {
    return "expected_pid=42:expected_root=1a2b:event_id=3c4d:position_seconds=" +
        positions + ":token=" + std::string(64, 'a');
}

struct Row {
    uintptr_t id;
    bool audio;
    bool operator==(const Row& other) const { return id == other.id && audio == other.audio; }
};
struct Graph {
    std::vector<Row> nodes, audio;
};
struct Bound {
    const Row* node = nullptr;
    const Row* frame = nullptr;
};

void positions() {
    Request request;
    for (int count : {1, 16, 17, 128}) {
        std::string list;
        for (int i = count; i > 0; --i) {
            if (!list.empty()) list += ",";
            list += std::to_string(i) + ".125";
        }
        assert(parse(wire(list), request));
        assert(request.positions.size() == static_cast<size_t>(count));
        assert(request.positionSeconds == count + .125);
        for (int i = 0; i < count; ++i)
            assert(request.positions[static_cast<size_t>(i)] == count - i + .125);
    }
    for (auto bad : {"1,,2", "-1", "1,", "inf", "nan"})
        assert(!parse(wire(bad), request));
}

void payload_invariants() {
    assert(sameSeconds(.125, .125));
    assert(!sameSeconds(.125, .25));
    p0_audio_event::Acknowledgment ack;
    assert(p0_audio_event::parseAcknowledgment("expected_pid=42:expected_root=1a2b:expected_request_id=55", ack));
    assert(ack.request == 55);
    p0_audio_event::Request targets;
    assert(p0_audio_event::parse("expected_pid=42:expected_root=1a2b:targets=3c4d," + std::string(64, 'a'), targets));
    assert(targets.targets.size() == 1 && targets.targets.front().id == 0x3c4d);

    const auto unreadable = [](void*, uintptr_t, void*, size_t) { return false; };
    assert(!audio_event_string::binary(unreadable, nullptr, 1));
    assert(!audio_event_payload::capture(unreadable, nullptr, 1, 1).complete);
    audio_event_payload::Snapshot current;
    current.complete = current.ownText.complete = true;
    current.attributeFrame = note_native_attributes::capture(unreadable, nullptr, 0, 0);
    current.fades[0].complete = current.fades[1].complete = true;
    auto peer = current;
    assert(audio_event_payload::same(current, peer));
    assert(audio_event_payload::sameContent(current, peer));
    peer.gainBits = 1;
    assert(!audio_event_payload::same(current, peer));
    assert(!audio_event_payload::sameContent(current, peer));

    FILE* output = nullptr;
    assert(tmpfile_s(&output) == 0 && output);
    note_native_attributes::emit(output, current.attributeFrame, 0);
    std::rewind(output);
    char bytes[512]{};
    assert(std::fread(bytes, 1, sizeof(bytes) - 1, output) > 0);
    assert(std::fclose(output) == 0);
    assert(std::strstr(bytes, "\"items\":[]") && std::strstr(bytes, "\"count\":0"));

    assert(!audio_event_payload::crossfadeLinked(current));
    current.attributeFrame.items.emplace_back().kind = 3;
    assert(audio_event_payload::crossfadeLinked(current));
    assert(p0_audio_event_crossfade::partialOverlap(0, 2, 1, 3));
    assert(!p0_audio_event_crossfade::partialOverlap(0, 2, 2, 3));
    p0_audio_event_fades::Linear fade;
    fade.available = true;
    fade.length = 1;
    fade.points[1] = {1, 1};
    assert(p0_audio_event_fades::matchesShape(fade, false));
    assert(!p0_audio_event_fades::matchesShape(fade, true));
}

void readback() {
    const Graph before{{{1, false}, {2, true}}, {{2, true}}};
    Graph after = before;
    std::vector<uintptr_t> added;
    std::unordered_map<uintptr_t, size_t> index;
    for (uintptr_t id = 3; id < 131; ++id) {
        index.emplace(id, added.size());
        added.push_back(id);
        after.audio.push_back({id, true});
        after.nodes.insert(after.nodes.begin(), {id, true});
    }
    const auto same = [](const Graph& x, const Graph& y) {
        return x.nodes == y.nodes && x.audio == y.audio;
    };
    assert(additions(before, after, added, same));
    std::vector<Bound> slots(added.size());
    bindReadback(after, index, [&](size_t i) -> Bound& { return slots.at(i); });
    for (size_t i = 0; i < slots.size(); ++i) {
        assert(slots[i].frame && slots[i].node);
        assert(slots[i].node->id == added[i] && slots[i].frame->id == added[i]);
    }
    auto bad = after;
    bad.audio[2] = bad.audio[1];
    assert(!additions(before, bad, added, same));
    bad = after;
    bad.nodes[1] = bad.nodes[0];
    assert(!additions(before, bad, added, same));
    bad = after;
    bad.nodes.back().id = 300;
    assert(!additions(before, bad, added, same));
    added[0] = added[1];
    assert(!additions(before, after, added, same));
}
}  // namespace

int main() {
    positions();
    readback();
    payload_invariants();
    std::puts("Checked 1/16/17/128 ordered copies, shuffled readback, duplicate and missing IDs, unchanged peers, gain, attributes, and fades.");
}
