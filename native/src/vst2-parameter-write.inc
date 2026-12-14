// Cubase VSTPlugManager's VST2-backed IEditController has a no-op setter.
// The same adapter reads AEffect::getParameter and uses the setter below
// when applying an FX program. Select this route by adapter ABI, not plug-in name.
namespace vst2_parameter_write {

constexpr uintptr_t controllerVtable = 0xaaac0;
constexpr uintptr_t adapterVtable = 0xa9ee8;
constexpr uintptr_t controllerGetter = 0x430b0;
constexpr uintptr_t noOpControllerSetter = 0x43170;
constexpr uintptr_t fxParameterSetter = 0x60560;
constexpr uintptr_t adapterOffset = 0x170;
constexpr uintptr_t effectOffset = 0x1b8;
constexpr uintptr_t parameterCountOffset = 0x2c;
constexpr uint32_t effectMagic = 0x56737450;  // 'VstP' in VST2.

static constexpr const auto& getterCode = ::compat_pins::tokens.k1394;
static constexpr const auto& noOpCode = ::compat_pins::tokens.k3;
static constexpr const auto& setterCode = ::compat_pins::tokens.k1395;

template<size_t Size> static bool matches(uintptr_t address, const unsigned char (&pin)[Size]) {
    auto code = reinterpret_cast<const void*>(address);
    return readableNative(code, Size) &&  compat_pins::compare(code, pin, Size) == 0;
}

using Setter = bool(*)(void*, int32_t, float);

struct Binding {
    void* adapter = nullptr;
    Setter set = nullptr;
};

static Binding bind(void* controller, uint32_t id) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"VSTPlugManager.dll"));
    void* table = nullptr;
    if (!base || !nativePointerAt(controller, 0, &table) ||
        reinterpret_cast<uintptr_t>(table) != base + controllerVtable ||
        !matches(base + controllerGetter, getterCode) ||
        !matches(base + noOpControllerSetter, noOpCode) ||
        !matches(base + fxParameterSetter, setterCode)) return {};

    void* adapter = nullptr;
    void* adapterTable = nullptr;
    void* effect = nullptr;
    void* callback = nullptr;
    if (!nativePointerAt(controller, adapterOffset, &adapter) ||
        !nativePointerAt(adapter, 0, &adapterTable) ||
        reinterpret_cast<uintptr_t>(adapterTable) != base + adapterVtable ||
        !nativePointerAt(adapter, effectOffset, &effect) ||
        !nativePointerAt(effect, 0x18, &callback) || !callback ||
        !readableNative(effect, parameterCountOffset + sizeof(int32_t))) return {};

    const auto* effectBytes = reinterpret_cast<const unsigned char*>(effect);
    uint32_t magic = 0;
    int32_t parameterCount = 0;
    memcpy(&magic, effectBytes, sizeof(magic));
    memcpy(&parameterCount, effectBytes + parameterCountOffset, sizeof(parameterCount));
    if (magic != effectMagic || parameterCount <= 0 || id >= uint32_t(parameterCount)) return {};

    return {adapter, reinterpret_cast<Setter>(base + fxParameterSetter)};
}

static Result setNormalized(void* controller, uint32_t id, double value, bool& usedLegacyAdapter) {
    auto binding = bind(controller, id);
    usedLegacyAdapter = binding.set != nullptr;
    if (!usedLegacyAdapter) {
        return slot<Result(*)(void*, uint32_t, double)>(controller, 15)(controller, id, value);
    }
    bool applied = false;
    auto write = [&] { applied = binding.set(binding.adapter, int32_t(id), float(value)); };
    return nativeGuardedWindow(write, "legacy_vst2_parameter_set") && applied ? OK : Result(1);
}

} // namespace vst2_parameter_write
