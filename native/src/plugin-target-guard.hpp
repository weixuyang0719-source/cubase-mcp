#pragma once
// D151 (plugin_target_identity_v1): the OPTIONAL expected-target guard of the plug-in write operations.
//
// Why: an Insert write addressed only <channel serial>:<slot>. A client that read the slot's identity in one request
// and wrote in the next could reach whatever instance the user had put into that slot in between. With the guard the
// request itself names the project root, the device node and the edit controller the caller observed, and the native
// handler compares them at the point where it has ALREADY acquired its target, in the same synchronous GUI dispatch
// that performs the write. A difference stops before any setter: nothing is submitted and the reply says so.
//
// The guard is additive. A request without it is parsed and executed exactly as before (old clients keep working);
// an old bridge refuses a guarded request in its own parser before acquiring anything (nothing written), so a new
// client sends the guard only when status advertises "plugin_target_identity_v1":true.
//
// Canonical guard text (lower-case hex without leading zeros, decimal pid, every value non-zero):
//     expected_pid=<dec>:expected_root=<hex>:node=<hex>:controller=<hex>
//   expected_root  raw current project root (currentProjectOwned), the client's Project.root / project_root_token
//   node           standard FUnknown identity of the slot's device node   (node_identity_token)
//   controller     standard FUnknown identity of its official controller  (controller_identity_token)
//
// Where it rides (old forms unchanged):
//   set_plugin_parameter:<epochHex>-<serial>:<slot>:<paramId>:<valueBitsHex>[:<guard>]
//   set_plugin_parameters:<epochHex>-<serial>:<slot>:<entries>[:<guard>]                    (Insert form)
//   resolve_plugin_parameter_display / inspect_plugin_parameter_values:<head>:...[:expected_pid=..][:expected_root=..]
//       [:node=..][:controller=..]            (ordinary name=value fields, any position, all four or none)
//   ensure_plugin_parameter_automation_lane:expected_pid=..:expected_root=..:create_if_missing=N:
//       [node=<hex>:controller=<hex>:]inspect_mixer_automation_parameter_bindings:...
//   The Instrument forms (set_instrument_parameter, set_plugin_parameters:instrument:) already carry these members.
//
// What the tokens are NOT: they are addresses of live objects, not lifecycle tokens. An object destroyed and another
// created at the same address pair (same slot, same project) is indistinguishable here; nothing in this file claims
// otherwise. The guard closes the read-then-write window between two requests; it does not invent a generation id.
//
// This header is pure (no host calls) so its parsing and comparison contract can be compiled and tested offline.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace plugin_target_guard {

static constexpr char capabilityFlag[] = "plugin_target_identity_v1";
// Refusal codes. Every one of them is answered before any setter / create call.
static constexpr char malformed[] = "plugin_target_guard_malformed";
static constexpr char projectChanged[] = "plugin_target_project_changed";
static constexpr char instanceChanged[] = "plugin_target_instance_changed";
static constexpr char notAttempted[] = "not_attempted_plugin_target_changed";

struct Guard {
    bool present = false;
    unsigned long long pid = 0, root = 0, node = 0, controller = 0;
    bool complete() const { return present && pid && root && node && controller; }
};

// Canonical lower-case hex, 1..16 digits, no leading zero, value non-zero.
inline bool hexToken(const char* begin, const char* end, unsigned long long& out) {
    out = 0;
    if (!begin || !end || end <= begin || end - begin > 16 || *begin == '0') return false;
    for (const char* p = begin; p < end; ++p) {
        const char c = *p;
        const unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10) : 99u;
        if (d > 15) return false;
        out = (out << 4) | d;
    }
    return out != 0;
}
// Canonical decimal, 1..10 digits, no leading zero, 1..0xffffffff.
inline bool pidToken(const char* begin, const char* end, unsigned long long& out) {
    out = 0;
    if (!begin || !end || end <= begin || end - begin > 10 || *begin == '0') return false;
    for (const char* p = begin; p < end; ++p) {
        if (*p < '0' || *p > '9') return false;
        out = out * 10 + unsigned(*p - '0');
    }
    return out != 0 && out <= 0xffffffffull;
}

// One name=value member of a guard carried as ordinary fields (the parameter-values wire). Returns 0 when `name` is
// not a guard member, 1 when it was taken, -1 when it is a guard member with a non-canonical value or a duplicate.
inline int field(const std::string& name, const std::string& value, Guard& g, unsigned& seen) {
    // (No local is named `slot`: the bridge's vtable-dispatch template has that name.)
    unsigned bit = 0; unsigned long long* member = nullptr; bool decimal = false;
    if (name == "expected_pid") { bit = 1; member = &g.pid; decimal = true; }
    else if (name == "expected_root") { bit = 2; member = &g.root; }
    else if (name == "node") { bit = 4; member = &g.node; }
    else if (name == "controller") { bit = 8; member = &g.controller; }
    else return 0;
    if (seen & bit) return -1;
    const char* b = value.c_str(); const char* e = b + value.size();
    if (!(decimal ? pidToken(b, e, *member) : hexToken(b, e, *member))) return -1;
    seen |= bit;
    g.present = true;
    return 1;
}
// After all fields: nullptr when the guard is absent or complete, the refusal code when only some members came.
inline const char* fieldsComplete(const Guard& g, unsigned seen) {
    if (!seen) return nullptr;
    return seen == 15 && g.complete() ? nullptr : malformed;
}

// The whole of [text, text+length) must be one canonical guard. nullptr = parsed.
inline const char* parse(const char* text, size_t length, Guard& g) {
    g = Guard{};
    if (!text || !length || length > 120) return malformed;
    static const char* const names[4] = {"expected_pid=", "expected_root=", "node=", "controller="};
    const char* p = text; const char* const end = text + length;
    unsigned long long* const members[4] = {&g.pid, &g.root, &g.node, &g.controller};
    for (int k = 0; k < 4; ++k) {
        const size_t n = strlen(names[k]);
        if (size_t(end - p) < n || strncmp(p, names[k], n)) return malformed;
        p += n;
        const char* stop = p;
        while (stop < end && *stop != ':') ++stop;
        if (!(k == 0 ? pidToken(p, stop, *members[k]) : hexToken(p, stop, *members[k]))) return malformed;
        if (k < 3) { if (stop == end) return malformed; p = stop + 1; }
        else if (stop != end) return malformed;
    }
    g.present = true;
    return nullptr;
}

inline std::string wire(const Guard& g) {
    if (!g.present) return std::string();
    char s[128]{};
    snprintf(s, sizeof(s), "expected_pid=%llu:expected_root=%llx:node=%llx:controller=%llx", g.pid, g.root, g.node, g.controller);
    return s;
}

// Splits "<legacy operation text>[:<guard>]". `head` receives the legacy text (the whole op when no guard rides).
// The guard is recognised only as the LAST four fields, starting at the first ":expected_pid=" of the text; the
// callers (Insert set_plugin_parameter / set_plugin_parameters) have no other field of that name.
// nullptr = fine (guard.present tells whether one came); otherwise the refusal code.
inline const char* splitSuffix(const char* op, std::string& head, Guard& g) {
    g = Guard{}; head.clear();
    if (!op) return malformed;
    const char* at = strstr(op, ":expected_pid=");
    if (!at) {
        // A lone later guard member without expected_pid is a malformed guard, not a legacy request.
        if (strstr(op, ":expected_root=") || strstr(op, ":node=") || strstr(op, ":controller=")) return malformed;
        head = op; return nullptr;
    }
    head.assign(op, size_t(at - op));
    return parse(at + 1, strlen(at + 1), g);
}

// "node=<hex>:controller=<hex>:" in front of the binding wire of ensure_plugin_parameter_automation_lane (pid and
// root are that operation's own head). consumed = bytes taken (0 when the text does not start with "node=").
inline const char* parseNodeControllerPrefix(const char* text, Guard& g, int& consumed) {
    consumed = 0;
    if (!text) return malformed;
    if (strncmp(text, "node=", 5)) return strncmp(text, "controller=", 11) ? nullptr : malformed;
    const char* p = text + 5; const char* stop = strchr(p, ':');
    if (!stop || !hexToken(p, stop, g.node) || strncmp(stop + 1, "controller=", 11)) return malformed;
    p = stop + 12; stop = strchr(p, ':');
    if (!stop || !hexToken(p, stop, g.controller)) return malformed;
    consumed = int(stop + 1 - text);
    return nullptr;
}

// nullptr = the observed target is the expected one.
inline const char* compare(const Guard& g, unsigned long long pid, unsigned long long root,
                           unsigned long long node, unsigned long long controller) {
    if (!g.present) return nullptr;
    if (!g.complete()) return malformed;
    if (g.pid != pid || !root || g.root != root) return projectChanged;
    if (!node || !controller || g.node != node || g.controller != controller) return instanceChanged;
    return nullptr;
}

// Members of a refusal (no braces, trailing comma): the attestation that nothing was submitted plus the original
// evidence, expected and observed. The caller closes the object with its usual ok:false/error writer.
inline void emitRefusalMembers(FILE* f, const Guard& g, unsigned long long pid, unsigned long long root,
                               unsigned long long node, unsigned long long controller) {
    fprintf(f, "\"write_attempted\":false,\"setter_called\":false,\"submitted\":false,\"submit_count\":0,"
               "\"target_guard\":{\"protocol\":\"%s\",\"verified\":false,"
               "\"expected\":{\"pid\":%llu,\"project_root_token\":\"%llx\",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"},"
               "\"observed\":{\"pid\":%llu,\"project_root_token\":\"%llx\",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"},"
               "\"token_kind\":\"live_object_identity_not_a_lifecycle_token\"},",
            capabilityFlag, g.pid, g.root, g.node, g.controller, pid, root, node, controller);
}
// Member of a successful or attempted reply (leading comma): the guard held where the target was acquired.
inline void emitVerifiedMember(FILE* f, const Guard& g, const char* checkedAt) {
    if (!g.present) return;
    fprintf(f, ",\"target_guard\":{\"protocol\":\"%s\",\"verified\":true,\"checked\":\"%s\","
               "\"project_root_token\":\"%llx\",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\","
               "\"token_kind\":\"live_object_identity_not_a_lifecycle_token\"}",
            capabilityFlag, checkedAt, g.root, g.node, g.controller);
}
inline bool isRefusal(const char* error) {
    return error && (!strcmp(error, projectChanged) || !strcmp(error, instanceChanged) || !strcmp(error, malformed));
}

}  // namespace plugin_target_guard
