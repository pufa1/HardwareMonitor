#pragma once

#include <cstdint>

namespace hardware_monitor {

/**
 * @brief Structure defining comprehensive limits for CPU power and performance tuning.
 */
struct CpuTuningLimits {
    std::uint32_t pl1Watts = 0;  // Long-term PL1 limit (Watts)
    std::uint32_t pl2Watts = 0;  // Short-term PL2 boost limit (Watts)
    std::uint32_t pptWatts = 0;  // Package Power Tracking (PPT) limit (Watts)
    std::uint32_t tdcAmps = 0;   // Total/Thermal Design Current limit (Amps)
    std::uint32_t edcAmps = 0;   // Enhanced/Electrical Design Current limit (Amps)
};

/**
 * @brief Structure defining a voltage offset adjustment for a specific core.
 */
struct CoreVoltageOffset {
    std::uint32_t coreIndex = 0;       // Index of the core to tune (0-indexed)
    std::int32_t offsetMillivolts = 0; // Voltage adjustment in millivolts
};

} // namespace hardware_monitor

using hardware_monitor::CpuTuningLimits;
using hardware_monitor::CoreVoltageOffset;