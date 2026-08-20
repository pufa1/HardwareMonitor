#include "OverlayClient.hpp"

#include <cstring>

#include <windows.h>

namespace hardware_monitor {
namespace {
constexpr wchar_t kMappingName[] = L"Local\\HardwareMonitor_Telemetry_Mapping";
}

OverlaySharedMemoryReader::OverlaySharedMemoryReader() {
    mapping_.reset(OpenFileMappingW(FILE_MAP_READ, FALSE, kMappingName));
    if (mapping_) {
        data_ = static_cast<const SharedTelemetryData*>(
            MapViewOfFile(mapping_.get(), FILE_MAP_READ, 0, 0, sizeof(SharedTelemetryData)));
    }
}

OverlaySharedMemoryReader::~OverlaySharedMemoryReader() {
    if (data_) {
        UnmapViewOfFile(data_);
        data_ = nullptr;
    }
}

bool OverlaySharedMemoryReader::IsReady() const noexcept {
    return data_ != nullptr;
}

bool OverlaySharedMemoryReader::Read(OverlaySnapshot& snapshot) const noexcept {
    if (!data_) return false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        const LONG64 begin = data_->sequence;
        if ((begin & 1) != 0) continue;
        SharedTelemetryData copy{};
        std::memcpy(&copy, data_, sizeof(copy));
        MemoryBarrier();
        const LONG64 end = data_->sequence;
        if (begin != end || (end & 1) != 0) continue;
        snapshot.cpuPercent = copy.cpuUsagePercent;
        snapshot.gpuPercent = copy.gpuUtilizationPercent;
        snapshot.packageTemperatureCelsius = copy.packageTemperatureCelsius;
        snapshot.framesPerSecond = copy.framesPerSecond;
        snapshot.frameTimeMilliseconds = copy.frameTimeMilliseconds;
        snapshot.onePercentLowFps = copy.onePercentLowFps;
        snapshot.displayLatencyMilliseconds = copy.displayLatencyMilliseconds;
        snapshot.availableMemoryBytes = copy.availableMemoryBytes;
        snapshot.totalMemoryBytes = copy.totalMemoryBytes;
        snapshot.rapidTriggerTenthsMm = copy.rapidTriggerTenthsOfMillimeter;
        snapshot.lodLevel = copy.lodLevel;
        const auto coreCount = copy.coreCount < kSharedMemoryMaximumCores
            ? copy.coreCount : static_cast<std::uint32_t>(kSharedMemoryMaximumCores);
        const auto targetCount = copy.targetCount < kSharedMemoryMaximumTargets
            ? copy.targetCount : static_cast<std::uint8_t>(kSharedMemoryMaximumTargets);
        snapshot.coreLoads.assign(copy.perCoreCpuUsagePercent,
                                  copy.perCoreCpuUsagePercent + coreCount);
        snapshot.targets.assign(copy.targets, copy.targets + targetCount);
        return true;
    }
    return false;
}

} // namespace hardware_monitor
