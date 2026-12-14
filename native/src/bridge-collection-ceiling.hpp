#pragma once
// Build 44 (R25, owner rule "the bridge's limits must not exceed Cubase's own"): the fixed small caps on what a
// project may hold (graph nodes, children per track, nesting depth, Mixer channels, MIDI Parts walked) are replaced
// by ONE named memory-safety ceiling per kind, far above any real project. Nothing here is a project-content
// limit: a project below these numbers is never refused for its size. A count read from the host above a ceiling
// is treated as a corrupt/garbage read (memory safety), and the refusal names the ceiling.
// Cycles and repeated identities are still caught by identity checks (hash sets), not by counts.
#include <cstddef>
namespace bridge_ceiling {
// Project graph nodes in one capture/walk (tracks, folders, Audio events, MIDI Parts, markers...): 4,194,304.
constexpr size_t kProjectNodes = size_t(1) << 22;
// Children enumerated under one node (events on one track, markers on the marker track): 4,194,304.
constexpr size_t kChildrenPerNode = size_t(1) << 22;
// Nesting depth (folder in folder ...). Bounds recursion (stack safety), not project content: 64.
constexpr unsigned kNestingDepth = 64;
// Mixer channels in the MixConsole channel directory: 65,536.
constexpr int kMixerChannels = 1 << 16;
// Build 45: MIDI events (notes, CC, other) in ONE Part snapshot: 1,048,576. Was 512 (fixed stack arrays).
constexpr int kMidiEventsPerPart = 1 << 20;
// Build 45: items in ONE request (note batch, inserts, erase, selection rows, tracks to create...): 1,048,576.
// Was 32..128 per family. A request that large is still one host edit and one History entry.
constexpr int kRequestItems = 1 << 20;
// Build 45: bytes of one wire operation (the mailbox request): 64 MiB. Was 8,192 for most ops, 1 MiB for a few.
constexpr size_t kWireBytes = size_t(64) << 20;
}
#define BRIDGE_CEILING_MIDI_EVENTS_TEXT "1048576"
#define BRIDGE_CEILING_REQUEST_ITEMS_TEXT "1048576"
#define BRIDGE_CEILING_WIRE_BYTES_TEXT "67108864"
#define BRIDGE_CEILING_NODES_TEXT "4194304"
#define BRIDGE_CEILING_CHILDREN_TEXT "4194304"
#define BRIDGE_CEILING_DEPTH_TEXT "64"
#define BRIDGE_CEILING_CHANNELS_TEXT "65536"
