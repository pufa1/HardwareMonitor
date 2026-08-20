#pragma once

#include <cstdint>

namespace hardware_monitor {

enum TelemetryHealthFlags : std::uint32_t {
    HealthPdhOnline = 1u << 0,
    HealthHidOnline = 1u << 1,
    HealthPdhRecovering = 1u << 2
};

class Watchdog {
public:
    explicit Watchdog(std::uint32_t recoveryThreshold = 3) noexcept;

    void RecordPdhSuccess() noexcept;
    bool RecordPdhFailure() noexcept;
    void RecordHidSuccess() noexcept;
    void RecordHidFailure() noexcept;

    std::uint32_t HealthFlags() const noexcept;
    std::uint32_t PdhErrorCount() const noexcept;
    std::uint32_t HidErrorCount() const noexcept;

private:
    std::uint32_t recoveryThreshold_;
    std::uint32_t consecutivePdhFailures_ = 0;
    std::uint32_t pdhErrors_ = 0;
    std::uint32_t hidErrors_ = 0;
    std::uint32_t healthFlags_ = HealthPdhOnline | HealthHidOnline;
};

} // namespace hardware_monitor
