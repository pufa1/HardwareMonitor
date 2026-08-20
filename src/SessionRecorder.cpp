#include "SessionRecorder.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "ConfigManager.hpp"
#include "Logger.hpp"

namespace hardware_monitor {
namespace {

std::filesystem::path DefaultSessionDirectory() {
    ConfigManager config;
    return config.Path().parent_path() / L"sessions";
}

std::wstring TimestampName() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
    localtime_s(&local, &time);
    wchar_t buffer[32]{};
    wcsftime(buffer, std::size(buffer), L"benchmark_%Y%m%d_%H%M%S", &local);
    return buffer;
}

} // namespace

SessionRecorder::SessionRecorder(std::filesystem::path directory)
    : directory_(directory.empty() ? DefaultSessionDirectory() : std::move(directory)) {}

SessionRecorder::~SessionRecorder() {
    Stop();
}

bool SessionRecorder::Start(SessionFormat format) {
    std::lock_guard lock(mutex_);
    if (recording_) return false;
    std::error_code error;
    std::filesystem::create_directories(directory_, error);
    if (error) return false;
    format_ = format;
    currentPath_ = directory_ / (TimestampName() + (format == SessionFormat::Csv ? L".csv" : L".json"));
    startedAt_ = std::chrono::steady_clock::now();
    queue_.clear();
    firstJsonRow_ = true;
    recording_ = true;
    writerFinished_ = false;
    writerThread_ = std::jthread([this](std::stop_token token) { Writer(token); });
    Logger::Instance().Log(L"Telemetry session recording started.");
    return true;
}

void SessionRecorder::Stop() {
    {
        std::lock_guard lock(mutex_);
        if (!recording_ && writerFinished_) return;
        recording_ = false;
    }
    condition_.notify_all();
    if (writerThread_.joinable()) {
        writerThread_.request_stop();
        writerThread_.join();
    }
    Logger::Instance().Log(L"Telemetry session recording stopped.");
}

void SessionRecorder::Flush() {
    std::unique_lock lock(mutex_);
    drainedCondition_.wait(lock, [this] {
        return (queue_.empty() && !writerBusy_) || writerFinished_;
    });
}

bool SessionRecorder::Toggle(SessionFormat format) {
    if (IsRecording()) {
        Stop();
        return false;
    }
    return Start(format);
}

bool SessionRecorder::IsRecording() const noexcept {
    std::lock_guard lock(mutex_);
    return recording_;
}

std::filesystem::path SessionRecorder::CurrentPath() const {
    std::lock_guard lock(mutex_);
    return currentPath_;
}

void SessionRecorder::Record(const TelemetrySample& sample, std::uint16_t rapidTriggerTenthsMm,
                             std::uint8_t lodLevel, std::span<const SharedTargetState> targets) {
    std::lock_guard lock(mutex_);
    if (!recording_) return;
    Sample queued{};
    queued.elapsedMilliseconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startedAt_).count());
    queued.telemetry = sample;
    queued.rapidTriggerTenthsMm = rapidTriggerTenthsMm;
    queued.lodLevel = lodLevel;
    queued.targets.assign(targets.begin(), targets.end());
    queue_.push_back(std::move(queued));
    condition_.notify_one();
}

void SessionRecorder::Writer(std::stop_token stopToken) {
    std::filesystem::path path;
    SessionFormat format;
    {
        std::lock_guard lock(mutex_);
        path = currentPath_;
        format = format_;
    }
    std::ofstream file(path, std::ios::trunc | std::ios::binary);
    if (!file) {
        std::lock_guard lock(mutex_);
        recording_ = false;
        writerFinished_ = true;
        drainedCondition_.notify_all();
        return;
    }
    if (format == SessionFormat::Csv) {
        file << "elapsed_ms,cpu_percent,gpu_percent,package_temp_c,fps,frame_time_ms,"
                "ram_free_mb,ram_total_mb,rapid_trigger_mm,lod_level,core_loads,fan_rpm\n";
    } else {
        file << "[\n";
    }
    for (;;) {
        std::vector<Sample> pending;
        {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, stopToken, [this] {
                return !queue_.empty() || !recording_;
            });
            pending.swap(queue_);
            if (pending.empty() && !recording_) break;
            writerBusy_ = !pending.empty();
        }
        for (const auto& sample : pending) {
            file << (format == SessionFormat::Csv ? CsvRow(sample) : JsonRow(sample));
        }
        file.flush();
        {
            std::lock_guard lock(mutex_);
            writerBusy_ = false;
        }
        drainedCondition_.notify_all();
    }
    if (format == SessionFormat::Json) file << "\n]\n";
    file.flush();
    std::lock_guard lock(mutex_);
    writerFinished_ = true;
    writerBusy_ = false;
    drainedCondition_.notify_all();
}

std::string SessionRecorder::CsvRow(const Sample& sample) {
    std::ostringstream row;
    row << std::fixed << std::setprecision(3)
        << sample.elapsedMilliseconds << ',' << sample.telemetry.cpuUsagePercent << ','
        << sample.telemetry.gpuUtilizationPercent << ','
        << sample.telemetry.packageTemperatureCelsius << ','
        << sample.telemetry.framesPerSecond << ',' << sample.telemetry.frameTimeMilliseconds << ','
        << sample.telemetry.availableMemoryBytes / (1024.0 * 1024.0) << ','
        << sample.telemetry.totalMemoryBytes / (1024.0 * 1024.0) << ','
        << sample.rapidTriggerTenthsMm / 10.0 << ',' << static_cast<unsigned>(sample.lodLevel) << ",\"";
    for (std::size_t index = 0; index < sample.telemetry.perCoreCpuUsagePercent.size(); ++index) {
        if (index != 0) row << ';';
        row << sample.telemetry.perCoreCpuUsagePercent[index];
    }
    row << "\",\"";
    for (std::size_t index = 0; index < sample.telemetry.fanRpm.size(); ++index) {
        if (index != 0) row << ';';
        row << sample.telemetry.fanRpm[index];
    }
    return row.str() + "\"\n";
}

std::string SessionRecorder::JsonRow(const Sample& sample) {
    std::ostringstream row;
    row << std::fixed << std::setprecision(3)
        << (firstJsonRow_ ? "" : ",\n")
        << "  {\"elapsed_ms\":" << sample.elapsedMilliseconds
        << ",\"cpu_percent\":" << sample.telemetry.cpuUsagePercent
        << ",\"gpu_percent\":" << sample.telemetry.gpuUtilizationPercent
        << ",\"package_temp_c\":" << sample.telemetry.packageTemperatureCelsius
        << ",\"fps\":" << sample.telemetry.framesPerSecond
        << ",\"frame_time_ms\":" << sample.telemetry.frameTimeMilliseconds
        << ",\"ram_free_mb\":" << sample.telemetry.availableMemoryBytes / (1024.0 * 1024.0)
        << ",\"ram_total_mb\":" << sample.telemetry.totalMemoryBytes / (1024.0 * 1024.0)
        << ",\"rapid_trigger_mm\":" << sample.rapidTriggerTenthsMm / 10.0
        << ",\"lod_level\":" << static_cast<unsigned>(sample.lodLevel) << ",\"core_loads\":[";
    for (std::size_t index = 0; index < sample.telemetry.perCoreCpuUsagePercent.size(); ++index) {
        if (index != 0) row << ',';
        row << sample.telemetry.perCoreCpuUsagePercent[index];
    }
    row << "],\"fan_rpm\":[";
    for (std::size_t index = 0; index < sample.telemetry.fanRpm.size(); ++index) {
        if (index != 0) row << ',';
        row << sample.telemetry.fanRpm[index];
    }
    row << "]}";
    firstJsonRow_ = false;
    return row.str();
}

} // namespace hardware_monitor
