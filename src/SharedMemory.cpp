#include "SharedMemory.hpp"

#include <algorithm>
#include <cstring>

#include <windows.h>

#include "Logger.hpp"

namespace hardware_monitor {
namespace {

constexpr wchar_t kMappingName[] = L"Local\\HardwareMonitor_Telemetry_Mapping";

} // namespace

SharedMemoryTelemetry::SharedMemoryTelemetry() {
    HANDLE mapping = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        static_cast<DWORD>(sizeof(SharedTelemetryData)), kMappingName);
    const bool alreadyExists = GetLastError() == ERROR_ALREADY_EXISTS;
    mapping_.reset(mapping);
    if (!mapping_) {
        Logger::Instance().Log(L"Shared telemetry mapping creation failed.");
        return;
    }

    data_ = static_cast<SharedTelemetryData*>(
        MapViewOfFile(mapping_.get(), FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedTelemetryData)));
    if (!data_) {
        Logger::Instance().Log(L"Shared telemetry mapping view failed.");
        return;
    }

    if (!alreadyExists) {
        std::memset(data_, 0, sizeof(SharedTelemetryData));
        data_->version = 1;
    }
    Logger::Instance().Log(L"Shared telemetry mapping initialized.");
}

SharedMemoryTelemetry::~SharedMemoryTelemetry() {
    if (data_) {
        UnmapViewOfFile(data_);
        data_ = nullptr;
    }
}

bool SharedMemoryTelemetry::IsReady() const noexcept {
    return data_ != nullptr;
}

void SharedMemoryTelemetry::Publish(const TelemetrySample& sample,
                                    std::uint16_t rapidTriggerTenthsOfMillimeter,
                                    std::uint8_t lodLevel,
                                    std::span<const SharedTargetState> targets) noexcept {
    if (!data_) {
        return;
    }

    InterlockedIncrement64(&data_->sequence);
    data_->cpuUsagePercent = sample.cpuUsagePercent;
    data_->gpuUtilizationPercent = sample.gpuUtilizationPercent;
    data_->packageTemperatureCelsius = sample.packageTemperatureCelsius;
    data_->framesPerSecond = sample.framesPerSecond;
    data_->frameTimeMilliseconds = sample.frameTimeMilliseconds;
    data_->onePercentLowFps = sample.onePercentLowFps;
    data_->zeroPointOnePercentLowFps = sample.zeroPointOnePercentLowFps;
    data_->displayLatencyMilliseconds = sample.displayLatencyMilliseconds;
    data_->healthFlags = sample.healthFlags;
    data_->pdhErrorCount = sample.pdhErrorCount;
    data_->hidErrorCount = sample.hidErrorCount;
    data_->totalMemoryBytes = sample.totalMemoryBytes;
    data_->availableMemoryBytes = sample.availableMemoryBytes;
    data_->rapidTriggerTenthsOfMillimeter = rapidTriggerTenthsOfMillimeter;
    data_->lodLevel = lodLevel;
    const std::size_t coreCount = sample.perCoreCpuUsagePercent.size() < kSharedMemoryMaximumCores
        ? sample.perCoreCpuUsagePercent.size() : kSharedMemoryMaximumCores;
    data_->coreCount = static_cast<std::uint32_t>(coreCount);
    for (std::size_t index = 0; index < data_->coreCount; ++index) {
        data_->perCoreCpuUsagePercent[index] = sample.perCoreCpuUsagePercent[index];
        data_->coreTemperatureCelsius[index] = index < sample.coreTemperatureCelsius.size()
            ? sample.coreTemperatureCelsius[index] : sample.packageTemperatureCelsius;
    }
    const std::size_t targetCount = targets.size() < kSharedMemoryMaximumTargets
        ? targets.size() : kSharedMemoryMaximumTargets;
    data_->targetCount = static_cast<std::uint8_t>(targetCount);
    for (std::size_t index = 0; index < data_->targetCount; ++index) {
        data_->targets[index] = targets[index];
    }
    MemoryBarrier();
    InterlockedIncrement64(&data_->sequence);
}

bool SharedMemoryTelemetry::ReadSnapshot(SharedTelemetryData& snapshot) const noexcept {
    if (!data_) {
        return false;
    }

    for (int attempt = 0; attempt < 10; ++attempt) {
        const LONG64 begin = InterlockedCompareExchange64(
            const_cast<volatile LONG64*>(&data_->sequence), 0, 0);
        if ((begin & 1) != 0) {
            continue;
        }
        std::memcpy(&snapshot, static_cast<const void*>(data_), sizeof(SharedTelemetryData));
        MemoryBarrier();
        const LONG64 end = InterlockedCompareExchange64(
            const_cast<volatile LONG64*>(&data_->sequence), 0, 0);
        if (begin == end && (end & 1) == 0) {
            return true;
        }
    }
    return false;
}

bool SharedMemoryTelemetry::ReadDynamicSnapshot(DynamicTelemetrySnapshot& snapshot) const {
    SharedTelemetryData legacy{};
    if (!ReadSnapshot(legacy)) {
        return false;
    }
    snapshot.header.sequence = legacy.sequence;
    snapshot.header.cpuCoreCount = legacy.coreCount;
    snapshot.header.gpuEngineCount = legacy.gpuUtilizationPercent > 0.0 ? 1u : 0u;
    snapshot.header.activeDeviceCount = legacy.targetCount;
    snapshot.header.coreLoadsOffset = sizeof(SharedMemoryHeader);
    snapshot.header.gpuLoadsOffset = snapshot.header.coreLoadsOffset
        + static_cast<std::uint32_t>(legacy.coreCount * sizeof(double));
    snapshot.header.devicesOffset = snapshot.header.gpuLoadsOffset + sizeof(double);
    snapshot.coreLoads.assign(legacy.perCoreCpuUsagePercent,
                              legacy.perCoreCpuUsagePercent + legacy.coreCount);
    snapshot.gpuLoads.assign(1, legacy.gpuUtilizationPercent);
    snapshot.devices.clear();
    snapshot.devices.reserve(legacy.targetCount);
    for (std::uint8_t index = 0; index < legacy.targetCount; ++index) {
        snapshot.devices.push_back(DeviceTelemetryEntry{
            legacy.targets[index].vendorId, legacy.targets[index].productId,
            legacy.targets[index].connected, 0,
            legacy.rapidTriggerTenthsOfMillimeter / 10.0,
            legacy.healthFlags});
    }
    return true;
}

} // namespace hardware_monitor
