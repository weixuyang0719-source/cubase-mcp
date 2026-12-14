#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace mixer_field_cas {

enum class Domain { Switch, Normalized, SendPosition, AutomationWrite };
struct Field {
    const char* name;
    const char* key;
    Domain domain;
    bool send;
};

static constexpr Field fields[] = {
    {"mute", "mute", Domain::Switch, false},
    {"solo", "solo", Domain::Switch, false},
    {"pan", "panner:panX", Domain::Normalized, false},
    {"volume_raw", "volume", Domain::Normalized, false}, // exact captured fader, including -infinity
    {"send_on", "Sends[%d]:on", Domain::Switch, true},
    {"send_pan", "Sends[%d]:panner:panX", Domain::Normalized, true},
    {"recordEnable", "recordEnable", Domain::Switch, false},
    {"monitor", "monitor", Domain::Switch, false},
    {"readEnable", "readEnable", Domain::Switch, false},
    {"writeEnable", "writeEnable", Domain::AutomationWrite, false},
    {"send_pre", "Sends[%d]:prePost", Domain::SendPosition, true},
    {"preGain", "inputGain", Domain::Normalized, false},
    {"phaseInvert", "inputPhase", Domain::Switch, false},
    {"preLowCut", "InputFilter:lowCutFreq", Domain::Normalized, false},
    {"preHighCut", "InputFilter:highCutFreq", Domain::Normalized, false},
    {"preLowCutOn", "InputFilter:lowCutOn", Domain::Switch, false},
    {"preHighCutOn", "InputFilter:highCutOn", Domain::Switch, false},
};

struct Request {
    unsigned pid = 0, serial = 0;
    unsigned long long root = 0, epoch = 0;
    char field[32]{};
    int slot = 0;
    float expected = 0, value = 0;
    int expectedRead = -1;
    unsigned long long expectedSolo = 0;
    bool inspect = false;
    const Field* definition = nullptr;
};

inline bool switchValue(float value) { return value == 0.0f || value == 1.0f; }

// Changes to unrelated mutes and faders must not invalidate the guard on a batch of mutes.
// Compare serials and both solo switches in census order. Missing controls and off differ.
struct SoloContext {
    unsigned long long token = 14695981039346656037ULL;
    void append(unsigned long long v) { token = (token ^ v) * 1099511628211ULL; }
    void addChannel(unsigned serial) { append(serial); }
    void addSwitch(bool available, float v) {
        append(!available ? 2 : !switchValue(v) ? 3 : v == 1.0f ? 1 : 0);
    }
    unsigned long long value() const { return token ? token : 1; }
};

inline bool parse(const char* op, Request& r) {
    constexpr char readPrefix[] = "inspect_mixer_field_raw:";
    constexpr char writePrefix[] = "set_mixer_field_raw:";
    if (!op || strlen(op) > 512) return false;
    r.inspect = !strncmp(op, readPrefix, sizeof(readPrefix) - 1);
    if (!r.inspect && strncmp(op, writePrefix, sizeof(writePrefix) - 1)) return false;
    const char* scope = op + (r.inspect ? sizeof(readPrefix) : sizeof(writePrefix)) - 1;
    int scopeEnd = 0, used = 0;
    char rootName[24]{};
    if (sscanf_s(scope, "expected_pid=%u:%23[^=]=%llx:track_id=%llx-%u%n",
                 &r.pid, rootName, (unsigned)sizeof(rootName), &r.root, &r.epoch, &r.serial, &scopeEnd) != 5 ||
        !scopeEnd || !r.pid || !r.root || !r.epoch || !r.serial ||
        (strcmp(rootName, "expected_root") && strcmp(rootName, "expected_active_root"))) return false;
    char canonical[160];
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:%s=%llx:track_id=%llx-%u",
             r.pid, rootName, r.root, r.epoch, r.serial);
    if (size_t(scopeEnd) != strlen(canonical) || strncmp(scope, canonical, size_t(scopeEnd))) return false;
    const char* body = scope + scopeEnd;
    if (sscanf_s(body, ":field=%31[^:]:send_slot=%d%n", r.field, (unsigned)sizeof(r.field), &r.slot, &used) != 2 ||
        !used) return false;
    snprintf(canonical, sizeof(canonical), ":field=%s:send_slot=%d", r.field, r.slot);
    if (size_t(used) != strlen(canonical) || strncmp(body, canonical, size_t(used))) return false;

    r.definition = nullptr;
    for (const auto& field : fields) {
        if (!strcmp(field.name, r.field)) { r.definition = &field; break; }
    }
    if (!r.definition || (r.definition->send ? r.slot < 0 || r.slot > 7 : r.slot != 0)) return false;
    const char* edit = body + used;
    if (r.inspect) return !*edit;
    used = 0;
    if (sscanf_s(edit, ":expected_raw=%f:value=%f%n", &r.expected, &r.value, &used) != 2 || !used ||
        !std::isfinite(r.expected) || !std::isfinite(r.value)) return false;
    const auto domain = r.definition->domain;
    if (domain == Domain::AutomationWrite) {
        const char* read = edit + used;
        constexpr char expectedReadKey[] = ":expected_read=";
        if (strncmp(read, expectedReadKey, sizeof(expectedReadKey) - 1)) return false;
        read += sizeof(expectedReadKey) - 1;
        if ((*read != '0' && *read != '1') || read[1]) return false;
        r.expectedRead = *read - '0';
        if (r.expected == 1.0f && r.expectedRead != 1) return false;
    } else if (edit[used]) {
        const char* suffix = edit + used;
        constexpr char prefix[] = ":expected_solo=";
        if (strcmp(r.field, "mute") || strncmp(suffix, prefix, sizeof(prefix) - 1)) return false;
        suffix += sizeof(prefix) - 1;
        if (strlen(suffix) != 16 || strspn(suffix, "0123456789abcdef") != 16 ||
            sscanf_s(suffix, "%llx", &r.expectedSolo) != 1 || !r.expectedSolo) return false;
    }

    return domain == Domain::Normalized ?
        r.expected >= 0 && r.expected <= 1 && r.value >= 0 && r.value <= 1 :
        switchValue(r.expected) && switchValue(r.value);
}

inline void key(const Request& r, char (&out)[64]) {
    if (r.definition->send) sprintf_s(out, r.definition->key, r.slot);
    else strcpy_s(out, r.definition->key);
}

inline bool isAutomationWrite(const Request& r) {
    return r.definition && r.definition->domain == Domain::AutomationWrite;
}

inline bool automationGuard(const Request& r, float write, float read, bool after) {
    if (!isAutomationWrite(r)) return write == 0.0f;
    return write == (after ? r.value : r.expected) &&
           read == (after && r.value == 1.0f ? 1.0f : static_cast<float>(r.expectedRead));
}

inline const char* sendPosition(float value) {
    return value == 1.0f ? "pre_fader" : value == 0.0f ? "post_fader" : nullptr;
}

// All pre-submit conditions are supplied from the same native callback.
template<class Ops>bool guardedSubmit(Ops& ops, const Request& r) {
    if (!ops.pendingClear() || !ops.identity() || !ops.current() || ops.raw() != r.expected) return false;
    ops.begin();
    ops.set(r.value);
    ops.end();
    return true;
}

} // namespace mixer_field_cas
