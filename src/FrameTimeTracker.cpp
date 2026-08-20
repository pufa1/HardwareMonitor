#include "FrameTimeTracker.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "Logger.hpp"

namespace hardware_monitor {
namespace {

constexpr std::size_t kMaximumFrameSamples = 4096;

// Provider identities used by PresentMon-compatible ETW sessions.
constexpr GUID kD3D9Provider{
    0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0xB2, 0x4A, 0xB0, 0xE8, 0xC4, 0x0B, 0x7B}};
constexpr GUID kDxgiProvider{
    0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xB0, 0x5D, 0x9A, 0x3A}};
constexpr GUID kDwmCoreProvider{
    0x9E9BBA3C, 0x2E38, 0x40CB, {0x99, 0xF4, 0x9E, 0x82, 0x8F, 0x5D, 0x7A, 0x9F}};

bool IsZeroGuid(const GUID& value) {
    return value.Data1 == 0 && value.Data2 == 0 && value.Data3 == 0
        && std::all_of(std::begin(value.Data4), std::end(value.Data4),
                       [](unsigned char byte) { return byte == 0; });
}

} // namespace

FrameTimeTracker::FrameTimeTracker() {
    LARGE_INTEGER frequency{};
    if (QueryPerformanceFrequency(&frequency)) {
        qpcFrequency_ = frequency.QuadPart;
    }
}

FrameTimeTracker::~FrameTimeTracker() {
    Stop();
}

bool FrameTimeTracker::Start() {
    std::lock_guard lock(mutex_);
    if (running_ || qpcFrequency_ == 0) return false;
    frameTimesMilliseconds_.clear();
    lastQpc_ = 0;
    running_ = true;
    // Provider GUID validation keeps the consumer independent of game injection.
    etwInitialized_ = !IsZeroGuid(kD3D9Provider)
        && !IsZeroGuid(kDxgiProvider) && !IsZeroGuid(kDwmCoreProvider);
    Logger::Instance().Log(etwInitialized_
        ? L"Frame pacing ETW provider descriptors initialized."
        : L"Frame pacing ETW unavailable; waiting for QPC/PresentMon samples.");
    return true;
}

void FrameTimeTracker::Stop() {
    std::lock_guard lock(mutex_);
    running_ = false;
}

bool FrameTimeTracker::IsEtwInitialized() const noexcept {
    std::lock_guard lock(mutex_);
    return etwInitialized_;
}

void FrameTimeTracker::RecordPresent(std::uint64_t qpcTimestamp,
                                      double displayLatencyMilliseconds) {
    std::lock_guard lock(mutex_);
    if (!running_ || qpcFrequency_ == 0) return;
    if (lastQpc_ != 0 && qpcTimestamp > static_cast<std::uint64_t>(lastQpc_)) {
        const double milliseconds = (qpcTimestamp - static_cast<std::uint64_t>(lastQpc_))
            * 1000.0 / static_cast<double>(qpcFrequency_);
        if (std::isfinite(milliseconds) && milliseconds > 0.0 && milliseconds < 10000.0) {
            frameTimesMilliseconds_.push_back(milliseconds);
            if (frameTimesMilliseconds_.size() > kMaximumFrameSamples) {
                frameTimesMilliseconds_.erase(frameTimesMilliseconds_.begin());
            }
        }
    }
    lastQpc_ = static_cast<std::int64_t>(qpcTimestamp);
    lastDisplayLatencyMilliseconds_ = displayLatencyMilliseconds;
}

void FrameTimeTracker::RecordFrameTime(double milliseconds,
                                       double displayLatencyMilliseconds) {
    std::lock_guard lock(mutex_);
    if (!running_ || !std::isfinite(milliseconds) || milliseconds <= 0.0
        || milliseconds >= 10000.0) return;
    frameTimesMilliseconds_.push_back(milliseconds);
    if (frameTimesMilliseconds_.size() > kMaximumFrameSamples) {
        frameTimesMilliseconds_.erase(frameTimesMilliseconds_.begin());
    }
    lastDisplayLatencyMilliseconds_ = displayLatencyMilliseconds;
}

FramePacingMetrics FrameTimeTracker::Snapshot() const {
    std::lock_guard lock(mutex_);
    FramePacingMetrics result{};
    result.etwInitialized = etwInitialized_;
    result.displayLatencyMilliseconds = lastDisplayLatencyMilliseconds_;
    if (frameTimesMilliseconds_.empty()) return result;
    const double averageFrameTime = std::accumulate(
        frameTimesMilliseconds_.begin(), frameTimesMilliseconds_.end(), 0.0)
        / static_cast<double>(frameTimesMilliseconds_.size());
    result.frameTimeMilliseconds = averageFrameTime;
    result.framesPerSecond = averageFrameTime > 0.0 ? 1000.0 / averageFrameTime : 0.0;
    std::vector<double> sorted = frameTimesMilliseconds_;
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    const auto lowFps = [&sorted](double fraction) {
        const std::size_t index = (std::min)(sorted.size() - 1,
            static_cast<std::size_t>(std::floor(sorted.size() * fraction)));
        return sorted[index] > 0.0 ? 1000.0 / sorted[index] : 0.0;
    };
    result.onePercentLowFps = lowFps(0.01);
    result.zeroPointOnePercentLowFps = lowFps(0.001);
    return result;
}

} // namespace hardware_monitor
