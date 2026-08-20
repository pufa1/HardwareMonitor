#include "TelemetryManager.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>
#include <mmsystem.h>
#include <pdh.h>
#include <PdhMsg.h>

#include "Logger.hpp"
#include "ThermalManager.hpp"
#include "Watchdog.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {
namespace {

double ReadCounter(PDH_HCOUNTER counter) {
    PDH_FMT_COUNTERVALUE value{};
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &value) != ERROR_SUCCESS) {
        return 0.0;
    }
    return value.doubleValue;
}

std::vector<double> ReadCounterArray(PDH_HCOUNTER counter) {
        DWORD bufferSize = 0;
        DWORD itemCount = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(
            counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, nullptr);
        if (status != PDH_MORE_DATA || bufferSize == 0) {
            return {};
        }
        std::vector<std::byte> buffer(bufferSize);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufferSize,
                                         &itemCount, items) != ERROR_SUCCESS) {
            return {};
        }
        std::vector<double> values;
        values.reserve(itemCount);
        for (DWORD index = 0; index < itemCount; ++index) {
            values.push_back(items[index].FmtValue.doubleValue);
        }
        return values;
}

class MultimediaTimerPeriod {
public:
    MultimediaTimerPeriod() {
        enabled_ = timeBeginPeriod(1) == TIMERR_NOERROR;
        Logger::Instance().Log(enabled_
            ? L"1 ms multimedia timer resolution enabled."
            : L"1 ms multimedia timer resolution unavailable.");
    }

    ~MultimediaTimerPeriod() {
        if (enabled_) {
            timeEndPeriod(1);
        }
    }

private:
    bool enabled_ = false;
};

} // namespace

FanCurveController::FanCurveController(std::vector<FanCurveChannel> channels) {
    SetChannels(std::move(channels));
}

void FanCurveController::SetChannels(std::vector<FanCurveChannel> channels) {
    for (auto& channel : channels) {
        std::sort(channel.points.begin(), channel.points.end(),
            [](const FanCurvePoint& left, const FanCurvePoint& right) {
                return left.temperatureCelsius < right.temperatureCelsius;
            });
        if (channel.points.empty()) {
            channel.points = {{30.0, 20}, {85.0, 100}};
        }
        channel.hysteresisCelsius = (std::max)(0.0, channel.hysteresisCelsius);
    }
    channels_ = std::move(channels);
    states_.assign(channels_.size(), {});
}

const std::vector<FanCurveChannel>& FanCurveController::Channels() const noexcept {
    return channels_;
}

double FanCurveController::Interpolate(const std::vector<FanCurvePoint>& points,
                                        double temperatureCelsius) noexcept {
    if (points.empty()) return 0.0;
    if (temperatureCelsius <= points.front().temperatureCelsius) {
        return points.front().dutyPercent;
    }
    if (temperatureCelsius >= points.back().temperatureCelsius) {
        return points.back().dutyPercent;
    }
    for (std::size_t index = 1; index < points.size(); ++index) {
        if (temperatureCelsius <= points[index].temperatureCelsius) {
            const auto& low = points[index - 1];
            const auto& high = points[index];
            const double range = high.temperatureCelsius - low.temperatureCelsius;
            const double ratio = range > 0.0
                ? (temperatureCelsius - low.temperatureCelsius) / range : 0.0;
            return low.dutyPercent + ratio * (high.dutyPercent - low.dutyPercent);
        }
    }
    return points.back().dutyPercent;
}

std::uint8_t FanCurveController::Evaluate(std::size_t channel,
                                           double temperatureCelsius) noexcept {
    if (channel >= channels_.size()) return 0;
    auto& state = states_[channel];
    const auto& settings = channels_[channel];
    const auto desired = static_cast<std::uint8_t>(std::clamp<long long>(
        std::lround(Interpolate(settings.points, temperatureCelsius)), 0LL, 100LL));
    if (!state.initialized) {
        state.initialized = true;
        state.dutyPercent = desired;
        state.lastTemperatureCelsius = temperatureCelsius;
        return state.dutyPercent;
    }
    if (desired > state.dutyPercent) {
        const auto step = settings.maxStepUpPercent == 0 ? 100 : settings.maxStepUpPercent;
        state.dutyPercent = static_cast<std::uint8_t>(
            (std::min)(100, static_cast<int>(state.dutyPercent) + step));
    } else if (desired < state.dutyPercent
               && temperatureCelsius <= state.lastTemperatureCelsius - settings.hysteresisCelsius) {
        state.dutyPercent = desired;
    }
    state.lastTemperatureCelsius = temperatureCelsius;
    return state.dutyPercent;
}

void FanCurveController::Reset() noexcept {
    states_.assign(channels_.size(), {});
}

TelemetryManager::TelemetryManager(SampleCallback callback, std::chrono::milliseconds pollingInterval)
    : callback_(std::move(callback)), pollingInterval_(pollingInterval) {}

TelemetryManager::~TelemetryManager() {
    Stop();
}

std::uint8_t TelemetryManager::EvaluateCoolingDuty(
    double packageTemperatureCelsius, double gpuTemperatureCelsius) noexcept {
    const double temperature = (std::max)(packageTemperatureCelsius, gpuTemperatureCelsius);
    if (temperature <= 45.0) return 20;
    if (temperature >= 85.0) return 100;
    return static_cast<std::uint8_t>(20.0 + (temperature - 45.0) * 2.0);
}

void TelemetryManager::Start() {
    if (pollingThread_.joinable()) {
        return;
    }
    pollingThread_ = std::jthread([this](std::stop_token stopToken) { Poll(stopToken); });
}

void TelemetryManager::Stop() {
    if (pollingThread_.joinable()) {
        pollingThread_.request_stop();
        pollingThread_.join();
    }

}

void TelemetryManager::SetFanCurve(std::vector<FanCurveChannel> channels) {
    fanController_.SetChannels(std::move(channels));
    lastPublishedFanDuty_.assign(fanController_.Channels().size(), 0);
}

const std::vector<FanCurveChannel>& TelemetryManager::FanCurve() const noexcept {
    return fanController_.Channels();
}

void TelemetryManager::SetFanDutyCallback(FanDutyCallback callback) {
    fanDutyCallback_ = std::move(callback);
}

void TelemetryManager::RequestReinitialize() noexcept {
    reinitializeRequested_.store(true);
}

void TelemetryManager::Poll(std::stop_token stopToken) {
    const MultimediaTimerPeriod timerPeriod;
    PDH_HQUERY queryHandle = nullptr;
    const PDH_STATUS queryStatus = PdhOpenQueryW(nullptr, 0, &queryHandle);
    if (queryStatus != ERROR_SUCCESS) {
        Logger::Instance().Log(L"PDH query initialization failed.");
        return;
    }
    Logger::Instance().Log(L"PDH query initialized.");
    raii::UniquePdhQuery query(queryHandle);
    ThermalManager thermalManager;
    Watchdog watchdog;

    PDH_HCOUNTER cpuCounter = nullptr;
    const PDH_STATUS counterStatus = PdhAddEnglishCounterW(
        query.get(), L"\\Processor(_Total)\\% Processor Time", 0, &cpuCounter);
    if (counterStatus != ERROR_SUCCESS) {
        Logger::Instance().Log(L"PDH CPU counter initialization failed.");
        return;
    }
    Logger::Instance().Log(L"PDH CPU counter initialized.");
    raii::UniquePdhCounter cpuGuard(cpuCounter);

    PDH_HCOUNTER coreArrayHandle = nullptr;
    PDH_HCOUNTER gpuArrayHandle = nullptr;
    if (PdhAddEnglishCounterW(query.get(),
            L"\\Processor Information(*)\\% Processor Utility", 0, &coreArrayHandle) != ERROR_SUCCESS) {
        Logger::Instance().Log(L"PDH wildcard CPU counter unavailable.");
    }
    if (PdhAddEnglishCounterW(query.get(),
            L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &gpuArrayHandle) != ERROR_SUCCESS) {
        Logger::Instance().Log(L"PDH wildcard GPU counter unavailable.");
    }
    raii::UniquePdhCounter coreArrayCounter(coreArrayHandle);
    raii::UniquePdhCounter gpuArrayCounter(gpuArrayHandle);

    const auto reinitializeQuery = [&]() {
        query.reset();
        cpuGuard.reset();
        coreArrayCounter.reset();
        gpuArrayCounter.reset();
        PDH_HQUERY replacement = nullptr;
        if (PdhOpenQueryW(nullptr, 0, &replacement) != ERROR_SUCCESS) {
            return false;
        }
        query.reset(replacement);
        PDH_HCOUNTER replacementCpu = nullptr;
        if (PdhAddEnglishCounterW(query.get(), L"\\Processor(_Total)\\% Processor Time",
                                  0, &replacementCpu) != ERROR_SUCCESS) {
            query.reset();
            return false;
        }
        cpuGuard.reset(replacementCpu);
        PDH_HCOUNTER replacementCore = nullptr;
        PDH_HCOUNTER replacementGpu = nullptr;
        PdhAddEnglishCounterW(query.get(),
            L"\\Processor Information(*)\\% Processor Utility", 0, &replacementCore);
        PdhAddEnglishCounterW(query.get(),
            L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &replacementGpu);
        coreArrayCounter.reset(replacementCore);
        gpuArrayCounter.reset(replacementGpu);
        return PdhCollectQueryData(query.get()) == ERROR_SUCCESS;
    };

    if (PdhCollectQueryData(query.get()) != ERROR_SUCCESS) {
        Logger::Instance().Log(L"Initial PDH data collection failed.");
        return;
    }

    while (!stopToken.stop_requested()) {
        if (stopToken.stop_requested()) {
            break;
        }
        std::this_thread::sleep_for(pollingInterval_);
        if (stopToken.stop_requested()) {
            break;
        }
        if (reinitializeRequested_.exchange(false)) {
            Logger::Instance().Log(L"Telemetry reinitialization requested after power resume.");
            if (!reinitializeQuery()) {
                Logger::Instance().Log(L"Telemetry reinitialization failed.");
                continue;
            }
        }

        if (PdhCollectQueryData(query.get()) != ERROR_SUCCESS) {
            Logger::Instance().Log(L"PDH data collection failed.");
            if (watchdog.RecordPdhFailure()) {
                Logger::Instance().Log(L"PDH watchdog reinitializing query.");
                if (reinitializeQuery()) {
                    watchdog.RecordPdhSuccess();
                    Logger::Instance().Log(L"PDH watchdog recovery succeeded.");
                } else {
                    Logger::Instance().Log(L"PDH watchdog recovery failed.");
                }
            }
            continue;
        }
        watchdog.RecordPdhSuccess();

        MEMORYSTATUSEX memoryStatus{};
        memoryStatus.dwLength = sizeof(memoryStatus);
        if (!GlobalMemoryStatusEx(&memoryStatus)) {
            Logger::Instance().Log(L"Memory status collection failed.");
            continue;
        }

        TelemetrySample sample{};
        sample.cpuUsagePercent = ReadCounter(cpuCounter);
        sample.totalMemoryBytes = memoryStatus.ullTotalPhys;
        sample.availableMemoryBytes = memoryStatus.ullAvailPhys;
        sample.usedMemoryBytes = sample.totalMemoryBytes - sample.availableMemoryBytes;
        sample.perCoreCpuUsagePercent = ReadCounterArray(coreArrayCounter.get());
        for (const double utilization : ReadCounterArray(gpuArrayCounter.get())) {
            if (utilization > sample.gpuUtilizationPercent) {
                sample.gpuUtilizationPercent = utilization;
            }
        }
        const ThermalSample thermal = thermalManager.Read(
            sample.cpuUsagePercent, sample.perCoreCpuUsagePercent.size());
        sample.packageTemperatureCelsius = thermal.packageTemperatureCelsius;
        sample.coreTemperatureCelsius = thermal.coreTemperatureCelsius;
        if (fanDutyCallback_ && !fanController_.Channels().empty()) {
            const auto duty = fanController_.Evaluate(0, sample.packageTemperatureCelsius);
            if (lastPublishedFanDuty_.empty() || lastPublishedFanDuty_[0] != duty) {
                if (lastPublishedFanDuty_.empty()) lastPublishedFanDuty_.resize(1);
                lastPublishedFanDuty_[0] = duty;
                fanDutyCallback_(0, duty);
            }
        }
        sample.healthFlags = watchdog.HealthFlags();
        sample.pdhErrorCount = watchdog.PdhErrorCount();
        sample.hidErrorCount = watchdog.HidErrorCount();
        if (callback_) {
            callback_(sample);
        }
    }
}

} // namespace hardware_monitor
