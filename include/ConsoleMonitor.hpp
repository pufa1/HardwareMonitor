#pragma once

#include <windows.h>
#include <string>

#include "SharedMemory.hpp"

namespace hardware_monitor {

class ConsoleMonitor {
public:
    int Run();

private:
    static void Render(const SharedTelemetryData& data);
    static void WriteAt(HANDLE console, SHORT row, const std::wstring& text);
};

} // namespace hardware_monitor
