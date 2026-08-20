#pragma once

#include <cstdint>

namespace hardware_monitor {

constexpr std::uint32_t kPluginAbiVersion = 1;

struct PluginDeviceDescriptor {
    std::uint16_t vendorId;
    std::uint16_t productId;
    std::uint32_t deviceType;
    const wchar_t* friendlyName;
};

struct PluginTelemetry {
    double cpuPercent;
    double gpuPercent;
    double packageTemperatureCelsius;
};

struct PluginRegistrar {
    void* context;
    void (*RegisterDevice)(void* context, const PluginDeviceDescriptor* descriptor);
};

using GetPluginVersionFn = std::uint32_t (*)();
using RegisterDevicesFn = bool (*)(const PluginRegistrar* registrar);
using OnPollTelemetryFn = void (*)(const PluginTelemetry* telemetry);
using OnShutdownFn = void (*)();

} // namespace hardware_monitor
