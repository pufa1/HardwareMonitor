#pragma once

#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "SharedMemory.hpp"
#include "TelemetryManager.hpp"

namespace hardware_monitor {

enum class SessionFormat { Csv, Json };

class SessionRecorder {
public:
    explicit SessionRecorder(std::filesystem::path directory = {});
    ~SessionRecorder();
    SessionRecorder(const SessionRecorder&) = delete;
    SessionRecorder& operator=(const SessionRecorder&) = delete;

    bool Start(SessionFormat format = SessionFormat::Csv);
    void Stop();
    void Flush();
    bool Toggle(SessionFormat format = SessionFormat::Csv);
    bool IsRecording() const noexcept;
    std::filesystem::path CurrentPath() const;
    void Record(const TelemetrySample& sample, std::uint16_t rapidTriggerTenthsMm,
                std::uint8_t lodLevel, std::span<const SharedTargetState> targets);

private:
    struct Sample {
        std::uint64_t elapsedMilliseconds = 0;
        TelemetrySample telemetry;
        std::uint16_t rapidTriggerTenthsMm = 0;
        std::uint8_t lodLevel = 0;
        std::vector<SharedTargetState> targets;
    };
    void Writer(std::stop_token stopToken);
    static std::string CsvRow(const Sample& sample);
    std::string JsonRow(const Sample& sample);

    std::filesystem::path directory_;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
    std::condition_variable_any drainedCondition_;
    std::vector<Sample> queue_;
    std::filesystem::path currentPath_;
    std::chrono::steady_clock::time_point startedAt_{};
    SessionFormat format_ = SessionFormat::Csv;
    bool recording_ = false;
    bool writerFinished_ = true;
    bool writerBusy_ = false;
    bool firstJsonRow_ = true;
    std::jthread writerThread_;
};

} // namespace hardware_monitor
