#pragma once

// Included inside p0_tempo, after the shared Snapshot and EditPlan definitions.
static bool membershipEffect(const TempoNativeFrame& before, const TempoNativeFrame& after, const EditPlan& plan) {
    const bool adding = plan.membership == MembershipDelta::Add;
    if (plan.membership == MembershipDelta::None || !before.complete || !after.complete
            || before.owner != after.owner || before.count <= 0 || after.count <= 0
            || before.count > TEMPO_MAP_NODE_CAP || after.count > TEMPO_MAP_NODE_CAP
            || after.count != before.count + (adding ? 1 : -1)
            || plan.node <= 0 || plan.node >= (adding ? after.count : before.count)) return false;

    for (int i = 0; i < after.count; ++i) {
        const auto& actual = after.nodes[i];
        if (!actual.validPayload) return false;
        if (adding && i == plan.node) {
            const float wanted = spb(plan.bpm);
            uint32_t bits = 0;
            memcpy(&bits, &wanted, sizeof(bits));
            if (!plan.inserted || actual.primary != plan.inserted || actual.generic != plan.inserted + 0x20
                    || actual.positionNative != plan.tick || actual.spbBits != bits || actual.curveType != plan.curveType) return false;
            continue;
        }

        const int source = adding ? i - (i > plan.node) : i + (i >= plan.node);
        const auto& original = before.nodes[source];
        if (!original.validPayload || actual.primary != original.primary || actual.generic != original.generic
                || actual.positionNative != original.positionNative || actual.spbBits != original.spbBits
                || actual.curveType != original.curveType || actual.unknown4cRaw != original.unknown4cRaw) return false;
    }
    return true;
}

