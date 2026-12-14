#pragma once
// D91. No arbitrary command, window input, parameter mutation or automatic replay.
// UI thread only. The reply describes command delivery, never a successful import.
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace track_preset_job {
using Id = unsigned long long;
enum class Action { Open, Create };
enum class Phase { Idle, Queued, Running, Returned, NotSubmitted };
struct Request {
    Action action = Action::Open;
    unsigned pid = 0;
    uintptr_t root = 0, hwnd = 0, medium = 0;
    std::string path; // exact, lower-case UTF-16LE bytes from MediaBay
};
struct Job {
    Request request;
    Id id = 0;
    Phase phase = Phase::Idle;
    uintptr_t active = 0;
    bool attempted = false, resultKnown = false, stateKnown = false;
    int result = 0, commandState = 0;
    const char* error = nullptr;
    bool busy() const { return phase == Phase::Queued || phase == Phase::Running; }
};
inline const char* command(Action action) {
    return action == Action::Open ? "Open MediaBay" : "Create Track";
}
inline const char* name(Phase phase) {
    switch (phase) {
        case Phase::Queued: return "queued";
        case Phase::Running: return "running";
        case Phase::Returned: return "returned";
        case Phase::NotSubmitted: return "not_submitted";
        default: return "idle";
    }
}
inline bool take(std::string_view& s, std::string_view prefix) {
    if (s.substr(0, prefix.size()) != prefix) return false;
    s.remove_prefix(prefix.size());
    return true;
}
inline unsigned digit(char c) {
    if (c >= '0' && c <= '9') return unsigned(c - '0');
    return c >= 'a' && c <= 'f' ? 10u + unsigned(c - 'a') : 16u;
}
template<class T>
inline bool number(std::string_view& s, const char* prefix, unsigned base, T& out) {
    if (!take(s, prefix) || s.empty() || s.front() == '0') return false;
    out = 0;
    while (!s.empty() && s.front() != ':') {
        const unsigned d = digit(s.front());
        if (d >= base || out > (T(-1) - d) / base) return false;
        out = T(out * base + d);
        s.remove_prefix(1);
    }
    return out != 0;
}
inline bool presetPath(std::string_view path) {
    // Match the selected-path reader: absolute native path only. The next step
    // compares every byte with the actual single, stable Medium selection.
    constexpr std::string_view suffix = ".trackpreset";
    if (path.size() % 4 || path.size() / 4 < 3 + suffix.size()) return false;
    for (char c : path) if (digit(c) > 15) return false;
    auto unit = [&](size_t n) {
        const auto a = path.substr(n * 4, 4);
        return (digit(a[0]) << 4) | digit(a[1]) | (digit(a[2]) << 12) | (digit(a[3]) << 8);
    };
    const unsigned letter = unit(0) | 32;
    if (letter < 'a' || letter > 'z' || unit(1) != ':' || (unit(2) != '\\' && unit(2) != '/')) return false;
    const size_t n = path.size()/4;
    for (size_t i = 0; i < suffix.size(); ++i) {
        const unsigned c = unit(n - suffix.size() + i);
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != unsigned(suffix[i])) return false;
    }
    return true;
}
inline bool parse(const char* wire, Request& r) {
    if (!wire) return false;
    std::string_view s(wire);
    r = {};
    if (take(s, "action=create")) r.action = Action::Create;
    else if (!take(s, "action=open")) return false;
    if (!number(s, ":expected_pid=", 10, r.pid) || !number(s, ":expected_root=", 16, r.root)) return false;
    if (r.action == Action::Open) return s.empty();
    if (!number(s, ":hwnd=", 16, r.hwnd) || !number(s, ":expected_medium=", 16, r.medium) ||
        !take(s, ":expected_path_utf16le=") || !presetPath(s)) return false;
    r.path.assign(s);
    return true;
}
inline bool inspect(const char* wire, unsigned pid, const Job& job) {
    if (!wire || !job.id) return false;
    unsigned expected = 0;
    Id id = 0;
    std::string_view s(wire);
    return number(s, "expected_pid=", 10, expected) && expected == pid && expected == job.request.pid &&
           number(s, ":job_id=", 10, id) && s.empty() && id == job.id;
}
inline void finishError(Job& job, const char* reason) {
    // Once dispatch started the outcome may be unknown, never "not submitted".
    job.phase = job.attempted ? Phase::Returned : Phase::NotSubmitted;
    job.error = reason;
}
template<class Post>
inline const char* submit(Job& job, Id id, Request r, unsigned pid, uintptr_t active, Post post) {
    if (job.busy()) return "track_preset_job_in_flight";
    if (!id || id == job.id) return "track_preset_job_id_reused";
    if (pid != r.pid) return "expected_pid_mismatch";
    if (!active || (r.action == Action::Create && active != r.hwnd)) return "track_preset_window_not_active";
    job = {};
    job.id = id;
    job.request = std::move(r);
    job.active = active;
    job.phase = Phase::Queued;
    if (!post(id)) finishError(job, "track_preset_message_not_queued");
    return nullptr;
}
template<class Host>
inline void execute(Job& job, Id message, Host& host) {
    if (job.phase != Phase::Queued || message != job.id) return;
    job.phase = Phase::Running;
    const auto& r = job.request;
    const char* verb = command(r.action);
    if (auto error = host.check(r, job.active)) return finishError(job, error);
    if (auto error = host.service()) return finishError(job, error);
    job.commandState = host.state("Media", verb);
    job.stateKnown = true;
    if (job.commandState != 0) return finishError(job, "media_command_not_enabled");
    // A command query can re-enter the UI. Check context and selection AFTER it.
    if (auto error = host.check(r, job.active)) return finishError(job, error);
    job.attempted = true;
    job.result = host.run("Media", verb);
    job.resultKnown = true;
    job.phase = Phase::Returned;
}
}
