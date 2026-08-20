#include "ConsoleMonitor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <thread>

namespace hardware_monitor {
namespace {

std::wstring Meter(double value, int width = 30) {
    const int filled = static_cast<int>(std::clamp(value, 0.0, 100.0) * width / 100.0);
    return L"[" + std::wstring(static_cast<std::size_t>(filled), L'\x2588')
        + std::wstring(static_cast<std::size_t>(width - filled), L'\x2591') + L"]";
}

} // namespace

void ConsoleMonitor::WriteAt(HANDLE console, SHORT row, const std::wstring& text) {
    COORD position{0, row};
    SetConsoleCursorPosition(console, position);
    DWORD written = 0;
    WriteConsoleW(console, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
}

void ConsoleMonitor::Render(const SharedTelemetryData& data) {
    HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!console || console == INVALID_HANDLE_VALUE) {
        return;
    }
    std::wostringstream line;
    line << std::fixed << std::setprecision(1);
    line << L"Hardware Monitor  (press q or Esc to exit)\n";
    line << L"CPU  " << Meter(data.cpuUsagePercent) << L" " << data.cpuUsagePercent << L"%\n";
    line << L"GPU  " << Meter(data.gpuUtilizationPercent) << L" " << data.gpuUtilizationPercent << L"%\n";
    const double freeMb = static_cast<double>(data.availableMemoryBytes) / (1024.0 * 1024.0);
    const double totalMb = static_cast<double>(data.totalMemoryBytes) / (1024.0 * 1024.0);
    line << L"RAM  " << freeMb << L" MB free / " << totalMb << L" MB total\n";
    line << L"Temp " << data.packageTemperatureCelsius << L" C\n";
    line << L"Profile " << (data.rapidTriggerTenthsOfMillimeter <= 2 ? L"Gaming" : L"Productivity")
         << L" | RT " << data.rapidTriggerTenthsOfMillimeter / 10.0
         << L" mm | LOD " << static_cast<int>(data.lodLevel) << L"\n";
    line << L"Devices\n";
    for (std::uint8_t index = 0; index < data.targetCount; ++index) {
        line << L"  VID_" << std::hex << std::setw(4) << std::setfill(L'0')
             << data.targets[index].vendorId << L" PID_" << std::setw(4)
             << data.targets[index].productId << std::dec << std::setfill(L' ')
             << L": " << (data.targets[index].connected ? L"connected" : L"disconnected") << L"\n";
    }
    line << L"\nCore  Load    Temperature\n";
    for (std::uint32_t index = 0; index < data.coreCount; ++index) {
        line << std::setw(4) << index << L"  "
             << std::setw(5) << data.perCoreCpuUsagePercent[index] << L"%   "
             << std::setw(5) << data.coreTemperatureCelsius[index] << L" C\n";
    }
    const std::wstring output = line.str();
    COORD origin{0, 0};
    SetConsoleCursorPosition(console, origin);
    DWORD written = 0;
    WriteConsoleW(console, output.c_str(), static_cast<DWORD>(output.size()), &written, nullptr);
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(console, &info)) {
        const SHORT rows = info.srWindow.Bottom - info.srWindow.Top + 1;
        for (SHORT row = static_cast<SHORT>(data.coreCount + data.targetCount + 10); row < rows; ++row) {
            WriteAt(console, row, L"                                                                                ");
        }
        SetConsoleCursorPosition(console, origin);
    }
}

int ConsoleMonitor::Run() {
    SharedMemoryTelemetry sharedMemory;
    HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!console || console == INVALID_HANDLE_VALUE) {
        return 1;
    }
    CONSOLE_CURSOR_INFO cursor{};
    if (GetConsoleCursorInfo(console, &cursor)) {
        cursor.bVisible = FALSE;
        SetConsoleCursorInfo(console, &cursor);
    }
    while ((GetAsyncKeyState('Q') & 0x8000) == 0
           && (GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0) {
        SharedTelemetryData snapshot{};
        if (sharedMemory.ReadSnapshot(snapshot)) {
            Render(snapshot);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (GetConsoleCursorInfo(console, &cursor)) {
        cursor.bVisible = TRUE;
        SetConsoleCursorInfo(console, &cursor);
    }
    return 0;
}

} // namespace hardware_monitor
