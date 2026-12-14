#pragma once
#include "p0_insert_slots_core.hpp"

namespace p0_insert_power {

enum class Action { Inspect, Set, Retain, Undo };
using Request = p0_insert_slots::Request;

inline bool parse(const char* operation, const char* name, Action action, Request& req) {
    using ExistingAction = p0_insert_slots::Action;
    if (action != Action::Set) {
        const auto selector = action == Action::Inspect ? ExistingAction::Inspect :
                              action == Action::Retain ? ExistingAction::Retain : ExistingAction::Undo;
        return p0_insert_slots::parse(operation, name, selector, req);
    }

    char scope[200]{};
    if (!operation || strlen(operation) >= 285) return false;
    const char* values = strstr(operation, ":expected_cid=");
    if (!values || size_t(values - operation) >= sizeof(scope)) return false;
    memcpy(scope, operation, size_t(values - operation));
    if (!p0_insert_slots::parse(scope, name, ExistingAction::Inspect, req)) return false;

    unsigned before = 2, after = 2;
    int used = 0;
    if (sscanf_s(values, ":expected_cid=%32[0-9A-Fa-f]:expected_instance=%llx:expected_power=%u:power=%u%n",
                 req.cid, unsigned(sizeof(req.cid)), &req.instance, &before, &after, &used) != 4 ||
        !used || values[used] || strlen(req.cid) != 32 || !req.instance || before > 1 || after > 1) return false;
    char expected[140]{};
    snprintf(expected, sizeof(expected), ":expected_cid=%s:expected_instance=%llx:expected_power=%u:power=%u",
             req.cid, req.instance, before, after);
    if (strcmp(values, expected)) return false;
    req.before = before == 1;
    req.value = after == 1;
    return true;
}

} // namespace p0_insert_power
