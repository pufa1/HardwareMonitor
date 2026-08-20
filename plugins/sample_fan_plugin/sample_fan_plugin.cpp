#include "IPlugin.hpp"

using namespace hardware_monitor;

extern "C" __declspec(dllexport) std::uint32_t GetPluginVersion() {
    return kPluginAbiVersion;
}

extern "C" __declspec(dllexport) bool RegisterDevices(const PluginRegistrar* registrar) {
    if (!registrar || !registrar->RegisterDevice) {
        return false;
    }
    static constexpr wchar_t name[] = L"Sample Fan Controller";
    const PluginDeviceDescriptor descriptor{0xFFFF, 0x0001, 3, name};
    registrar->RegisterDevice(registrar->context, &descriptor);
    return true;
}

extern "C" __declspec(dllexport) void OnPollTelemetry(const PluginTelemetry*) {}
extern "C" __declspec(dllexport) void OnShutdown() {}
