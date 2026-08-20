#pragma once

namespace hardware_monitor {

class CrashHandler {
public:
    static bool Install();
    static bool IsInstalled() noexcept;
};

} // namespace hardware_monitor
