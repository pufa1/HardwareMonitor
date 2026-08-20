#pragma once

#include <cstddef>
#include <vector>

#include "WinRAII.hpp"
#include "DriverBridge.hpp"

namespace hardware_monitor {

struct ThermalSample {
    double packageTemperatureCelsius = 0.0;
    std::vector<double> coreTemperatureCelsius;
    bool sensorAvailable = false;
};

class ThermalManager {
public:
    ThermalManager();
    ~ThermalManager() = default;

    ThermalManager(const ThermalManager&) = delete;
    ThermalManager& operator=(const ThermalManager&) = delete;

    ThermalSample Read(double cpuUsagePercent, std::size_t coreCount);

private:
    raii::UniquePdhQuery query_;
    std::vector<raii::UniquePdhCounter> counters_;
    DriverBridge driverBridge_;
};

} // namespace hardware_monitor
