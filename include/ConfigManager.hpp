#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <vector>

#include "DriverBridge.hpp"
#include "TelemetryManager.hpp"

namespace hardware_monitor {

enum class ProfilePreset : std::uint8_t {
    Gaming = 0,
    Productivity = 1
};

struct AutoProfileMapping {
    std::wstring executableName;
    ProfilePreset profile = ProfilePreset::Productivity;
};

struct DeviceTarget {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    bool rapidTriggerEnabled = true;
    bool lodEnabled = true;
};

struct MonitorConfiguration {
    std::uint32_t pollingIntervalMilliseconds = 500;
    std::uint16_t rapidTriggerTenthsOfMillimeter = 10;
    std::uint8_t lodLevel = 1;
    double cpuWarningPercent = 90.0;
    double gpuWarningPercent = 90.0;
    bool persistOnboardProfiles = false;
    bool enableHttpServer = true;
    std::uint16_t httpPort = 9182;
    std::wstring httpBind = L"127.0.0.1";
    std::uint32_t websocketIntervalMilliseconds = 250;
    std::wstring httpAuthToken;
    std::wstring httpAllowedOrigins = L"http://127.0.0.1,http://localhost";
    bool unsafePowerTuningOverride = false;
    PowerLimitSettings powerLimits{};
    std::vector<VoltageCurveOffset> voltageCurveOffsets;
    std::vector<DeviceTarget> targets;
    std::vector<AutoProfileMapping> autoProfiles;
    std::vector<FanCurveChannel> fanCurves{FanCurveChannel{}};
};

class ConfigManager {
public:
    explicit ConfigManager(std::filesystem::path path = {});

    bool Load();
    bool LoadDeviceProfiles();
    bool Save() const;
    bool IsStartWithWindowsEnabled() const;
    bool SetStartWithWindows(bool enabled) const;

    MonitorConfiguration Snapshot() const;
    bool SetRapidTriggerTenthsOfMillimeter(std::uint16_t value);
    bool SetLodLevel(std::uint8_t value);
    bool SetFanCurve(FanCurveChannel channel);
    const std::filesystem::path& Path() const noexcept;

private:
    static std::filesystem::path GetConfigPath();

    std::filesystem::path path_;
    MonitorConfiguration configuration_{};
    mutable std::mutex mutex_;
};

} // namespace hardware_monitor
