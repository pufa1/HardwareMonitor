#include "Benchmark.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <vector>

#include <windows.h>

#include "HIDManager.hpp"
#include "SharedMemory.hpp"

namespace hardware_monitor {

int RunBenchmark() {
    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency)) {
        return 1;
    }
    SharedMemoryTelemetry sharedMemory;
    std::vector<double> latencies;
    latencies.reserve(5000);
    double busyTicks = 0.0;
    const LONGLONG end = [] {
        LARGE_INTEGER value{};
        QueryPerformanceCounter(&value);
        return value.QuadPart;
    }() + frequency.QuadPart * 5;

    while (true) {
        LARGE_INTEGER begin{};
        QueryPerformanceCounter(&begin);
        if (begin.QuadPart >= end) {
            break;
        }
        TelemetrySample sample{};
        sample.cpuUsagePercent = 42.0;
        sample.gpuUtilizationPercent = 37.0;
        sample.totalMemoryBytes = 16ull * 1024ull * 1024ull * 1024ull;
        sample.availableMemoryBytes = 8ull * 1024ull * 1024ull * 1024ull;
        sample.perCoreCpuUsagePercent = {42.0, 41.0, 43.0, 40.0};
        const SharedTargetState target{0xFFFF, 1, 1, 0};
        sharedMemory.Publish(sample, 4, 1,
            std::span<const SharedTargetState>(&target, 1));
        const auto report = HIDManager::CreatePwmReport(3, 55);
        const auto ignored = report.HasValidChecksum();
        (void)ignored;
        LARGE_INTEGER finish{};
        QueryPerformanceCounter(&finish);
        const double microseconds = static_cast<double>(finish.QuadPart - begin.QuadPart)
            * 1'000'000.0 / static_cast<double>(frequency.QuadPart);
        latencies.push_back(microseconds);
        busyTicks += static_cast<double>(finish.QuadPart - begin.QuadPart);
        Sleep(1);
    }

    if (latencies.empty()) {
        return 1;
    }
    const auto [minimum, maximum] = std::minmax_element(latencies.begin(), latencies.end());
    const double average = std::accumulate(latencies.begin(), latencies.end(), 0.0)
        / latencies.size();
    double variance = 0.0;
    for (const double value : latencies) {
        variance += (value - average) * (value - average);
    }
    variance /= latencies.size();
    const double wallTicks = static_cast<double>(frequency.QuadPart * 5);
    std::cout << std::fixed << std::setprecision(2)
              << "benchmark_seconds=5 samples=" << latencies.size()
              << " min_us=" << *minimum << " max_us=" << *maximum
              << " avg_us=" << average << " jitter_sigma_us=" << std::sqrt(variance)
              << " cpu_overhead_percent=" << (busyTicks / wallTicks) * 100.0 << '\n';
    return 0;
}

} // namespace hardware_monitor
