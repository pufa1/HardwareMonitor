#pragma once

#include <cstdint>
#include <vector>

#include "SharedMemory.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {

struct OverlaySnapshot {
    double cpuPercent = 0.0;
    double gpuPercent = 0.0;
    double packageTemperatureCelsius = 0.0;
    double framesPerSecond = 0.0;
    double frameTimeMilliseconds = 0.0;
    double onePercentLowFps = 0.0;
    double displayLatencyMilliseconds = 0.0;
    std::uint64_t availableMemoryBytes = 0;
    std::uint64_t totalMemoryBytes = 0;
    std::uint16_t rapidTriggerTenthsMm = 0;
    std::uint8_t lodLevel = 0;
    std::vector<double> coreLoads;
    std::vector<SharedTargetState> targets;
};

class OverlaySharedMemoryReader {
public:
    OverlaySharedMemoryReader();
    ~OverlaySharedMemoryReader();
    bool IsReady() const noexcept;
    bool Read(OverlaySnapshot& snapshot) const noexcept;

private:
    raii::UniqueHandle mapping_;
    const SharedTelemetryData* data_ = nullptr;
};

} // namespace hardware_monitor
