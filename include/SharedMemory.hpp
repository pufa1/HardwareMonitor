#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "TelemetryManager.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {

constexpr std::size_t kSharedMemoryMaximumCores = 64;
constexpr std::size_t kSharedMemoryMaximumTargets = 32;

struct SharedTargetState {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::uint8_t connected = 0;
    std::uint8_t reserved = 0;
};

struct SharedMemoryHeader {
    volatile LONG64 sequence = 0;
    std::uint32_t version = 2;
    std::uint32_t cpuCoreCount = 0;
    std::uint32_t gpuEngineCount = 0;
    std::uint32_t activeDeviceCount = 0;
    std::uint32_t coreLoadsOffset = 0;
    std::uint32_t gpuLoadsOffset = 0;
    std::uint32_t devicesOffset = 0;
};

struct DeviceTelemetryEntry {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::uint8_t connected = 0;
    std::uint8_t reserved = 0;
    double primarySetting = 0.0;
    std::uint32_t healthFlags = 0;
};

struct DynamicTelemetrySnapshot {
    SharedMemoryHeader header{};
    std::vector<double> coreLoads;
    std::vector<double> gpuLoads;
    std::vector<DeviceTelemetryEntry> devices;
};

struct SharedTelemetryData {
    volatile LONG64 sequence = 0;
    std::uint32_t version = 1;
    std::uint32_t coreCount = 0;
    double cpuUsagePercent = 0.0;
    double gpuUtilizationPercent = 0.0;
    double packageTemperatureCelsius = 0.0;
    double framesPerSecond = 0.0;
    double frameTimeMilliseconds = 0.0;
    double onePercentLowFps = 0.0;
    double zeroPointOnePercentLowFps = 0.0;
    double displayLatencyMilliseconds = 0.0;
    std::uint32_t healthFlags = 0;
    std::uint32_t pdhErrorCount = 0;
    std::uint32_t hidErrorCount = 0;
    std::uint64_t totalMemoryBytes = 0;
    std::uint64_t availableMemoryBytes = 0;
    std::uint16_t rapidTriggerTenthsOfMillimeter = 0;
    std::uint8_t lodLevel = 0;
    std::uint8_t targetCount = 0;
    double perCoreCpuUsagePercent[kSharedMemoryMaximumCores]{};
    double coreTemperatureCelsius[kSharedMemoryMaximumCores]{};
    SharedTargetState targets[kSharedMemoryMaximumTargets]{};
};

class SharedMemoryTelemetry {
public:
    SharedMemoryTelemetry();
    ~SharedMemoryTelemetry();

    SharedMemoryTelemetry(const SharedMemoryTelemetry&) = delete;
    SharedMemoryTelemetry& operator=(const SharedMemoryTelemetry&) = delete;

    bool IsReady() const noexcept;
    void Publish(const TelemetrySample& sample, std::uint16_t rapidTriggerTenthsOfMillimeter,
                 std::uint8_t lodLevel, std::span<const SharedTargetState> targets) noexcept;
    bool ReadSnapshot(SharedTelemetryData& snapshot) const noexcept;
    bool ReadDynamicSnapshot(DynamicTelemetrySnapshot& snapshot) const;

private:
    raii::UniqueHandle mapping_;
    SharedTelemetryData* data_ = nullptr;
};

} // namespace hardware_monitor
