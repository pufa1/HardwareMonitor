#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <condition_variable>
#include <deque>
#include <thread>
#include <mutex>
#include <vector>
#include <memory>
#include <atomic>

#include <windows.h>

#include "IHardwareDevice.hpp"

namespace hardware_monitor {

struct FeatureReport {
    std::vector<std::uint8_t> payload;
    bool persistent = false;

    bool HasValidChecksum() const noexcept;
};

struct HidDeviceInfo {
    std::wstring devicePath;
    std::wstring instanceId;
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
};

class HIDManager {
public:
    HIDManager();
    ~HIDManager();

    HIDManager(const HIDManager&) = delete;
    HIDManager& operator=(const HIDManager&) = delete;

    std::vector<HidDeviceInfo> EnumerateDevices(std::uint16_t vendorId = 0,
                                                std::uint16_t productId = 0) const;

    bool SendFeatureReport(const HidDeviceInfo& device, std::span<const std::uint8_t> report) const;
    void RefreshDrivers();
    void Pause();
    void Resume();
    const std::vector<std::unique_ptr<IHardwareDevice>>& ActiveDevices() const noexcept;
    std::uint32_t ErrorCount() const noexcept;
    bool CommunicationHealthy() const noexcept;

    static FeatureReport CreateKeyboardRapidTriggerReport(std::uint8_t reportId,
                                                           std::uint16_t actuationTenthsOfMillimeter,
                                                           bool persistOnboard = false);
    static FeatureReport CreateKeyboardCalibrationReport(
        std::uint8_t reportId, const DeviceSettings::KeyCalibration& calibration);
    static std::vector<FeatureReport> CreateKeyboardCalibrationReports(
        std::uint8_t reportId, std::span<const DeviceSettings::KeyCalibration> calibrations);
    static FeatureReport CreateMouseLodReport(std::uint8_t reportId, std::uint8_t lodLevel,
                                              bool persistOnboard = false);
    static FeatureReport CreatePwmReport(std::uint8_t reportId, std::uint8_t dutyPercent);
    static FeatureReport CreateRgbReport(std::uint8_t reportId, std::uint8_t zone,
                                         std::uint8_t mode, std::uint8_t red,
                                         std::uint8_t green, std::uint8_t blue);
    static std::uint8_t CalculateChecksum(std::span<const std::uint8_t> payload) noexcept;
    struct PendingReport {
        HidDeviceInfo device;
        std::vector<std::uint8_t> report;
    };

    void DispatchLoop(std::stop_token stopToken);
    bool SendFeatureReportNow(const HidDeviceInfo& device,
                              std::span<const std::uint8_t> report);

    std::mutex queueMutex_;
    std::condition_variable_any queueCondition_;
    std::deque<PendingReport> queue_;
    std::jthread dispatchThread_;
    mutable std::atomic<std::uint32_t> errorCount_{0};
    std::atomic_bool paused_{false};
    std::vector<std::unique_ptr<IHardwareDevice>> activeDevices_;
};

} // namespace hardware_monitor
