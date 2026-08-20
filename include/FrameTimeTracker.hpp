#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

#include <windows.h>

namespace hardware_monitor {

struct FramePacingMetrics {
    double framesPerSecond = 0.0;
    double frameTimeMilliseconds = 0.0;
    double onePercentLowFps = 0.0;
    double zeroPointOnePercentLowFps = 0.0;
    double displayLatencyMilliseconds = 0.0;
    bool etwInitialized = false;
};

class FrameTimeTracker {
public:
    FrameTimeTracker();
    ~FrameTimeTracker();

    FrameTimeTracker(const FrameTimeTracker&) = delete;
    FrameTimeTracker& operator=(const FrameTimeTracker&) = delete;

    bool Start();
    void Stop();
    bool IsEtwInitialized() const noexcept;
    void RecordPresent(std::uint64_t qpcTimestamp, double displayLatencyMilliseconds = 0.0);
    void RecordFrameTime(double milliseconds, double displayLatencyMilliseconds = 0.0);
    FramePacingMetrics Snapshot() const;

private:
    mutable std::mutex mutex_;
    std::vector<double> frameTimesMilliseconds_;
    double lastDisplayLatencyMilliseconds_ = 0.0;
    std::int64_t lastQpc_ = 0;
    std::int64_t qpcFrequency_ = 0;
    bool running_ = false;
    bool etwInitialized_ = false;
};

} // namespace hardware_monitor
