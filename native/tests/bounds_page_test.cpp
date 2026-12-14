// Standalone C++17 test. No Cubase objects, system paths or project fixtures.
#include "audio-bound-page.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>
#include <string>

namespace {
using namespace audio_bound_page;
using Path = std::vector<int>;

#define CHECK(test) do { if (!(test)) { \
    std::cerr << "FAIL line " << __LINE__ << ": " << #test << '\n'; \
    std::exit(EXIT_FAILURE); \
} } while (false)

const std::string prefix = "expected_pid=42:expected_root=abc:";
const std::string bounds = prefix + "bounds=";

std::string hex_id(uintptr_t id) {
    std::ostringstream os;
    os << std::hex << id;
    return os.str();
}

Page decode(const std::string& wire) {
    Page page;
    CHECK(parse(wire, page));
    CHECK(page.pid == 42 && page.root == 0xabc && !page.keys.empty());
    return page;
}

void reject(const std::string& wire) {
    Page page;
    CHECK(!parse(wire, page));
}

Span all(const Page& page) {
    return {page.keys.data(), page.keys.data() + page.keys.size()};
}

void syntax() {
    const auto top = std::numeric_limits<uintptr_t>::max();
    const auto placement = decode(prefix + "placement=0.0@a@" + hex_id(top));
    CHECK(placement.placement && placement.keys.size() == 1);
    const auto& k = placement.keys.front();
    CHECK(k.id == top && k.track == 10 && k.path == Path({0, 0}));

    const auto cap = bridge_ceiling::kChildrenPerNode;
    const auto last = decode(bounds + "0." + std::to_string(cap - 1) + "@1@2");
    CHECK(size_t(last.keys.front().path.back()) == cap - 1);
    reject(bounds + "0." + std::to_string(cap) + "@1@2");
    reject(bounds + "0.1@1@" + hex_id(top) + "0");

    for (const auto& body : {"", " ", "0@a@1", ".1@a@1", "0.@a@1", "0..1@a@1",
                             "0.+1@a@1", "01.1@a@1", "0.01@a@1", "0.-1@a@1",
                             "0.1@0@1", "0.1@a@0", "0.1@0a@1", "0.1@a@01",
                             "0.1@A@1", "0.1@a@AB", "0.1@a@0x1", "0.1@a@",
                             "0.1@a", "0.1@@1", "0.1@a@1,", "0.1@a@1 ",
                             "0.1@a@1:other", "0.1@a@1,1.1@b@1", // same ID
                             "0.1@a@1,0.1@b@2",                 // same path
                             "0.1.9@a@1,0.1@b@2",               // path prefix
                             "0.1@a@1,0.1.2@b@2"}) {
        reject(bounds + body);
    }
    reject(bounds + "0.1@a@1" + '\0' + "junk");
    reject("expected_pid=0:expected_root=abc:bounds=0.1@a@1");
    reject("expected_pid=42:expected_root=0:bounds=0.1@a@1");
    reject(prefix + "placement=0.1@a@1,1.2@b@2");
    reject(prefix + "other=0.1@a@1");

    std::string path = "0";
    for (unsigned i = 1; i < bridge_ceiling::kNestingDepth; ++i) path += ".0";
    const auto deep = decode(bounds + path + "@a@1");
    auto span = all(deep);
    for (unsigned depth = 0; depth < bridge_ceiling::kNestingDepth; ++depth) {
        CHECK(!span.done() && !span.leaf(depth));
        span = span.child(depth, 0);
    }
    CHECK(span.leaf(bridge_ceiling::kNestingDepth));
    reject(bounds + path + ".0@a@1");
}

void nested() {
    const auto page = decode(bounds + "10.2@a@4,2.3.10.2@b@3,2.3.2.7@c@2,2.3.2.0@c@1");
    CHECK(!page.placement && page.keys.size() == 4);
    for (size_t i = 0; i < page.keys.size(); ++i) CHECK(page.keys[i].id == i + 1);

    auto root = all(page);
    CHECK(!root.leaf(0) && root.child(0, 0).done());
    auto folder = root.child(0, 2);
    CHECK(!folder.done() && folder.child(1, 2).done());
    auto sub = folder.child(1, 3);
    CHECK(folder.done());
    auto track = sub.child(2, 2);
    const auto head = track.child(3, 0);
    CHECK(head.leaf(4) && head.first->id == 1 && head.first->track == 0xc);
    CHECK(track.child(3, 4).done() && !track.done());
    const auto tail = track.child(3, 7);
    CHECK(tail.leaf(4) && tail.first->id == 2 && track.done());
    auto other = sub.child(2, 10);
    CHECK(sub.done() && other.child(3, 2).leaf(4) && other.done());
    auto outside = root.child(0, 10);
    CHECK(root.done() && outside.child(1, 2).leaf(2) && outside.done());
    CHECK(root.child(0, 11).done() && !root.leaf(0));
    // Traversing one snapshot must not consume the next one.
    CHECK(!all(page).child(0, 2).done());
}

void check_page(const std::vector<int>& requested) {
    std::string wire = bounds;
    std::set<int> expected;
    for (const auto i : requested) {
        if (!expected.empty()) wire += ',';
        CHECK(expected.insert(i).second);
        wire += "3." + std::to_string(i) + "@f@" + hex_id(uintptr_t(0x1000 + i));
    }
    const auto page = decode(wire);
    CHECK(page.keys.size() == expected.size());
    for (int round = 0; round < 2; ++round) {
        auto root = all(page);
        auto track = root.child(0, 3);
        CHECK(root.done());
        std::set<int> deep_reads;
        int cursor = 0;
        for (; cursor < 1200 && !track.done(); ++cursor) {
            const auto slot = track.child(1, cursor);
            if (slot.done()) continue;
            CHECK(slot.leaf(2) && slot.last - slot.first == 1);
            CHECK(slot.first->id == uintptr_t(0x1000 + cursor) && slot.first->track == 0xf);
            deep_reads.insert(cursor);
        }
        CHECK(track.done() && cursor == *expected.rbegin() + 1 && deep_reads == expected);
    }
}

void pages() {
    std::vector<int> items(1200);
    std::iota(items.begin(), items.end(), 0);
    check_page({0});
    check_page({1199});
    check_page({1199, 6, 512, 513, 17, 0, 33, 999});
    for (size_t offset = 0; offset < items.size(); offset += 128) {
        const auto end = std::min(items.size(), offset + 128);
        std::vector<int> window(items.begin() + offset, items.begin() + end);
        std::reverse(window.begin(), window.end());
        check_page(window);
    }
    check_page(items);
    const auto missing = decode(bounds + "3.1200@f@a");
    auto remaining = all(missing).child(0, 3);
    for (int i = 0; i < 1200; ++i) CHECK(remaining.child(1, i).done());
    CHECK(!remaining.done()); // stale path beyond the iterator must stay unresolved
}

void reuse() {
    Page page;
    CHECK(parse(bounds + "1.1@a@1", page));
    CHECK(parse(prefix + "placement=2.2@b@2", page));
    CHECK(page.placement && page.keys.size() == 1 && page.keys.front().id == 2);
    CHECK(!parse(bounds + "0.1@c@3,invalid", page));
    CHECK(parse(bounds + "0.2@c@4", page));
    CHECK(!page.placement && page.keys.size() == 1 && page.keys.front().id == 4);
}
} // namespace

int main() {
    syntax();
    nested();
    pages();
    reuse();
    std::cout << "PASS bounds syntax, nesting, first/last/sparse pages, 1200 events, reuse\n";
}
