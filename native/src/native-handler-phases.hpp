#pragma once
#include <array>
// D148. Bridge-thread-only, bounded handler attribution. No new disk or host calls.
// QPC marks are held until handlerEnd. Reuse the same serialized bytes for the
// response and its matching publication record. Unknown calls produce no field.
namespace native_phases {
using Id = unsigned long long;
struct Mark { const char* name; LARGE_INTEGER at; };
struct Trace {
    Id id = 0;
    LARGE_INTEGER origin{};
    std::array<Mark,40> marks{};
    unsigned count = 0;
    bool running = false;
    char json[2048]{};

    void start(Id request, LARGE_INTEGER qpc) {
        id = request; origin = qpc; running = true; count = 0; json[0] = 0;
    }
    void at(const char* label, LARGE_INTEGER qpc) {
        if (!running) return;
        if (count >= marks.size() || qpc.QuadPart < (count ? marks.at(count-1).at : origin).QuadPart) {
            running = false;
            return;
        }
        marks.at(count++) = Mark{label, qpc};
    }
    void finish(LARGE_INTEGER end) {
        if (!running) return;
        running = false;
        if (!count || count > marks.size() || end.QuadPart < marks.at(count-1).at.QuadPart) return;
        // Convert cumulative time first so all buckets sum to handler_us.
        int pos = snprintf(json, sizeof json, ",\"native_phases_us\":{\"dispatch\":%llu", bridgeQpcMicros(origin, marks.at(0).at));
        for (unsigned i=0; i<count; ++i) {
            const auto until = i+1<count ? marks.at(i+1).at : end;
            const Id span = bridgeQpcMicros(origin,until) - bridgeQpcMicros(origin,marks.at(i).at);
            if (pos < 0 || size_t(pos) >= sizeof json - 2) { json[0]=0;return; }
            int n = snprintf(json+pos,sizeof json-pos,",\"%s\":%llu",marks.at(i).name,span);
            if (n<0 || size_t(n) >= sizeof json-pos-1) { json[0]=0;return; }
            pos+=n;
        }
        json[pos++]='}';json[pos]=0;
    }
    const char* field(Id request) const { return request==id ? json : ""; }
};
static Trace active;
static void next(const char* label) {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    active.at(label,t);
}
}
