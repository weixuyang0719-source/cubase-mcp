#pragma once

#include "p0_mixdown_config_destination.hpp"
#include "riff_pcm_preflight.hpp"

namespace p0_wav_import_detached {
using p0_mixdown_config::pointerMatches;

// Cubase Pro 15.0.30.287. The helper never submits a project or Pool command.
static constexpr p0_mixdown_config::BytePin bytePins[] = {
    {0x1e3d074,
        ::compat_pins::tokens.k1721},
    {0x1e39020,
        ::compat_pins::tokens.k1722},
    {0x1e39160,
        ::compat_pins::tokens.k1723},
    {0x1e394b0,
        ::compat_pins::tokens.k1724},
    {0x220f030,
        ::compat_pins::tokens.k1725},
    {0x220f0f1,
        ::compat_pins::tokens.k1726},
    {0x21e35e0,
        ::compat_pins::tokens.k1727},
    {0x21e3678,
        ::compat_pins::tokens.k1728},
    {0x21ea090,
        ::compat_pins::tokens.k1729},
    {0x221c607,
        ::compat_pins::tokens.k1730},
    {0x22202a0,
        ::compat_pins::tokens.k1731},
    {0x2220390,
        ::compat_pins::tokens.k1732},
    {0x21e4ce0,
        ::compat_pins::tokens.k1733},
    {0x21e4920,
        ::compat_pins::tokens.k1734},
    {0x1e33480,
        ::compat_pins::tokens.k1735},
    {0x45cded0,
        ::compat_pins::tokens.k1736},
    {0x235ce20,
        ::compat_pins::tokens.k1737},
    {0x1e3dac0,
        ::compat_pins::tokens.k1738},
};

struct SlotPin { uintptr_t table, offset, target; };
static constexpr SlotPin slotPins[] = {
    {0x65a17b8, 0x38, 0x45cded0},
    {0x5f97c08, 0x10, 0x1e3dac0},
    {0x5f97c08, 0x198, 0x1e33480},
    {0x5f97c08, 0x1a8, 0x1e33950},
    {0x5f97c08, 0x2d0, 0x1e39160},
    {0x5ff9af8, 0xd0, 0x21e43b0},
    {0x5ff9c30, 0x40, 0x21e4920},
    {0x5ff9c30, 0x48, 0x21e4ce0},
};

static bool profile(const unsigned char* image) {
    if (!image || !audioSourceFileBinary((uintptr_t)image)) return false;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (const auto& pin : bytePins) {
        const auto* data = image + pin.rva;
        const auto size = compat_pins::length(pin.hex);
        if (!readableNative(data, size)) return false;
        if (!size || compat_pins::compare(data, pin.hex, size)) return false;
    }
    for (const auto& pin : slotPins) {
        if (!pointerMatches((void*)(image + pin.table), pin.offset, image + pin.target)) return false;
    }
    return true;
}

struct WaveHeader { uint32_t sampleRate = 0; uint64_t frames = 0; };

template<class Read>
static bool readOrdinaryPcmWave(uint64_t fileSize, Read read, WaveHeader& header) {
    header = {};
    neon_riff::Wave result{};
    if (!neon_riff::read_pcm(fileSize, read, result)) return false;
    header = {result.sample_rate, result.frames};
    return true;
}
struct SourceReadHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~SourceReadHandle() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    SourceReadHandle() = default;
    SourceReadHandle(const SourceReadHandle&) = delete;
    SourceReadHandle& operator=(const SourceReadHandle&) = delete;

    bool open(const std::wstring& path, WaveHeader& header) {
        handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER size{};
        if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK
                || !GetFileSizeEx(handle, &size) || size.QuadPart < 0) return false;
        return readOrdinaryPcmWave((uint64_t)size.QuadPart, [&](uint64_t at, void* buffer, DWORD count) {
            LARGE_INTEGER offset{};
            offset.QuadPart = (LONGLONG)at;
            DWORD read = 0;
            return SetFilePointerEx(handle, offset, nullptr, FILE_BEGIN)
                && ReadFile(handle, buffer, count, &read, nullptr) && read == count;
        }, header);
    }
};

struct ReleaseClip { void operator()(BridgeUnknown* clip) const { clip->release(); } };
struct PreparedClip {
    std::unique_ptr<BridgeUnknown, ReleaseClip> clip;
    std::wstring fullPath;
    WaveHeader header;
};

static bool clipRole(const unsigned char* image, void* clip) {
    return pointerMatches(clip, 0, image + 0x5f97c08)
        && pointerMatches(clip, 0x110, image + 0x5f97ee0)
        && pointerMatches(clip, 0x198, image + 0x5f97f60);
}

static bool readBack(const unsigned char* image, void* clip, void* seed, const std::wstring& path,
        const WaveHeader& expected) {
    void* collection = nullptr;
    if (!clipRole(image, clip) || !pointerMatches(clip, 0x30, nullptr)
            || !pointerMatches(clip, 0x188, nullptr) || !nativePointerAt(clip, 0x1a8, &collection)
            || !pointerMatches(collection, 0, image + 0x5fffee8)
            || !pointerMatches(collection, 0x10, image + 0x6000010)) return false;

    using Count = int(*)(void*);
    using GetAt = void*(*)(void*, int);
    using GetPath = void*(*)(void*);
    using Frames = int64_t(*)(void*);
    using Rate = float(*)(void*);
    if (((Count)(image + 0x1e33950))(clip) != 1) return false;
    auto* file = ((GetAt)(image + 0x2210570))(collection, 0);
    void* decoder = nullptr;
    if (!pointerMatches(file, 0, image + 0x5ff9af8)
            || !pointerMatches(file, 0x10, image + 0x5ff9c30)
            || !nativePointerAt(file, 0x38, &decoder) || !pointerMatches(decoder, 0, image + 0x6000b20)
            || ((GetPath)(image + 0x21e43b0))(file) != seed
            || ((GetAt)(image + 0x1e33480))(clip, 0) != seed) return false;

    std::wstring actual;
    auto* media = (unsigned char*)file + 0x10;
    return p0_mixdown_destination::readPath(image, seed, actual) && actual == path
        && ((Rate)(image + 0x21e4920))(media) == float(expected.sampleRate)
        && ((Frames)(image + 0x21e4ce0))(media) == int64_t(expected.frames);
}

// Call only within the native dispatch thread. The FFile stays alive throughout
// creation and readback, and the stock AudioFile owns its own reference.
static PreparedClip prepare(const unsigned char* image, const std::wstring& path, const char*& error) {
    if (!p0_mixdown_destination::literalFilePath(path)
            || path.size() < 5 || _wcsicmp(path.c_str() + path.size() - 4, L".wav")) {
        error = "literal_absolute_WAV_source_required";
        return {};
    }
    if (!profile(image)) { error = "unsupported_detached_WAV_import_profile"; return {}; }

    SourceReadHandle source;
    PreparedClip out;
    if (!source.open(path, out.header)) { error = "ordinary_RIFF_WAVE_PCM16_or_PCM24_source_required"; return {}; }
    auto file = p0_mixdown_destination::prepareLiteralFile(image, path, error);
    if (!file.file) return {};
    // Bind the stock registered WAV file type, not the legacy signature
    // sniffer (which expects fmt/bext adjacent to RIFF and can reject JUNK).
    if (!p0_mixdown_destination::registryRole(image)) {
        error = "initialized_stock_WAV_type_registry_required"; return {};
    }
    using ResolveWave = void*(*)(const wchar_t*);
    using CopyWaveType = void(*)(void*, void*);
    auto* type = ((ResolveWave)(image + 0x45bc030))(L"wav");
    std::wstring extension, reread;
    if (!p0_mixdown_destination::readExtension(image, type, extension) || _wcsicmp(extension.c_str(), L"wav")) {
        error = "registered_stock_WAV_decoder_type_required"; return {};
    }
    ((CopyWaveType)(image + 0x45bcf60))(file.file.get(), type);
    auto* storedType = reinterpret_cast<unsigned char*>(file.file.get()) + 0x30;
    if (!p0_mixdown_destination::readExtension(image, storedType, extension) ||
        _wcsicmp(extension.c_str(), L"wav") || !p0_mixdown_destination::readPath(image, file.file.get(), reread) ||
        reread != path) {
        error = "stock_WAV_type_or_literal_path_readback_mismatch"; return {};
    }

    using Allocate = void*(*)(size_t);
    using Construct = BridgeUnknown*(*)(void*);
    using Initialize = void(*)(void*, void*);
    auto* storage = ((Allocate)(image + 0x4ccb324))(0x1d8);
    if (!storage) { error = "native_detached_PAudioClip_allocation_failed"; return {}; }
    auto* clip = ((Construct)(image + 0x1e39020))(storage);
    if (clip != storage || !clipRole(image, clip)) { error = "native_detached_PAudioClip_role_mismatch"; return {}; }
    out.clip.reset(clip);
    ((Initialize)(image + 0x1e39160))(clip, file.file.get());
    if (!readBack(image, clip, file.file.get(), path, out.header)
            || !readBack(image, clip, file.file.get(), path, out.header)) {
        error = "native_detached_WAV_path_or_metadata_readback_mismatch";
        return {};
    }
    out.fullPath = std::move(file.fullPath);
    error = nullptr;
    return out;
}
}

