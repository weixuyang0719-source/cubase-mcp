#pragma once
#include "p0_channel_automation_points_wire.hpp"

namespace p0_channel_automation_curve {

enum class Shape { Linear = 0, Bezier = 1, Step = 2 };
constexpr int shapeOnly = 6; // Local transaction tag. Never dispatched to the ordinary point value/time stager.
struct ShapeSpec {
    Shape shape = Shape::Linear;
    float xyw[3]{};
};
struct Request : ShapeSpec {
    p0_channel_automation::PointRequest point;
};

static const char* shapeName(Shape shape) {
    switch (shape) {
        case Shape::Linear: return "linear";
        case Shape::Step: return "step";
        case Shape::Bezier: return "bezier";
    }
    return nullptr;
}
static int observedKind(const ApxRow& row, uintptr_t image) {
    if (row.shape == 1 && row.shapeVT == image + 0x61cfdc0) {
        if (row.interpolatorVT == image + 0x6668380) return int(Shape::Linear);
        if (row.interpolatorVT == image + 0x66683c0) return int(Shape::Step);
    }
    if (row.shape == 2 && row.shapeVT == image + 0x5f91908 && row.interpolatorVT &&
        std::isfinite(row.xyw[0]) && std::isfinite(row.xyw[1]) && std::isfinite(row.xyw[2]))
        return int(Shape::Bezier);
    return -1;
}
static bool matchesShape(const ApxRow& row, const ShapeSpec& request, uintptr_t image) {
    return observedKind(row, image) == int(request.shape) &&
           (request.shape != Shape::Bezier || ! compat_pins::compare(row.xyw, request.xyw, sizeof(row.xyw)));
}
static bool parseShape(const std::vector<std::string>& fields, size_t first, ShapeSpec& output) {
    if (fields.size() != first + 1 && fields.size() != first + 2) return false;
    ShapeSpec r;
    if (fields[first] == "shape_kind=linear" || fields[first] == "shape_kind=ramp") r.shape = Shape::Linear;
    else if (fields[first] == "shape_kind=step" || fields[first] == "shape_kind=hold") r.shape = Shape::Step;
    else if (fields[first] == "shape_kind=bezier") r.shape = Shape::Bezier;
    else return false;
    if (r.shape == Shape::Bezier) {
        if (fields.size() != first + 2 || fields[first + 1].compare(0, 10, "shape_xyw=")) return false;
        auto values = apxSplit(fields[first + 1].substr(10), ',');
        if (values.size() != 3) return false;
        for (size_t i = 0; i != 3; ++i) {
            double n = 0;
            if (!apxDoubleToken(values[i], n) || n < (i == 2 ? 0.05 : 0.0) ||
                n > (i == 2 ? 20.0 : 1.0)) return false;
            r.xyw[i] = n == 0.0 ? 0.0f : float(n);
        }
    } else if (fields.size() != first + 1) return false;
    output = r;
    return true;
}
static bool parse(const char* input, Request& output) {
    if (!input || strlen(input) > 576) return false;
    Request r;
    const char* tail = strstr(input, ":expected_owner=");
    if (!p0_channel_automation::scopePrefix(input, tail, r.point.scope)) return false;
    auto fields = apxSplit(tail + 1, ':');
    if (fields.size() != 5 && fields.size() != 6) return false;
    const char* keys[] = {"expected_owner=", "expected_lane=", "expected_frame=", "point_id="};
    uint64_t tokens[4]{};
    for (size_t i = 0; i != 4; ++i) {
        const size_t prefix = strlen(keys[i]);
        if (fields[i].compare(0, prefix, keys[i]) ||
            !apxUnsignedToken(fields[i].substr(prefix), 16, i == 2 ? UINT64_MAX : UINTPTR_MAX, tokens[i]) ||
            !tokens[i]) return false;
    }
    if (!parseShape(fields, 4, r)) return false;
    r.point.lane = uintptr_t(tokens[1]);
    r.point.frame = tokens[2];
    r.point.edit.expectedPid = r.point.scope.pid;
    r.point.edit.expectedProject = r.point.scope.root;
    r.point.edit.expectedOwner = uintptr_t(tokens[0]);
    r.point.edit.edits.push_back({shapeOnly, uintptr_t(tokens[3]), 0, 0});
    output = std::move(r);
    return true;
}

} // namespace p0_channel_automation_curve

