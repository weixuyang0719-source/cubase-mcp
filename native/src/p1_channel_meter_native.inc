#pragma once
#include "p1_meter_scope.hpp"
#include "p0_channel_automation_profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace p1_channel_meter {

// Exact stock Audio mixer owner only. These are local meter bindings established
// by the stock constructor; a replaced/rebound delegate is not interchangeable.
using p1_meter_scope::ChannelRequest;
using p1_meter_scope::Context;

static bool read(uintptr_t address, void* to, size_t size) {
    if (!address || !readableNative(reinterpret_cast<void*>(address), size)) return false;
    std::memcpy(to, reinterpret_cast<const void*>(address), size);
    return true;
}

template<class T> static bool read(uintptr_t address, T& value) {
    return read(address, &value, sizeof(value));
}

static bool pinned(uintptr_t base) {
    // Constructor joins and equivalent leaf getter instructions from 15.0.30.287.
    struct Pin { uintptr_t rva; const unsigned char (&bytes)[7]; size_t length; };
    constexpr Pin pins[] = {
        {0x35f5849, ::compat_pins::tokens.k798, 7}, // Audio primary
        {0x3560fd2, ::compat_pins::tokens.k799, 7}, // VUMeterValue
        {0x3560fed, ::compat_pins::tokens.k800, 7}, // VUMeterMaxValue
        {0x3561063, ::compat_pins::tokens.k801, 7}, // VUMeterPeakValue
        {0x356107e, ::compat_pins::tokens.k802, 7}, // VUMeterClipValue
        {0x4584d00, ::compat_pins::tokens.k803, 5},           // proxy delegate read
        {0x4583210, ::compat_pins::tokens.k804, 6},      // float leaf raw read
        {0x4559080, ::compat_pins::tokens.k805, 6},      // flag leaf read
        {0x3503d90, ::compat_pins::tokens.k806, 5},           // formatter log10f call
        {0x5f83d5c, ::compat_pins::tokens.k807, 4},                // amplitude to dB 20.0
        {0x6272800, ::compat_pins::tokens.k808, 4},                // no-signal formatter threshold
        {0x356537a, ::compat_pins::tokens.k809, 5},           // typed channel meter update
        {0x357fcc9, ::compat_pins::tokens.k810, 6},      // due queue packet scalar
        {0x3564f20, ::compat_pins::tokens.k811, 6},      // read due lane cache
        {0x3564f30, ::compat_pins::tokens.k812, 4},                // current lane amplitude reducer
        {0x356507f, ::compat_pins::tokens.k813, 6},      // current delegate publication
        {0x3565068, ::compat_pins::tokens.k813, 6},      // held max publication
        {0x3564fc3, ::compat_pins::tokens.k813, 6},      // peak publication
        {0x3564fde, ::compat_pins::tokens.k814, 6},      // clip flag publication
    };
    for (const auto& p : pins) {
        unsigned char actual[7]{};
        if (!read(base + p.rva, actual, p.length) ||
             compat_pins::compare(actual, p.bytes, p.length)) return false;
    }
    return true;
}

struct Field {
    const char* name;
    uintptr_t proxy;
    uintptr_t delegate;
    bool flag;
};
constexpr std::array<Field,4> fields{{
    {"VUMeterValue",     0x11c0, 0x10a0, false},
    {"VUMeterMaxValue",  0x1210, 0x1108, false},
    {"VUMeterClipValue", 0x12b0, 0x0d30, true},
    {"VUMeterPeakValue", 0x1260, 0x0cc8, false},
}};

struct Cell {
    const char* state = "unavailable";
    const char* reason = "unqualified_audio_channel_owner";
    float number = 0;
    bool flag = false;
    unsigned long long observed_ms = 0;
};

struct Row {
    void* channel = nullptr;
    unsigned serial = 0;
    bool owner = false;
    bool live = false;
    uintptr_t ownerToken = 0;
    std::array<Cell,4> values;
};

static bool currentAudioOwner(void* channel, uintptr_t base, uintptr_t& owner) {
    if (!channel || uintptr_t(channel) < p0_channel_automation::ownerAccessOffset) return false;
    const uintptr_t view = uintptr_t(channel);
    owner = view - p0_channel_automation::ownerAccessOffset;
    uintptr_t viewTable = 0, ownerTable = 0, lookup = 0;
    if (!read(view, viewTable) || !read(owner, ownerTable)) return false;
    const bool matchedPair =
        (viewTable == base + p0_channel_automation::audioAccess && ownerTable == base + p0_channel_automation::audioPrimary) ||
        (viewTable == base + p0_channel_automation::audioBusRecorderAccess && ownerTable == base + p0_channel_automation::audioBusRecorderPrimary) ||
        (viewTable == base + p0_channel_automation::instrumentAccess && ownerTable == base + p0_channel_automation::instrumentPrimary) ||
        (viewTable == base + p0_channel_automation::outputAccess && ownerTable == base + p0_channel_automation::outputPrimary);
    return matchedPair &&
           read(viewTable + 8*sizeof(uintptr_t), lookup) &&
           lookup == base + p0_channel_automation::namedParameter;
}

static bool localDelegate(uintptr_t base, uintptr_t owner, const Field& field,
                          uintptr_t& delegate) {
    uintptr_t proxyTable = 0, getter = 0, destTable = 0, leaf = 0;
    const uintptr_t proxy = owner + field.proxy;
    if (!read(proxy, proxyTable) || proxyTable != base + 0x65998b8 ||
        !read(proxyTable + 0x240, getter) || getter != base + 0x4584d00 ||
        !read(proxy + 0x48, delegate) || delegate != owner + field.delegate ||
        !read(delegate, destTable)) return false;
    if (field.flag)
        return destTable == base + 0x6596630 &&
               read(destTable + 0xe0, leaf) && leaf == base + 0x4559080;
    return destTable == base + 0x62713c8 &&
           read(destTable + 0x230, leaf) && leaf == base + 0x4583210 &&
           read(destTable + 0x208, leaf) && leaf == base + 0x3503d40;
}

static Row take(void* channel, unsigned serial, const Context& ctx) {
    Row row;
    row.channel = channel;
    row.serial = serial;
    uintptr_t owner = 0;
    row.owner = currentAudioOwner(channel, ctx.image, owner);
    if (!row.owner) return row;
    row.ownerToken = owner;
    for (size_t i = 0; i < fields.size(); ++i) {
        Cell& cell = row.values[i];
        const Field& field = fields[i];
        if (!ctx.transportKnown) { cell.reason = "transport_unavailable"; continue; }
        if (!ctx.playing && !ctx.recording) {
            cell.state = "stale";
            cell.reason = "transport_stopped_meter_cache_not_current";
            continue;
        }
        uintptr_t before = 0, after = 0, sameOwner = 0;
        if (!localDelegate(ctx.image, owner, field, before)) {
            cell.reason = "no_qualified_stock_local_delegate";
            continue;
        }
        bool sampled = false;
        if (field.flag) {
            unsigned value = 0;
            sampled = read(before + 0x20, value);
            cell.flag = (value & 0x100u) != 0;
        } else {
            sampled = read(before + 0x50, cell.number) && std::isfinite(cell.number) && cell.number >= 0;
        }
        const auto observed = GetTickCount64();
        if (!sampled || !localDelegate(ctx.image, owner, field, after) || before != after ||
            !currentAudioOwner(channel, ctx.image, sameOwner) || sameOwner != owner) {
            cell.reason = "unstable_or_unreadable_native_delegate";
            continue;
        }
        cell.state = "observed_cache";
        cell.reason = nullptr;
        cell.observed_ms = observed;
    }
    return row;
}

struct Previous {
    void* channel = nullptr;
    uintptr_t owner = 0;
    unsigned serial = 0;
    float current = 0;
    float peak = 0;
    unsigned long long at = 0;
};
static std::array<Previous,512> previous{};
static uintptr_t previousRoot = 0;
static unsigned long long previousEpoch = 0;
constexpr unsigned long long maxIntervalMs = 500;

static bool complete(const Row& row) {
    return row.owner && std::all_of(row.values.begin(), row.values.end(),
                                     [](const Cell& cell) { return !cell.reason; });
}

static void resetObservations() {
    previous = {};
    previousRoot = 0;
    previousEpoch = 0;
}

static Previous* findPrevious(unsigned serial) {
    auto it = std::find_if(previous.begin(), previous.end(), [serial](const Previous& p) {
        return p.serial == serial;
    });
    return it == previous.end() ? nullptr : &*it;
}

static unsigned long long sampleTime(const Row& row) {
    return row.values[3].observed_ms;
}

static bool activitySince(const Previous* old, const Row& row) {
    if (!old || !complete(row) || old->channel != row.channel || old->owner != row.ownerToken ||
        old->serial != row.serial) return false;
    const auto at = sampleTime(row);
    return at >= old->at && at - old->at <= maxIntervalMs &&
           (old->current != row.values[0].number || old->peak != row.values[3].number);
}

static void remember(const Row& row) {
    auto* old = findPrevious(row.serial);
    if (!complete(row)) { if (old) *old = {}; return; }
    if (!old) {
        old = &*std::min_element(previous.begin(), previous.end(), [](const Previous& a, const Previous& b) {
            if (!a.serial) return bool(b.serial);
            if (!b.serial) return false;
            return a.at < b.at;
        });
    }
    *old = {row.channel, row.ownerToken, row.serial,
            row.values[0].number, row.values[3].number, sampleTime(row)};
}

static void qualify(Row& row, const Context& ctx) {
    const Previous* old = findPrevious(row.serial);
    if (!activitySince(old, row)) return;
    auto witness = take(row.channel, row.serial, ctx);
    if (!activitySince(old, witness) || witness.ownerToken != row.ownerToken ||
        sampleTime(witness) < sampleTime(row) ||
        sampleTime(witness) - sampleTime(row) > maxIntervalMs) return;
    witness.live = true;
    row = witness;
}

static void emit(FILE* f, const Row& row, const Context& ctx) {
    const bool observed = std::any_of(row.values.begin(), row.values.end(),
                                       [](const Cell& cell) { return !cell.reason; });
    const char* availability = "unavailable";
    const char* reason = "unqualified_channel";
    if (row.owner) {
        if (!ctx.transportKnown) reason = "transport_unavailable";
        else if (!ctx.playing && !ctx.recording) {
            availability = "stale"; reason = "transport_stopped";
        } else if (row.live) { availability = "live"; reason = nullptr; }
        else if (observed) { availability = "stale"; reason = "recent_native_meter_change_unverified"; }
        else reason = "native_delegate_unavailable";
    }
    fprintf(f, "{\"channel\":\"%llx-%u\",\"track_id\":\"%llx-%u\",\"qualified_audio_owner\":%s,"
               "\"availability\":\"%s\",\"peak\":",
            static_cast<unsigned long long>(controlEpoch), row.serial,
            static_cast<unsigned long long>(controlEpoch), row.serial,
            row.owner ? "true" : "false", availability);
    if (row.live)
        fprintf(f, "%.9g,\"max_hold\":%.9g,\"clip\":%s",
                static_cast<double>(row.values[3].number), static_cast<double>(row.values[1].number),
                row.values[2].flag ? "true" : "false");
    else
        fputs("null,\"max_hold\":null,\"clip\":null", f);
    fputs(",\"meter_tap\":\"unknown\",\"unit\":\"linear\",\"sample_timestamp_ms\":", f);
    if (row.live) fprintf(f, "%llu", sampleTime(row)); else fputs("null", f);
    fputs(",\"timestamp_basis\":\"monotonic_observation_not_audio_thread\",\"transport_playing\":", f);
    fputs(ctx.transportKnown ? (ctx.playing ? "true" : "false") : "null", f);
    if (row.live) fputs(",\"freshness_basis\":\"independently_confirmed_recent_native_meter_change\"", f);
    fputs(",\"availability_reason\":", f);jsonString(f,reason);
    fputs(",\"native_meter_cache\":[", f);
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto& field = fields[i];
        const auto& cell = row.values[i];
        if (i) fputc(',', f);
        fprintf(f, "{\"name\":\"%s\",\"status\":\"%s\",\"available\":%s,\"value\":",
                field.name, cell.state, cell.reason ? "false" : "true");
        if (cell.reason) fputs("null", f);
        else if (field.flag) fputs(cell.flag ? "true" : "false", f);
        else fprintf(f, "%.9g", static_cast<double>(cell.number));
        fprintf(f, ",\"unit\":\"%s\",\"observed_monotonic_ms\":",
                field.flag ? "native_clip_flag" : "linear_amplitude");
        if (cell.reason) fputs("null", f);
        else fprintf(f, "%llu", cell.observed_ms);
        fputs(",\"engine_sample_time\":null,\"engine_freshness_verified\":false,\"reason\":", f);
        jsonString(f, cell.reason);
        fputc('}', f);
    }
    fputs("]}", f);
}

static void run(FILE* f, void* channels, unsigned long long id, const char* body) {
    ChannelRequest req{};
    Context ctx{};
    if (!id || !channels || !p1_meter_scope::parseChannel(body, req) ||
        !p1_meter_scope::capture(req.scope, ctx) || !pinned(ctx.image)) {
        resetObservations();
        controlError(f, "channel_meter_exact_scope_and_stock_bindings_required");
        return;
    }
    using Count = int32_t(*)(void*);
    using Child = void*(*)(void*, int32_t);
    const int32_t count = slot<Count>(channels,10)(channels);
    if (count < 0 || count > 512) {
        controlError(f, "channel_meter_mixer_count_out_of_bounds");
        return;
    }
    if (!req.single && !controlEpoch) controlEpoch = (GetTickCount64()<<16)^GetCurrentProcessId();
    const auto epoch = controlEpoch;
    const bool moving = ctx.transportKnown && (ctx.playing || ctx.recording);
    if (!moving || previousRoot != req.scope.root || previousEpoch != epoch)
        resetObservations();
    if (moving) {
        previousRoot = req.scope.root;
        previousEpoch = epoch;
    }
    std::vector<Row> rows;
    std::vector<int32_t> indices;
    if (req.single) {
        void* channel = req.epoch == controlEpoch ? pluginResolveChannel(channels, req.serial) : nullptr;
        if (!channel) {
            if (auto* old = findPrevious(req.serial)) *old = {};
            controlError(f, "channel_meter_track_not_in_exact_mixer_scope");
            return;
        }
        rows.push_back(take(channel, req.serial, ctx));
    } else {
        const auto total = static_cast<unsigned>(count);
        if (req.offset > total) { controlError(f, "channel_meter_page_offset_out_of_range"); return; }
        const auto stop = req.offset + (std::min)(req.limit, total - req.offset);
        for (auto i = req.offset; i < stop; ++i) {
            auto* channel = slot<Child>(channels,11)(channels,static_cast<int32_t>(i));
            const int handle = channel ? handleFor(channel) : -1;
            if (handle < 0) { controlError(f, "channel_meter_page_identity_unavailable"); return; }
            const auto serial = channelHandles[handle].serial;
            rows.push_back(take(channel, serial, ctx));
            indices.push_back(static_cast<int32_t>(i));
        }
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        void* check = req.single ? pluginResolveChannel(channels, rows[i].serial) :
                     slot<Child>(channels,11)(channels,indices[i]);
        const int handle = check ? handleFor(check) : -1;
        if (check != rows[i].channel || handle < 0 || channelHandles[handle].serial != rows[i].serial) {
            resetObservations();
            controlError(f, "channel_meter_mixer_identity_changed_during_observation");
            return;
        }
    }
    if (controlEpoch != epoch || slot<Count>(channels,10)(channels) != count ||
        !p1_meter_scope::current(req.scope, ctx)) {
        resetObservations();
        controlError(f, "channel_meter_scope_changed_during_observation");
        return;
    }
    if (moving) for (auto& row : rows) qualify(row, ctx);
    const auto transportKnown = ctx.transportKnown;
    const auto playing = ctx.playing, recording = ctx.recording;
    p1_meter_scope::refreshTransport(ctx);
    if (!p1_meter_scope::current(req.scope, ctx) ||
        ctx.transportKnown != transportKnown || ctx.playing != playing || ctx.recording != recording) {
        resetObservations();
        controlError(f, "channel_meter_transport_changed_during_observation");
        return;
    }
    if (moving) for (const auto& row : rows) remember(row);
    fprintf(f, "\"ok\":true,\"read_only\":true,\"source\":\"stock_audio_mixer_local_meter_delegate_cache\","
               "\"owner_scope_verified\":true,\"channel_count\":%d,\"channels\":[", count);
    for (size_t i = 0; i < rows.size(); ++i) { if (i) fputc(',', f); emit(f, rows[i], ctx); }
    fputs("]}", f);
}
} // namespace p1_channel_meter
