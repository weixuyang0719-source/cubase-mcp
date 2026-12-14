#pragma once

#include "p0_mixdown_config_profiles.hpp"

namespace p0_mixdown_config {
struct WaveConfig {
    std::wstring directory;
    std::wstring fileStem;
    unsigned sampleRate = 0;
    unsigned bitDepth = 0;
};

struct LinearFormat {
    int32_t sampleFormat = 0;
    int32_t sampleSize = 0;
    int32_t sampleFormatSize = 0;
};

struct SettingsSnapshot {
    std::wstring directory, fileStem, extension;
    int pathMode = -1;
    double sampleRate = 0;
    int64_t sampleFormat = 0, sampleSize = 0, sampleFormatSize = 0;
};

static bool linearFormat(unsigned depth, LinearFormat& format) {
    // These tuples are the original 16-, 24- and 32-bit float records in
    // the native table initialized at 0x1ecaae0.
    switch (depth) {
        case 16: format = {1, 16, 2}; return true;
        case 24: format = {1, 24, 3}; return true;
        case 32: format = {2, 32, 4}; return true;
        default: return false;
    }
}

// build 45: path-only validation (no sample depth), shared by validInput and the headless destination check.
static bool validPath(const WaveConfig& config) {
    const auto& dir = config.directory;
    const auto& name = config.fileStem;
    const bool drive = dir.size() >= 3 && ((dir[0] >= L'A' && dir[0] <= L'Z') || (dir[0] >= L'a' && dir[0] <= L'z'))
        && dir[1] == L':' && dir[2] == L'\\';
    const bool unc = dir.size() >= 5 && dir[0] == L'\\' && dir[1] == L'\\' && dir[2] != L'.' && dir[2] != L'?'
        && dir.find(L'\\', 2) < dir.size() - 1;
    return (drive || unc) && dir.size() < 1024 && dir.find(L'\0') == dir.npos
        && !name.empty() && name.size() < 512 && name != L"." && name != L".."
        && name.find(L'\0') == name.npos && name.find_first_of(L"\\/:*?\"<>|") == name.npos
        && config.sampleRate;
}

static bool validInput(const WaveConfig& config, LinearFormat& encoding) {
    return validPath(config) && linearFormat(config.bitDepth, encoding);
}

static bool matches(const WaveConfig& requested, const LinearFormat& format, const SettingsSnapshot& actual) {
    return actual.directory == requested.directory && actual.fileStem == requested.fileStem && actual.extension == L"wav"
        && actual.pathMode == 0 && actual.sampleRate == (double)requested.sampleRate
        && actual.sampleFormat == format.sampleFormat && actual.sampleSize == format.sampleSize
        && actual.sampleFormatSize == format.sampleFormatSize;
}

static bool profile(const unsigned char* image) {
    if (!image) return false;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (const auto& pin : bytePins) {
        const auto p = image + pin.rva;
        const auto size = compat_pins::length(pin.hex);
        if (!readableNative(p, size)) return false;
        if (!size || compat_pins::compare(p, pin.hex, size)) return false;
    }
    for (const auto& pin : slotPins) {
        void* actual = nullptr;
        if (!nativePointerAt((void*)(image + pin.table), pin.index * sizeof(void*), &actual)
                || actual != image + pin.target) return false;
    }
    return true;
}

static bool pointerMatches(void* object, size_t offset, const void* expected) {
    void* actual = nullptr;
    return nativePointerAt(object, offset, &actual) && actual == expected;
}

static bool settingsRole(void* settings, const unsigned char* image) {
    return pointerMatches(settings, 0, image + 0x5fc21d8)
        && pointerMatches(settings, 8, image + 0x5fc21f8)
        && pointerMatches(settings, 0x198, image + 0x5fc21e0)
        && pointerMatches(settings, 0x100, image + 0x658dbd8)
        && pointerMatches(settings, 0x110, image + 0x658dca0);
}

static bool jobRole(void* job, void* settings, const unsigned char* image) {
    return pointerMatches(job, 0, image + 0x5fc4000)
        && pointerMatches(job, 8, image + 0x5fc4020)
        && pointerMatches(job, 0x180, image + 0x5fc4008)
        && pointerMatches(job, 0x18, settings)
        && pointerMatches(job, 0x70, nullptr) && pointerMatches(job, 0x78, nullptr);
}

struct NativeRelease {
    const unsigned char* image = nullptr;
    void operator()(void* object) const {
        using Drop = void(*)(void*);
        ((Drop)(image + 0x1970760))((unsigned char*)object + 0x18);
    }
};

using NativeObject = std::unique_ptr<void, NativeRelease>;

struct WaveModel {
    NativeObject settings;
    NativeObject job;
    SettingsSnapshot verified;
    explicit WaveModel(const unsigned char* image) : settings(nullptr, {image}), job(nullptr, {image}) {}
    WaveModel(const WaveModel&) = delete;
    WaveModel& operator=(const WaveModel&) = delete;
};

struct TempString {
    const unsigned char* image;
    alignas(8) unsigned char bytes[24]{};
    bool owned = false;
    ~TempString() {
        using Destroy = void(*)(void*);
        if (owned) ((Destroy)(image + 0x39cc940))(bytes);
    }
};

static bool writeText(const unsigned char* image, void* settings, uintptr_t setter, const std::wstring& input) {
    using Create = void*(*)(void*, const wchar_t*, int, bool);
    using Write = void(*)(void*, void*);
    TempString value{image};
    if (((Create)(image + 0x39cc450))(value.bytes, input.c_str(), (int)input.size(), true) != value.bytes) return false;
    value.owned = true;
    const auto stringTable = image + 0x5ec8c78;
    memcpy(value.bytes, &stringTable, sizeof(stringTable));
    ((Write)(image + setter))(settings, value.bytes); // The native setter consumes the by-value string.
    value.owned = false;
    return true;
}

static bool readText(const unsigned char* image, void* settings, uintptr_t getter, std::wstring& output, size_t limit) {
    using Get = void*(*)(void*, void*);
    using Wide = const wchar_t*(*)(void*);
    TempString value{image};
    if (((Get)(image + getter))(settings, value.bytes) != value.bytes) return false;
    value.owned = true;
    const bool known = pointerMatches(value.bytes, 0, image + 0x5ec8c78);
    const auto text = known ? ((Wide)(image + 0x192e480))(value.bytes) : nullptr;
    output.clear();
    for (size_t i = 0; text && i < limit && readableNative(text + i, sizeof(wchar_t)); ++i) {
        if (!text[i]) return true;
        output.push_back(text[i]);
    }
    return false;
}

// Steinberg FVariant uses a numeric tag and an eight-byte scalar payload.
struct Variant {
    uint16_t type = 0;
    uint16_t reserved[3]{};
    uint64_t bits = 0;
};
static_assert(sizeof(Variant) == 16 && offsetof(Variant, bits) == 8);

struct Attributes {
    const unsigned char* image;
    void* view;
    static constexpr uintptr_t sampleRateKey = 0x5fc2468;
    static constexpr uintptr_t sampleSizeKey = 0x5fc2400;
    static constexpr uintptr_t sampleFormatKey = 0x5fc2478;
    static constexpr uintptr_t sampleFormatSizeKey = 0x5fc2438;

    static Attributes from(const unsigned char* image, void* settings) {
        using Get = void*(*)(void*);
        auto* bag = (unsigned char*)((Get)(image + 0x1fd4100))(settings);
        if (bag != (unsigned char*)settings + 0x100 || !pointerMatches(bag, 0x10, image + 0x658dca0)) {
            return {image, nullptr};
        }
        return {image, bag + 0x10};
    }
    template<class Number>
    bool set(uintptr_t key, uint16_t tag, Number value) const {
        static_assert(sizeof(Number) == sizeof(uint64_t));
        Variant item{tag};
        memcpy(&item.bits, &value, sizeof(value));
        using Set = int32_t(*)(void*, const char*, const Variant*, uint32_t);
        return ((Set)(image + 0x44bd340))(view, (const char*)(image + key), &item, 2) == OK;
    }
    template<class Number>
    bool get(uintptr_t key, uint16_t tag, Number& value) const {
        static_assert(sizeof(Number) == sizeof(uint64_t));
        Variant item{};
        using Get = int32_t(*)(void*, const char*, Variant*);
        if (((Get)(image + 0x44bd250))(view, (const char*)(image + key), &item) != OK || tag != item.type) return false;
        memcpy(&value, &item.bits, sizeof(value));
        return true;
    }
};

static bool readSettings(const unsigned char* image, void* settings, SettingsSnapshot& out) {
    if (!settingsRole(settings, image)) return false;
    if (!readText(image, settings, 0x1fd3a20, out.directory, 1024)
            || !readText(image, settings, 0x1fd3af0, out.fileStem, 512)
            || !readText(image, settings, 0x1fd3950, out.extension, 64)) return false;
    using PathMode = int32_t(*)(void*);
    out.pathMode = ((PathMode)(image + 0x1fd37c0))(settings);
    const auto attr = Attributes::from(image, settings);
    return attr.view && attr.get(Attributes::sampleRateKey, 2, out.sampleRate)
        && attr.get(Attributes::sampleSizeKey, 1, out.sampleSize)
        && attr.get(Attributes::sampleFormatKey, 1, out.sampleFormat)
        && attr.get(Attributes::sampleFormatSizeKey, 1, out.sampleFormatSize) && std::isfinite(out.sampleRate);
}

// Builds a native settings object and a job seed. The consumer must qualify
// its project engine, channel selection, range, output file and callback
// before populating the detached job further.
static std::unique_ptr<WaveModel> prepareWaveModel(const unsigned char* image, const WaveConfig& requested, const char*& error) {
    LinearFormat format;
    if (!validInput(requested, format)) {
        error = "valid_literal_export_directory_filename_and_WAV_depth_required";
        return {};
    }
    if (!profile(image)) { error = "unsupported_native_WAV_configuration_profile"; return {}; }

    using Allocate = void*(*)(size_t);
    using CreateModel = void*(*)(void*, int);
    using CreateJob = void*(*)(void*, void*, int);
    const auto allocate = (Allocate)(image + 0x4ccb324);
    auto result = std::make_unique<WaveModel>(image);
    auto storage = allocate(0x1a0);
    if (!storage) { error = "native_audio_export_settings_allocation_failed"; return {}; }
    auto settings = ((CreateModel)(image + 0x1fc23b0))(storage, 1);
    if (settings != storage || !settingsRole(settings, image)) { error = "native_audio_export_settings_role_mismatch"; return {}; }
    result->settings.reset(settings);

    const auto attr = Attributes::from(image, settings);
    if (!writeText(image, settings, 0x1fd3a70, requested.directory)
            || !writeText(image, settings, 0x1fd3b40, requested.fileStem)
            || !writeText(image, settings, 0x1fd39a0, L"wav")
            || !attr.view || !attr.set(Attributes::sampleRateKey, 2, (double)requested.sampleRate)
            || !attr.set(Attributes::sampleSizeKey, 1, (int64_t)format.sampleSize)
            || !attr.set(Attributes::sampleFormatKey, 1, (int64_t)format.sampleFormat)
            || !attr.set(Attributes::sampleFormatSizeKey, 1, (int64_t)format.sampleFormatSize)) {
        error = "native_WAV_settings_value_write_failed";
        return {};
    }

    auto jobStorage = allocate(0x188);
    if (!jobStorage) { error = "native_audio_export_job_allocation_failed"; return {}; }
    auto job = ((CreateJob)(image + 0x1fc2650))(jobStorage, settings, 1);
    if (job != jobStorage || !jobRole(job, settings, image)) { error = "detached_audio_export_job_role_mismatch"; return {}; }
    result->job.reset(job);

    // The original job keeps a borrowed settings pointer. The owning model
    // releases the job before the settings and verifies the exact object join.
    if (!readSettings(image, settings, result->verified) || !matches(requested, format, result->verified)) {
        error = "independent_native_WAV_settings_readback_failed";
        return {};
    }
    error = nullptr;
    return result;
}
}

