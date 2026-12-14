#pragma once
#include "p0_channel_automation_core.hpp"
#include "automation_point_transaction_core.hpp"
#include "automation_point_wire.hpp"

namespace p0_channel_automation {

inline bool gainParameter(const Parameter& parameter) {
    return parameter.family == ParameterFamily::Send || parameter.key == 0x401;
}

// Ordinary channel storage domain, qualified by stock Pencil samples.
enum class PointValueUnit { None, LinearGain, PanNormalized, MuteBinary };
inline PointValueUnit pointValueUnit(const Parameter& p) {
    if (gainParameter(p)) return PointValueUnit::LinearGain;
    if (p.family == ParameterFamily::Panner && p.key == 0x1069) return PointValueUnit::PanNormalized;
    if (p.family == ParameterFamily::Channel && p.key == 0x403) return PointValueUnit::MuteBinary;
    return PointValueUnit::None;
}
inline const char* pointValueUnitName(PointValueUnit u) {
    switch (u) {
    case PointValueUnit::LinearGain: return "linear_gain";
    case PointValueUnit::PanNormalized: return "pan_normalized";
    case PointValueUnit::MuteBinary: return "mute_binary";
    default: return "none";
    }
}
inline bool encodeStockPointValue(PointValueUnit u, double value, float& raw) {
    if (!std::isfinite(value) || value < 0 || value > 1) return false;
    if (u != PointValueUnit::PanNormalized &&
        (u != PointValueUnit::MuteBinary || (value != 0 && value != 1))) return false;
    raw = value == 0 ? 0.0f : static_cast<float>(value);
    return true;
}

inline bool writesPointValue(int action) { return action == 1 || action == 2 || action == 4; }

struct PointRequest {
    Scope scope;
    ApxRequest edit;
    PointValueUnit valueUnit = PointValueUnit::None;
    uintptr_t lane = 0;
    uint64_t frame = 0;
};

inline bool scopePrefix(const char* wire, const char* suffix, Scope& scope) {
    if (!wire || !suffix || suffix < wire || (suffix - wire) > 144) return false;
    return parseScope(std::string(wire, suffix).c_str(), scope);
}

inline bool parsePointEdits(const char* wire, PointRequest& output) {
    if (!wire || strlen(wire) > size_t(bridge_ceiling::kWireBytes)) return false;   // build 52.1 (was 8,192)
    const char* tail = strstr(wire, ":expected_owner=");
    PointRequest request;
    if (!scopePrefix(wire, tail, request.scope)) return false;
    unsigned long long owner = 0, lane = 0, frame = 0;
    char units[16]{};
    int used = 0;
    if (std::sscanf(tail, ":expected_owner=%llx:expected_lane=%llx:expected_frame=%llx:"
                         "time_unit=project_canonical_seconds:value_unit=%15[a-z_]:edits=%n",
                    &owner, &lane, &frame, units, &used) != 4 || !used || !owner || !lane || !frame) return false;
    const auto declared = pointValueUnit(request.scope.parameter);
    if (strcmp(units, pointValueUnitName(declared))) {
        // Legacy move/delete-only clients used "none" for these two keys.
        if (strcmp(units, "none") || (declared != PointValueUnit::PanNormalized &&
                                      declared != PointValueUnit::MuteBinary)) return false;
    } else request.valueUnit = declared;
    const char* unit = pointValueUnitName(request.valueUnit);
    char canonical[192]{};
    if (std::snprintf(canonical, sizeof(canonical),
                      ":expected_owner=%llx:expected_lane=%llx:expected_frame=%llx:"
                      "time_unit=project_canonical_seconds:value_unit=%s:edits=", owner, lane, frame, unit) != used ||
         compat_pins::compare(tail, canonical, used)) return false;

    const auto rows = apxSplit(tail + used, '|');
    if (rows.empty() || rows.size() > size_t(bridge_ceiling::kRequestItems)) return false;   // build 52.1 (was 32); slots are vectors (R91)
    request.lane = uintptr_t(lane);
    request.frame = uint64_t(frame);
    request.edit.expectedPid = request.scope.pid;
    request.edit.expectedProject = request.scope.root;
    request.edit.expectedOwner = uintptr_t(owner);
    for (const auto& row : rows) {
        const auto fields = apxSplit(row, ',');
        if (fields.size() != 4) return false;
        uint64_t action = 0, id = 0;
        ApxSpec edit;
        if (!apxUnsignedToken(fields[0], 10, 5, action) || action < 1 ||
            !apxUnsignedToken(fields[1], 16, UINTPTR_MAX, id) || !apxDoubleToken(fields[2], edit.time) ||
            !apxDoubleToken(fields[3], edit.linearGain)) return false;
        edit.action = int(action);
        edit.id = uintptr_t(id);
        if (writesPointValue(edit.action) && request.valueUnit != PointValueUnit::LinearGain) {
            float raw = 0;
            if (!encodeStockPointValue(request.valueUnit, edit.linearGain, raw)) return false;
        }
        request.edit.edits.push_back(edit);
    }
    if (apxValidate(request.edit)) return false;
    output = std::move(request);
    return true;
}

struct PointReceiptRequest {
    Scope scope;
    uint64_t number = 0;
};

inline bool parsePointReceipt(const char* wire, PointReceiptRequest& output) {
    if (!wire || strlen(wire) > 174) return false;
    constexpr char marker[] = ":receipt=";
    const auto tail = strstr(wire, marker);
    PointReceiptRequest result;
    if (!scopePrefix(wire, tail, result.scope) ||
        !apxUnsignedToken(tail + sizeof(marker)-1, 10, UINT64_MAX, result.number) ||
        !result.number) return false;
    output = result;
    return true;
}

} // namespace p0_channel_automation
