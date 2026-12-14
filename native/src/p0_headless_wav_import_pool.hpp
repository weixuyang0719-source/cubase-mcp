#pragma once

namespace p0_headless_wav_import {
using p0_audio_event::read;
using p0_audio_event::pointer;

namespace pool_native {
struct State {
    uintptr_t project = 0, data = 0, arrangement = 0, setup = 0, pool = 0, tree = 0, rootRow = 0, audioRow = 0;
    uint32_t rate = 0;
    double pull = 0;
    bool operator==(const State& b) const {
        return project == b.project && data == b.data && arrangement == b.arrangement && setup == b.setup &&
            pool == b.pool && tree == b.tree && rootRow == b.rootRow && audioRow == b.audioRow &&
            rate == b.rate && pull == b.pull;
    }
};
struct Match { uintptr_t clip = 0, entry = 0; };

static bool state(uintptr_t image, uintptr_t activeObject, BridgeUnknown* projectRoot, void* history, State& out) {
    State p;
    p.project = activeObject;
    float rate = 0;
    uintptr_t parent = 0;
    uint32_t category = 0;
    if (!p.project || uintptr_t(projectRoot) != p.project + 0x98 ||
        !pointer(p.project, image + 0x61d8c80) || !pointer(uintptr_t(projectRoot), image + 0x61d9160) ||
        !read(p.project + 0x178, p.data) || !pointer(p.data, image + 0x61d93e8) ||
        !pointer(p.data + 0xc0, uintptr_t(history)) ||
        !read(p.project + 0x180, p.arrangement) || !pointer(p.arrangement, image + 0x60f1288) ||
        !pointer(p.arrangement + 0x108, p.project) || !read(p.arrangement + 0x110, p.setup) ||
        !pointer(p.setup, image + 0x60f2930) || !read(p.setup + 0xac, rate) ||
        !(std::isfinite(rate) && rate > 0.0f && rate < 1000000 && std::floor(rate) == rate) ||
        !read(p.setup + 0xb0, p.pull) || p.pull != 1.0 ||
        !read(p.data + 0x110, p.pool) || !pointer(p.pool, image + 0x602adf8) ||
        !pointer(p.pool + 0x140, p.project) ||
        !read(p.pool + 0xc8, p.tree) || !pointer(p.tree, image + 0x65de7b8) ||
        !read(p.tree + 0x18, p.rootRow) || !pointer(p.rootRow, image + 0x65de888) ||
        !read(p.pool + 0xd0, p.audioRow) || !pointer(p.audioRow, image + 0x65de888) ||
        !read(p.audioRow + 0x20, category) || category != 1 ||
        !read(p.audioRow + 0x38, parent) || parent != p.rootRow) return false;
    p.rate = (uint32_t)rate;
    out = p;
    return true;
}

// Stock get-Audio-folder computes exactly native project folder + L"Audio"
// (0x238beef..0x238bf21). Don't call stock's create/report branch on missing
// folders. A directory leaf is allowed to be empty for an existing FPath.
static bool audioFolder(uintptr_t image, const State& p, std::wstring& path) {
    uintptr_t folder = 0, type = 0;
    uint16_t kind = 0;
    if (!read(p.data + 0xc8, folder) || !read(folder, type) ||
        (type != image + 0x65a17b8 && type != image + 0x65a03d0) ||
        !pointer(type + 0x170, image + 0x45bd740) ||
        !read(folder + 0xc2, kind) || kind != 1)
        return false;
    if (!project_path_native::readFullPath(image, folder, path) ||
        path.size() > 3600 || !project_path_native::driveAbsolute(path)) return false;
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    path += L"\\Audio";
    return true;
}

static bool metadata(uintptr_t image, uintptr_t clip, const Input& input,
        const audio_source_file::Frame& frame, bool strictPath = true) {
    if (!frame.complete || frame.source != clip || frame.rows.size() != 1 ||
        (strictPath && !equalPath(frame.rows[0].full, input.path))) return false;
    const auto h = reinterpret_cast<const unsigned char*>(image);
    const auto file = frame.rows[0].file;
    const auto media = reinterpret_cast<void*>(file + 0x10);
    if (!p0_wav_import_detached::clipRole(h, (void*)clip) ||
        !pointer(file + 0x10, image + 0x5ff9c30) ||
        !pointer(image + 0x5ff9c30 + 0x58, image + 0x21e5230)) return false;
    using Int = int(*)(void*);
    using Rate = float(*)(void*);
    using Frames = int64_t(*)(void*);
    const auto sampleRate = ((Rate)(image + 0x21e4920))(media);
    const auto frames = ((Frames)(image + 0x21e4ce0))(media);
    const auto bits = ((Int)(image + 0x21e5230))(media);
    const auto channels = ((Int)(image + 0x21e5ae0))(media);
    auto* primary = (void*)clip;
    const auto clipFrames = ((Frames)(image + 0x1e3d240))(primary);
    // Exact PAudioClip (not PRegionClip), exactly one native file and whole
    // clip frame count equal both to native physical WAV and pinned RIFF.
    return sampleRate == float(input.wave.sample_rate) && frames > 0 && clipFrames == frames &&
        uint64_t(frames) == input.wave.frames && bits == input.wave.bits &&
        channels == input.wave.channels && input.stable();
}

// Independently traverse only the actual Audio branch from native Pool, using
// the same iterator and selector mode as native duplicate-source search.
// A same name without matching bound path/metadata is never a hit.
// D92. Diagnostics are scoped to one run on the bridge thread. No addresses,
// event payload or media paths survive a read window in this telemetry.
struct ReadCost {
    double treeMs=0, poolMs=0;
    unsigned trees=0, pools=0;
    unsigned long long queries=0, hits=0, ticks=0;
    std::chrono::steady_clock::time_point start;
};
// Only the owning bridge thread reads this. Keep numbers by value: an SEH
// exit through the outer dispatcher must never leave a pointer to a dead stack.
static ReadCost currentCost{};
static bool scanPool(uintptr_t image, const State& p, const Input& input, Match& out) {
    struct Iterator {
        uintptr_t image;
        alignas(8) unsigned char bytes[0x50]{};
        ~Iterator() { ((void(*)(void*))(image + 0x480f950))(bytes); }
    } iterator{image};
    ((void*(*)(void*, void*, void*, unsigned))(image + 0x480f7d0))(
        iterator.bytes, (void*)p.tree, (void*)p.audioRow, 0xc);
    out = {};
    unsigned walked = 0;
    while (!((bool(*)(void*))(image + 0x480f980))(iterator.bytes)) {
        if (++walked > 8192) return false;
        ((void(*)(void*))(image + 0x480fe20))(iterator.bytes);
        const auto row = uintptr_t(((void*(*)(void*))(image + 0x480f990))(iterator.bytes));
        if (!pointer(row, image + 0x65de888)) return false;
        uintptr_t clip = 0, vtable = 0;
        if (!read(row + 0x28, clip)) return false;
        if (!clip) continue;
        if (!read(clip, vtable)) return false;
        if (vtable != image + 0x5f97c08) continue;
        audio_source_file::Native files;
        auto frame = files.capture(clip);
        if (!frame.complete) return false;
        bool matchPath = false;
        for (const auto& sub : frame.rows) if (equalPath(sub.full, input.path)) matchPath = true;
        if (!matchPath) continue;
        if (out.clip || !pointer(clip + 0x188, p.pool) || !metadata(image, clip, input, frame))
            return false;
        out = {clip, row};
    }
    return true;
}

static bool find(uintptr_t image, const State& p, const Input& input, Match& out) {
    // Never keep a scan or cached region across attach(), submit, or another find.
    const auto start=std::chrono::steady_clock::now();
    bool ok=false;
    auto scan=[&]{NativeRegionCacheScope regions; ok=scanPool(image,p,input,out);};
    const bool safe=nativeGuardedWindow(scan,"audio_import_pool_rows");
    ++currentCost.pools;
    currentCost.poolMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(!safe || !ok) out={};
    return safe && ok;
}

static bool joined(uintptr_t image, const State& state, const Input& input, uintptr_t clip) {
    Match m;
    return pointer(clip + 0x188, state.pool) && find(image, state, input, m) && m.clip == clip &&
        uintptr_t(((void*(*)(void*, void*))(image + 0x4809930))((void*)state.tree, (void*)clip)) == m.entry;
}

static bool attach(uintptr_t image, const State& p, const Input& input, uintptr_t fresh) {
    if (!pointer(fresh + 0x188, 0) ||
        !p0_wav_import_detached::clipRole(reinterpret_cast<const unsigned char*>(image), (void*)fresh)) return false;
    using Folder = void*(*)(void*, void*, void*);
    using Attach = void*(*)(void*, void*, void*);
    // Qualify the original folder resolver; ignore any contextual fallback
    // role or trashed root. Stock call 0x25f068c uses a null explicit folder.
    const auto folder = ((Folder)(image + 0x23a20f0))((void*)p.pool, nullptr, (void*)fresh);
    return uintptr_t(folder) == p.audioRow &&
        ((Attach)(image + 0x238d3f0))((void*)p.pool, (void*)fresh, nullptr) == (void*)fresh &&
        joined(image, p, input, fresh);
}
} // namespace pool_native
} // namespace p0_headless_wav_import

