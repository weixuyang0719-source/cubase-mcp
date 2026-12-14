#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace p0_headless_wav_import {
enum class Action { Import, Retain, Undo, Reconcile };

struct Scope { uint32_t pid = 0; uintptr_t root = 0; };
struct Request : Scope {
    uintptr_t track = 0;
    std::string sourceHex;
    double position = 0;
    bool copy = false, rate = false, depth = false;
};
struct Control : Scope { uint64_t receipt = 0; };
template <class T>
static bool number(std::string_view in, T& out, int base = 10) {
    if (in.empty()) return false;
    auto r = std::from_chars(in.data(), in.data() + in.size(), out, base);
    return r.ec == std::errc{} && r.ptr == in.data() + in.size() && out != 0;
}
static bool field(std::string_view& in, std::string_view key, std::string_view& out, bool last = false) {
    if (in.substr(0, key.size()) != key) return false;
    in.remove_prefix(key.size());
    const auto end = in.find(':');
    if ((end == in.npos) != last) return false;
    out = in.substr(0, end);
    in.remove_prefix(last ? in.size() : end + 1);
    return !out.empty();
}
static bool scope(std::string_view& in, Scope& op) {
    std::string_view value;
    return field(in, "expected_pid=", value) && number(value, op.pid) &&
        field(in, "expected_root=", value) && number(value, op.root, 16);
}
static bool policy(std::string_view in, bool& out) {
    if (in == "0") { out = false; return true; }
    if (in == "1") { out = true; return true; }
    return false;
}
static bool seconds(std::string_view in, double& out) {
    if (in.empty() || in.size() > 48 || in.front() < '0' || in.front() > '9') return false;
    auto r = std::from_chars(in.data(), in.data() + in.size(), out, std::chars_format::general);
    return r.ec == std::errc{} && r.ptr == in.data() + in.size() &&
        std::isfinite(out) && out >= 0.0;
}
static bool parse(std::string_view in, Request& op) {
    std::string_view value;
    if (in.size() > 3960 || !scope(in, op) ||
        !field(in, "source_path_utf8_hex=", value) || value.size() < 14 ||
        value.size() > 3760 || (value.size() & 1) ||
        value.find_first_not_of("0123456789abcdefABCDEF") != value.npos) return false;
    op.sourceHex.assign(value);
    return field(in, "track_ref=", value) && number(value, op.track, 16) &&
        field(in, "position_seconds=", value) && seconds(value, op.position) &&
        field(in, "copy_to_project_audio=", value) && policy(value, op.copy) &&
        field(in, "convert_sample_rate=", value) && policy(value, op.rate) &&
        field(in, "convert_bit_depth=", value, true) && policy(value, op.depth);
}
static bool parse(std::string_view in, Control& op) {
    std::string_view value;
    return in.size() < 128 && scope(in, op) &&
        field(in, "receipt_id=", value, true) && number(value, op.receipt);
}
static bool matchesSeconds(double got, double expected, uint32_t rate) {
    // Project context may quantize a position to the nearest sample, but never
    // allow a grid snap or a time-unit mixup to count as success.
    if (!(rate && std::isfinite(got) && std::isfinite(expected))) return false;
    const double epsilon = std::abs(expected) * 4 * std::numeric_limits<double>::epsilon();
    return std::abs(got - expected) <= 0.5 / static_cast<double>(rate) + epsilon;
}
}

