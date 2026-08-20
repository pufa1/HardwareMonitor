#pragma once

#include <cstdint>
#include <vector>

#include "WinRAII.hpp"

namespace hardware_monitor {

struct DriverSensorSnapshot {
    double packageTemperatureCelsius = 0.0;
    std::vector<double> coreTemperaturesCelsius;
    std::vector<std::uint32_t> fanRpm;
    bool available = false;
};

class DriverBridge {
public:
    DriverBridge();

    bool IsAvailable() const noexcept;
    DriverSensorSnapshot ReadSensors(std::size_t coreCount) const;

private:
    raii::UniqueHandle deviceHandle_;
    bool available_ = false;
};

} // namespace hardware_monitor
