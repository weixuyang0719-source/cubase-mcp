#pragma once
#include <cstdio>
#include <cstring>

namespace p0_insert_slots {

enum class Action { Inspect, Bypass, Retain, Undo };
enum class Section { Inserts, Strips };
struct Request {
    unsigned pid = 0;
    unsigned serial = 0;
    unsigned long long root = 0;
    unsigned long long epoch = 0;
    unsigned long long receipt = 0;
    unsigned long long instance = 0;
    char cid[33]{};
    int index = -1;
    bool before = false;
    bool value = false;
    Section section = Section::Inserts;
};

inline bool parse(const char* operation, const char* name, Action action, Request& r) {
    const auto prefix = strlen(name);
    if (!operation || strlen(operation) >= 300 || strncmp(operation, name, prefix) || operation[prefix] != ':') return false;
    const char* body = operation + prefix + 1;
    const bool strip = r.section == Section::Strips;
    const char* scopeFormat = strip ? "expected_pid=%u:expected_root=%llx:track_id=%llx-%u:section=Strips:slot=%d%n"
                                    : "expected_pid=%u:expected_root=%llx:track_id=%llx-%u:slot=%d%n";
    int used = 0;
    if (sscanf(body, scopeFormat, &r.pid, &r.root,
               &r.epoch, &r.serial, &r.index, &used) != 5 || !used || !r.pid || !r.root || !r.epoch ||
        !r.serial || r.index < 0 || r.index > (strip ? 5 : 15)) return false;
    char canonical[200];
    snprintf(canonical, sizeof(canonical), "expected_pid=%u:expected_root=%llx:track_id=%llx-%u%s:slot=%d",
             r.pid, r.root, r.epoch, r.serial, strip ? ":section=Strips" : "", r.index);
    if (size_t(used) != strlen(canonical) || strncmp(body, canonical, size_t(used))) return false;
    body += used;
    if (action == Action::Inspect) return !*body;
    used = 0;
    if (action == Action::Retain || action == Action::Undo) {
        if (sscanf(body, ":receipt=%llu%n", &r.receipt, &used) != 1 || !r.receipt || !used || body[used]) return false;
        snprintf(canonical, sizeof(canonical), ":receipt=%llu", r.receipt);
        return !strcmp(body, canonical);
    }
    unsigned before = 2, value = 2;
    if (sscanf_s(body, ":expected_cid=%32[0-9A-Fa-f]:expected_instance=%llx:expected_bypass=%u:bypass=%u%n",
                 r.cid, unsigned(sizeof(r.cid)), &r.instance, &before, &value, &used) != 4 || !used || body[used] ||
        strlen(r.cid) != 32 || !r.instance || before > 1 || value > 1) return false;
    snprintf(canonical, sizeof(canonical), ":expected_cid=%s:expected_instance=%llx:expected_bypass=%u:bypass=%u",
             r.cid, r.instance, before, value);
    r.before = before != 0;
    r.value = value != 0;
    return !strcmp(body, canonical);
}

inline bool sameScope(const Request& a, const Request& b) {
    return a.pid == b.pid && a.root == b.root && a.epoch == b.epoch && a.serial == b.serial &&
           a.index == b.index && a.section == b.section;
}

} // namespace p0_insert_slots
