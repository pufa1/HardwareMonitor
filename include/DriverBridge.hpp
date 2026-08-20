#pragma once

#include <cstdint>
#include <limits>
#include <vector>

#include "TuningTypes.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {

struct DriverSensorSnapshot {
    double packageTemperatureCelsius = 0.0;
    std::vector<double> coreTemperaturesCelsius;
    std::vector<std::uint32_t> fanRpm;
    bool available = false;
};

struct PowerLimitSettings {
    double packagePowerLimitWatts = 0.0;
    double sustainedCurrentLimitAmps = 0.0;
    double burstCurrentLimitAmps = 0.0;
    double longDurationPowerLimitWatts = 0.0;
    double shortDurationPowerLimitWatts = 0.0;
};

struct VoltageCurveOffset {
    std::uint32_t coreId = 0;
    std::int32_t offsetMillivolts = 0;
};

struct DriverTuningCapabilities {
    bool signatureVerified = false;
    bool microcodeSupported = false;
    bool voltageCurveOffsets = false;
    bool packagePowerLimits = false;
};

class DriverBridge {
public:
    DriverBridge();

    bool IsAvailable() const noexcept;
    const DriverTuningCapabilities& TuningCapabilities() const noexcept;
    DriverSensorSnapshot ReadSensors(std::size_t coreCount) const;
    static bool IsSafeVoltageOffset(std::int32_t offsetMillivolts,
                                    bool unsafeOverride = false) noexcept;
    static std::int32_t ClampCoreVoltageOffset(std::int32_t offsetMillivolts) noexcept;
    static bool IsValidPowerLimits(const CpuTuningLimits& limits) noexcept;

    bool ApplyVoltageCurveOffset(VoltageCurveOffset offset,
                                 bool unsafeOverride = false);
    bool ApplyPowerLimits(const PowerLimitSettings& limits);

    bool SetCoreVoltageOffset(std::uint32_t coreIndex, std::int32_t offsetMv);
    bool SetPowerLimits(const CpuTuningLimits& limits);

private:
    bool VerifyDriverSignature() const noexcept;
    bool IsSupportedMicrocode() const noexcept;

    raii::UniqueHandle deviceHandle_;
    bool available_ = false;
    DriverTuningCapabilities tuningCapabilities_{};
};

} // namespace hardware_monitor
