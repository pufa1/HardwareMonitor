#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hardware_monitor {

struct InputPollingReport {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::size_t packetCount = 0;
    double activeFrequencyHz = 0.0;
    double meanIntervalMilliseconds = 0.0;
    double jitterSigmaMilliseconds = 0.0;
    std::size_t delayedPackets = 0;
    std::vector<std::size_t> histogram;
};

class InputBenchmark {
public:
    static InputPollingReport AnalyzeIntervals(std::uint16_t vendorId,
                                               std::uint16_t productId,
                                               const std::vector<double>& intervalsMilliseconds);
    static std::string FormatReport(const InputPollingReport& report);
    static InputPollingReport Run(std::uint16_t vendorId, std::uint16_t productId,
                                  std::uint32_t durationMilliseconds = 5000);
};

} // namespace hardware_monitor
