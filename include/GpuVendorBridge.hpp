#pragma once

#include <cstdint>
#include <string>

#include "WinRAII.hpp"

namespace hardware_monitor {

enum class GpuVendorApi {
    None,
    Nvapi,
    AmdAdlx
};

struct GpuVendorTelemetry {
    GpuVendorApi api = GpuVendorApi::None;
    bool exactTelemetry = false;
    double coreClockMHz = 0.0;
    double memoryClockMHz = 0.0;
    double vramUsedMb = 0.0;
    double vramTotalMb = 0.0;
    double powerWatts = 0.0;
    double hotspotTemperatureCelsius = 0.0;
    double memoryTemperatureCelsius = 0.0;
    std::uint32_t fanRpm = 0;
};

class GpuVendorBridge {
public:
    GpuVendorBridge();
    ~GpuVendorBridge();

    GpuVendorBridge(const GpuVendorBridge&) = delete;
    GpuVendorBridge& operator=(const GpuVendorBridge&) = delete;

    bool Initialize();
    bool Query(GpuVendorTelemetry& telemetry) const;
    bool SetFanPercent(std::uint8_t percent) const;
    bool IsAvailable() const noexcept;
    GpuVendorApi Api() const noexcept;
    std::string ProviderName() const;

private:
    struct Module {
        Module() = default;
        HMODULE handle = nullptr;
        ~Module();
        Module(const Module&) = delete;
        Module& operator=(const Module&) = delete;
    };

    Module nvapi_;
    Module amdAdlx_;
    GpuVendorApi api_ = GpuVendorApi::None;
    bool initialized_ = false;
};

} // namespace hardware_monitor
