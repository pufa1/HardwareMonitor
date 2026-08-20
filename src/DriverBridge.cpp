#include "DriverBridge.hpp"

#include <windows.h>

#include "Logger.hpp"

namespace hardware_monitor {

DriverBridge::DriverBridge() {
    constexpr wchar_t* endpoints[] = {
        const_cast<wchar_t*>(L"\\\\.\\WinRing0_1_2_0"),
        const_cast<wchar_t*>(L"\\\\.\\LibreHardwareMonitor")
    };
    for (const auto* endpoint : endpoints) {
        HANDLE handle = CreateFileW(endpoint, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            deviceHandle_.reset(handle);
            available_ = true;
            Logger::Instance().Log(L"Optional hardware sensor driver detected.");
            return;
        }
    }
    Logger::Instance().Log(L"No optional hardware sensor driver detected; using fallback sensors.");
}

bool DriverBridge::IsAvailable() const noexcept {
    return available_;
}

DriverSensorSnapshot DriverBridge::ReadSensors(std::size_t coreCount) const {
    DriverSensorSnapshot snapshot;
    if (!available_ || !deviceHandle_) {
        return snapshot;
    }
    // Vendor IOCTL layouts differ; refuse to guess and preserve safe fallback behavior.
    snapshot.coreTemperaturesCelsius.assign(coreCount, 0.0);
    return snapshot;
}

} // namespace hardware_monitor
