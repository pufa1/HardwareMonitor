#pragma once

#include <chrono>
#include <atomic>
#include <functional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>
#include <cstdint>

namespace hardware_monitor {

struct TelemetrySample {
    double cpuUsagePercent = 0.0;
    unsigned long long totalMemoryBytes = 0;
    unsigned long long availableMemoryBytes = 0;
    unsigned long long usedMemoryBytes = 0;
    std::vector<double> perCoreCpuUsagePercent;
    double gpuUtilizationPercent = 0.0;
    double packageTemperatureCelsius = 0.0;
    double framesPerSecond = 0.0;
    double frameTimeMilliseconds = 0.0;
    double onePercentLowFps = 0.0;
    double zeroPointOnePercentLowFps = 0.0;
    double displayLatencyMilliseconds = 0.0;
    std::vector<double> coreTemperatureCelsius;
    std::vector<double> fanRpm;
    std::uint32_t healthFlags = 0;
    std::uint32_t pdhErrorCount = 0;
    std::uint32_t hidErrorCount = 0;
};

struct FanCurvePoint {
    double temperatureCelsius = 30.0;
    std::uint8_t dutyPercent = 20;
};

struct FanCurveChannel {
    std::string name = "cpu";
    std::vector<FanCurvePoint> points{{30.0, 20}, {50.0, 40}, {70.0, 70}, {85.0, 100}};
    double hysteresisCelsius = 3.0;
    std::uint8_t maxStepUpPercent = 10;
};

class FanCurveController {
public:
    explicit FanCurveController(std::vector<FanCurveChannel> channels = {});
    void SetChannels(std::vector<FanCurveChannel> channels);
    const std::vector<FanCurveChannel>& Channels() const noexcept;
    std::uint8_t Evaluate(std::size_t channel, double temperatureCelsius) noexcept;
    static double Interpolate(const std::vector<FanCurvePoint>& points,
                              double temperatureCelsius) noexcept;
    void Reset() noexcept;

private:
    struct State {
        std::uint8_t dutyPercent = 0;
        double lastTemperatureCelsius = 0.0;
        bool initialized = false;
    };
    std::vector<FanCurveChannel> channels_;
    std::vector<State> states_;
};

class TelemetryManager {
public:
    using SampleCallback = std::function<void(const TelemetrySample&)>;

    explicit TelemetryManager(SampleCallback callback,
                              std::chrono::milliseconds pollingInterval = std::chrono::milliseconds(500));
    ~TelemetryManager();

    TelemetryManager(const TelemetryManager&) = delete;
    TelemetryManager& operator=(const TelemetryManager&) = delete;

    void Start();
    void Stop();
    void SetFanCurve(std::vector<FanCurveChannel> channels);
    const std::vector<FanCurveChannel>& FanCurve() const noexcept;
    using FanDutyCallback = std::function<void(std::size_t, std::uint8_t)>;
    void SetFanDutyCallback(FanDutyCallback callback);
    void RequestReinitialize() noexcept;
    static std::uint8_t EvaluateCoolingDuty(double packageTemperatureCelsius,
                                            double gpuTemperatureCelsius) noexcept;

private:
    void Poll(std::stop_token stopToken);

    SampleCallback callback_;
    std::chrono::milliseconds pollingInterval_;
    std::jthread pollingThread_;
    FanCurveController fanController_;
    FanDutyCallback fanDutyCallback_;
    std::vector<std::uint8_t> lastPublishedFanDuty_;
    std::atomic_bool reinitializeRequested_{false};
};

} // namespace hardware_monitor
