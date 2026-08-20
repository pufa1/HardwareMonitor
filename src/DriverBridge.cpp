#include "DriverBridge.hpp"

#include <algorithm>
#include <cmath>

#include <windows.h>

#include "Logger.hpp"

namespace hardware_monitor {

DriverBridge::DriverBridge() {
    constexpr wchar_t* endpoints[] = {
        const_cast<wchar_t*>(L"\\\\.\\WinRing0_1_2_0"),
        const_cast<wchar_t*>(L"\\\\.\\LibreHardwareMonitor")
    };
    for (const auto* endpoint : endpoints) {
        HANDLE handle = CreateFileW(endpoint, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            deviceHandle_.reset(handle);
            available_ = true;
            tuningCapabilities_.signatureVerified = VerifyDriverSignature();
            tuningCapabilities_.microcodeSupported = IsSupportedMicrocode();
            tuningCapabilities_.voltageCurveOffsets =
                tuningCapabilities_.signatureVerified && tuningCapabilities_.microcodeSupported;
            tuningCapabilities_.packagePowerLimits = tuningCapabilities_.voltageCurveOffsets;
            Logger::Instance().Log(L"Optional hardware sensor driver detected.");
            return;
        }
    }
    Logger::Instance().Log(L"No optional hardware sensor driver detected; using fallback sensors.");
}

bool DriverBridge::IsAvailable() const noexcept {
    return available_;
}

const DriverTuningCapabilities& DriverBridge::TuningCapabilities() const noexcept {
    return tuningCapabilities_;
}

bool DriverBridge::IsSafeVoltageOffset(std::int32_t offsetMillivolts,
                                       bool unsafeOverride) noexcept {
    if (unsafeOverride) {
        return offsetMillivolts >= -500 && offsetMillivolts <= 500;
    }
    return offsetMillivolts >= -30 && offsetMillivolts <= 0;
}

std::int32_t DriverBridge::ClampCoreVoltageOffset(std::int32_t offsetMillivolts) noexcept {
    if (offsetMillivolts > 0) {
        return 0;
    }
    return std::clamp(offsetMillivolts, -30, 0);
}

bool DriverBridge::IsValidPowerLimits(const CpuTuningLimits& limits) noexcept {
    if (limits.pl1Watts < 15 || limits.pl1Watts > 250 ||
        limits.pl2Watts < 15 || limits.pl2Watts > 250 ||
        limits.pl1Watts > limits.pl2Watts) {
        return false;
    }
    return true;
}

bool DriverBridge::SetCoreVoltageOffset(std::uint32_t coreIndex, std::int32_t offsetMv) {
    if (offsetMv > 0) {
        Logger::Instance().Log(L"SetCoreVoltageOffset: positive overvolt rejected.");
        return false;
    }
    const std::int32_t clampedOffset = std::clamp(offsetMv, -30, 0);
    if (!available_ || !deviceHandle_ || !tuningCapabilities_.voltageCurveOffsets) {
        Logger::Instance().Log(L"SetCoreVoltageOffset: kernel driver elevation absent (safe fallback).");
        return false;
    }
    return ApplyVoltageCurveOffset(VoltageCurveOffset{coreIndex, clampedOffset});
}

bool DriverBridge::SetPowerLimits(const CpuTuningLimits& limits) {
    if (!IsValidPowerLimits(limits)) {
        Logger::Instance().Log(L"SetPowerLimits: invalid PL1/PL2 boundaries.");
        return false;
    }
    if (!available_ || !deviceHandle_ || !tuningCapabilities_.packagePowerLimits) {
        Logger::Instance().Log(L"SetPowerLimits: kernel driver elevation absent (safe fallback).");
        return false;
    }
    PowerLimitSettings settings{};
    settings.longDurationPowerLimitWatts = static_cast<double>(limits.pl1Watts);
    settings.shortDurationPowerLimitWatts = static_cast<double>(limits.pl2Watts);
    settings.packagePowerLimitWatts = static_cast<double>(limits.pptWatts);
    settings.sustainedCurrentLimitAmps = static_cast<double>(limits.tdcAmps);
    settings.burstCurrentLimitAmps = static_cast<double>(limits.edcAmps);
    return ApplyPowerLimits(settings);
}

bool DriverBridge::ApplyVoltageCurveOffset(VoltageCurveOffset offset, bool unsafeOverride) {
    if (!IsSafeVoltageOffset(offset.offsetMillivolts, unsafeOverride)
        || !tuningCapabilities_.voltageCurveOffsets || !deviceHandle_) {
        Logger::Instance().Log(L"Voltage curve offset rejected by safety interlocks.");
        return false;
    }
    // Vendor-specific SMU/FIVR IOCTL layouts are intentionally not guessed.
    return false;
}

bool DriverBridge::ApplyPowerLimits(const PowerLimitSettings& limits) {
    const auto valid = [](double value) {
        return std::isfinite(value) && value >= 0.0 && value <= 1000.0;
    };
    if (!tuningCapabilities_.packagePowerLimits || !deviceHandle_
        || !valid(limits.packagePowerLimitWatts)
        || !valid(limits.sustainedCurrentLimitAmps)
        || !valid(limits.burstCurrentLimitAmps)
        || !valid(limits.longDurationPowerLimitWatts)
        || !valid(limits.shortDurationPowerLimitWatts)) {
        Logger::Instance().Log(L"Package power limits rejected or unsupported.");
        return false;
    }
    // Vendor-specific SMU/FIVR IOCTL layouts are intentionally not guessed.
    return false;
}

bool DriverBridge::VerifyDriverSignature() const noexcept {
    // Signature verification is a deliberate fail-closed gate until a supported
    // vendor driver endpoint exposes a documented authentication contract.
    return false;
}

bool DriverBridge::IsSupportedMicrocode() const noexcept {
    return false;
}

DriverSensorSnapshot DriverBridge::ReadSensors(std::size_t coreCount) const {
    DriverSensorSnapshot snapshot;
    if (!available_ || !deviceHandle_) {
        return snapshot;
    }
    // Vendor IOCTL layouts differ; refuse to guess and preserve safe fallback behavior.
    snapshot.coreTemperaturesCelsius.assign(coreCount, 0.0);
    return snapshot;
}

} // namespace hardware_monitor
