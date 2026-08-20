#include "Watchdog.hpp"

#include <algorithm>

namespace hardware_monitor {

Watchdog::Watchdog(std::uint32_t recoveryThreshold) noexcept
    : recoveryThreshold_((std::max)(1u, recoveryThreshold)) {}

void Watchdog::RecordPdhSuccess() noexcept {
    consecutivePdhFailures_ = 0;
    healthFlags_ |= HealthPdhOnline;
    healthFlags_ &= ~HealthPdhRecovering;
}

bool Watchdog::RecordPdhFailure() noexcept {
    ++pdhErrors_;
    ++consecutivePdhFailures_;
    healthFlags_ &= ~HealthPdhOnline;
    if (consecutivePdhFailures_ >= recoveryThreshold_) {
        healthFlags_ |= HealthPdhRecovering;
        consecutivePdhFailures_ = 0;
        return true;
    }
    return false;
}

void Watchdog::RecordHidSuccess() noexcept {
    healthFlags_ |= HealthHidOnline;
}

void Watchdog::RecordHidFailure() noexcept {
    ++hidErrors_;
    healthFlags_ &= ~HealthHidOnline;
}

std::uint32_t Watchdog::HealthFlags() const noexcept {
    return healthFlags_;
}

std::uint32_t Watchdog::PdhErrorCount() const noexcept {
    return pdhErrors_;
}

std::uint32_t Watchdog::HidErrorCount() const noexcept {
    return hidErrors_;
}

} // namespace hardware_monitor
