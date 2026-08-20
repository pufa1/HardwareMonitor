#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace hardware_monitor {

struct SessionAnalysis {
    std::size_t sampleCount = 0;
    double averageFps = 0.0;
    double onePercentLowFps = 0.0;
    double zeroPointOnePercentLowFps = 0.0;
    double averagePackageTemperatureCelsius = 0.0;
    double peakPackageTemperatureCelsius = 0.0;
    bool thermalThrottlingDetected = false;
    double averageFanRpm = 0.0;
    std::string sourceFormat;
};

class SessionAnalyzer {
public:
    bool Load(const std::filesystem::path& path);
    const SessionAnalysis& Result() const noexcept;
    std::string FormatTerminalReport() const;
    std::string FormatAnsiGraphs() const;
    bool WriteHtmlReport(const std::filesystem::path& path) const;
    bool WriteSvgReport(const std::filesystem::path& path) const;

private:
    bool ParseCsv(const std::string& contents);
    bool ParseJson(const std::string& contents);
    void Calculate();

    struct Sample {
        double elapsedMilliseconds = 0.0;
        double fps = 0.0;
        double frameTimeMilliseconds = 0.0;
        double packageTemperatureCelsius = 0.0;
        double fanRpm = 0.0;
    };
    std::vector<Sample> samples_;
    SessionAnalysis result_{};
};

} // namespace hardware_monitor
