#pragma once
// Deploy 18: one policy for which plugin scopes the plugin-parameter automation lane/point/curve writers and the
// read-only lane inventory accept, plus the inventory wire grammar. Pure C++ (no host types): compiled into the
// bridge and into instrument_automation_contract_test.cpp.
#include <stdio.h>
#include <string.h>

namespace plugin_automation_section {

// Insert slots 0..15, the single Instrument slot (0, child 0) and (deploy 19) the loaded Channel Strip modules
// ("Strips", slots 0..5, child 0). Measured live on df1d7224: every strip module parameter (EQ bands, Gate,
// Compressor, DeEsser, Magneto, Limiter) resolves through the same controller-access owner and formal relative
// owner collection as an Insert (owner_key_lookup_verified, per-parameter native key), so the same lane engine
// serves them. Discrete strip parameters stay refused by stripPointParameterPolicy / writerEligible.
inline bool writerScope(bool inserts, bool instrument, int slot, int child) {
    if (inserts && instrument) return false;
    if (instrument) return slot == 0 && child == 0;
    if (inserts) return slot >= 0 && slot <= 15 && child == 0;
    return slot >= 0 && slot <= 5 && child == 0;  // Strips
}

inline const char* name(bool inserts, bool instrument) { return instrument ? "Instrument" : inserts ? "Inserts" : "Strips"; }

// inspect_plugin_automation_lanes:expected_pid=<dec>:expected_root=<hex>:track_id=<hex>-<dec>:
//   section=Inserts|Instrument|Strips:slot=<dec>:offset=<dec>:limit=<dec>
//   (canonical spelling only; limit 1..256, offset 0..65536)
struct InventoryWire {
    unsigned pid = 0;
    unsigned long long root = 0, epoch = 0;
    unsigned serial = 0;
    bool instrument = false, strips = false;
    int slot = -1, offset = -1, limit = 0;
    bool inserts() const { return !instrument && !strips; }
};

inline bool parseInventory(const char* text, InventoryWire& out) {
    out = InventoryWire{};
    if (!text || strlen(text) > 400) return false;
    InventoryWire w;
    unsigned long long pid = 0, serial = 0;
    int used = 0;
    if (sscanf(text, "expected_pid=%llu:expected_root=%llx:track_id=%llx-%llu:section=%n", &pid, &w.root, &w.epoch, &serial, &used) != 4 ||
        !used) return false;
    if (!pid || pid > 0xffffffffull || !w.root || !w.epoch || !serial || serial > 0xffffffffull) return false;
    w.pid = (unsigned)pid;
    w.serial = (unsigned)serial;
    const char* rest = text + used;
    if (!strncmp(rest, "Instrument:", 11)) { w.instrument = true; rest += 11; }
    else if (!strncmp(rest, "Inserts:", 8)) { rest += 8; }
    else if (!strncmp(rest, "Strips:", 7)) { w.strips = true; rest += 7; }
    else return false;
    int tail = 0;
    if (sscanf(rest, "slot=%d:offset=%d:limit=%d%n", &w.slot, &w.offset, &w.limit, &tail) != 3 || !tail || rest[tail]) return false;
    if (!writerScope(w.inserts(), w.instrument, w.slot, 0) || w.offset < 0 || w.offset > 65536 || w.limit < 1 || w.limit > 256)
        return false;
    char canonical[420];
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=%s:slot=%d:offset=%d:limit=%d",
             w.pid, w.root, w.epoch, w.serial, name(w.inserts(), w.instrument), w.slot, w.offset, w.limit);
    if (strcmp(canonical, text)) return false;
    out = w;
    return true;
}

// Lane state of one published parameter in the inventory.
enum class LaneState { Present, Absent, NotAutomatable, OwnerKeyUnavailable, Unreadable };
inline const char* laneStateName(LaneState s) {
    switch (s) {
        case LaneState::Present: return "present";
        case LaneState::Absent: return "absent";
        case LaneState::NotAutomatable: return "not_automatable";
        case LaneState::OwnerKeyUnavailable: return "owner_key_unavailable";
        default: return "unreadable";
    }
}
// SDK flags: 1 automatable, 2 read-only, 16 hidden, 1<<15 program change. A lane may exist only for automatable
// parameters (any lane found is reported, whatever its step count); the writers additionally require visible,
// writable, non-program and continuous (step_count 0) parameters: writerEligible.
inline LaneState classify(bool readable, int flags) {
    if (!readable) return LaneState::Unreadable;
    if (!(flags & 1)) return LaneState::NotAutomatable;
    return LaneState::Absent;  // the caller upgrades to Present / OwnerKeyUnavailable after the owner-key lookup
}
inline bool writerEligible(int flags, int stepCount) {
    (void)stepCount;  // Deploy 32: discrete parameters are eligible; the codec's measured checks decide.
    return (flags & 1) && !(flags & (2 | 16 | (1 << 15)));
}

}  // namespace plugin_automation_section
